/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#include "audio_dsp.h"
#include "bt_audio.h"

#include <errno.h>
#include <math.h>
#include <string.h>
#include <zephyr/audio/codec.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/i2s.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>

#define AUDIO_BLOCK_BYTES     (AUDIO_BLOCK_FRAMES * 2U * sizeof(int16_t))
#define AUDIO_STREAM_RING_LEN 131072U /* 256 KB (~2.73 s @ 48 kHz mono) */
#define AUDIO_THREAD_STACK    4096
#define AUDIO_THREAD_PRIO     3
#define M_PI_F                3.14159265358979323846f

static const struct gpio_dt_spec pa_ctrl =
	GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), pa_ctrl_gpios);
static const struct device *const es8311_dev = DEVICE_DT_GET(DT_NODELABEL(es8311));
static const struct device *const i2s_dev = DEVICE_DT_GET(DT_NODELABEL(i2s0));

#define AUDIO_I2S_BLOCKS      8U
#define AUDIO_TX_TARGET_DEPTH (AUDIO_I2S_BLOCKS / 2U)

/* DMA-capable internal SRAM slab pools (2048 B per block, 64-byte aligned) */
K_MEM_SLAB_DEFINE_STATIC(i2s_rx_slab, AUDIO_BLOCK_BYTES, AUDIO_I2S_BLOCKS, 64);
K_MEM_SLAB_DEFINE_STATIC(i2s_tx_slab, AUDIO_BLOCK_BYTES, AUDIO_I2S_BLOCKS, 64);

/* Large PCM and DSP buffers placed in external PSRAM */
static int16_t __attribute__((section(".ext_ram.bss"))) rec_pcm_buf[AUDIO_REC_MAX_SAMPLES];
static int16_t __attribute__((section(".ext_ram.bss"))) song_pcm_buf[AUDIO_SONG_MAX_SAMPLES];
static int16_t __attribute__((section(".ext_ram.bss"))) stream_ring[AUDIO_STREAM_RING_LEN];
static float __attribute__((section(".ext_ram.bss"))) fft_win[AUDIO_FFT_SIZE];
static float __attribute__((section(".ext_ram.bss"))) fft_cos_tbl[AUDIO_FFT_SIZE / 2U];
static float __attribute__((section(".ext_ram.bss"))) fft_sin_tbl[AUDIO_FFT_SIZE / 2U];
static float __attribute__((section(".ext_ram.bss"))) fft_re[AUDIO_FFT_SIZE];
static float __attribute__((section(".ext_ram.bss"))) fft_im[AUDIO_FFT_SIZE];
static int16_t __attribute__((section(".ext_ram.bss"))) dsp_mono_rx[AUDIO_BLOCK_FRAMES];
static int16_t __attribute__((section(".ext_ram.bss"))) dsp_mono_tx[AUDIO_BLOCK_FRAMES];

static K_MUTEX_DEFINE(audio_lock);
static K_SEM_DEFINE(audio_start_sem, 0, 1);

static struct audio_dsp_status g_aud = {
	.volume = 75U,
	.mic_gain = 60U,
	.src = AUDIO_SRC_MIC,
	.out = AUDIO_OUT_SPEAKER,
	.fft_db = -900,
	.song_name = "(none)",
};

static volatile uint32_t stream_wr_idx;
static volatile uint32_t stream_rd_idx;
static bool pa_ctrl_ready;
static bool codec_hw_dirty = true;
static uint32_t last_fft_cycles;

static int vol_pct_to_db(uint8_t pct)
{
	if (pct == 0U) {
		return -95;
	}
	return -48 + ((int)pct * 54) / 100;
}

static int mic_pct_to_db(uint8_t pct)
{
	return -12 + ((int)pct * 36) / 100;
}

static void update_pa_gpio_locked(void)
{
	bool spk_on = g_aud.ready && !g_aud.muted &&
		      (g_aud.playing && !g_aud.paused) &&
		      (g_aud.out == AUDIO_OUT_SPEAKER || g_aud.out == AUDIO_OUT_BOTH);

	if (pa_ctrl_ready) {
		(void)gpio_pin_set_dt(&pa_ctrl, spk_on ? 1 : 0);
	}
}

static void apply_codec_props(void)
{
	if (!g_aud.ready) {
		return;
	}

	k_mutex_lock(&audio_lock, K_FOREVER);
	bool dac_mute = g_aud.muted || !(g_aud.playing && !g_aud.paused) ||
			(g_aud.out != AUDIO_OUT_SPEAKER && g_aud.out != AUDIO_OUT_BOTH);
	audio_property_value_t dac_vol = { .vol = vol_pct_to_db(g_aud.volume) };
	audio_property_value_t dac_m = { .mute = dac_mute };
	audio_property_value_t adc_vol = { .vol = mic_pct_to_db(g_aud.mic_gain) };
	audio_property_value_t adc_m = { .mute = false };

	update_pa_gpio_locked();
	k_mutex_unlock(&audio_lock);

	(void)audio_codec_set_property(es8311_dev, AUDIO_PROPERTY_OUTPUT_VOLUME,
				       AUDIO_CHANNEL_ALL, dac_vol);
	(void)audio_codec_set_property(es8311_dev, AUDIO_PROPERTY_OUTPUT_MUTE,
				       AUDIO_CHANNEL_ALL, dac_m);
	(void)audio_codec_set_property(es8311_dev, AUDIO_PROPERTY_INPUT_VOLUME,
				       AUDIO_CHANNEL_ALL, adc_vol);
	(void)audio_codec_set_property(es8311_dev, AUDIO_PROPERTY_INPUT_MUTE,
				       AUDIO_CHANNEL_ALL, adc_m);
	(void)audio_codec_apply_properties(es8311_dev);
}

static void fft_init_tables(void)
{
	for (uint32_t i = 0U; i < AUDIO_FFT_SIZE; i++) {
		fft_win[i] = 0.5f * (1.0f - cosf((2.0f * M_PI_F * (float)i) /
						 (float)(AUDIO_FFT_SIZE - 1U)));
	}
	for (uint32_t i = 0U; i < (AUDIO_FFT_SIZE / 2U); i++) {
		float ang = (-2.0f * M_PI_F * (float)i) / (float)AUDIO_FFT_SIZE;

		fft_cos_tbl[i] = cosf(ang);
		fft_sin_tbl[i] = sinf(ang);
	}
}

static void compute_fft_and_level(const int16_t *mono)
{
	uint32_t t0 = k_cycle_get_32();
	double sum_sq = 0.0;

	for (uint32_t i = 0U; i < AUDIO_FFT_SIZE; i++) {
		float s = (float)mono[i] / 32768.0f;

		sum_sq += (double)(s * s);
		fft_re[i] = s * fft_win[i];
		fft_im[i] = 0.0f;
	}

	float rms = sqrtf((float)(sum_sq / (double)AUDIO_FFT_SIZE));
	float dbfs = (rms > 1e-6f) ? (20.0f * log10f(rms)) : -90.0f;

	if (dbfs < -90.0f) {
		dbfs = -90.0f;
	}

	/* Bit-reversal permutation */
	uint32_t j = 0U;

	for (uint32_t i = 1U; i < AUDIO_FFT_SIZE; i++) {
		uint32_t bit = AUDIO_FFT_SIZE >> 1U;

		while ((j & bit) != 0U) {
			j ^= bit;
			bit >>= 1U;
		}
		j ^= bit;
		if (i < j) {
			float tr = fft_re[i];
			float ti = fft_im[i];

			fft_re[i] = fft_re[j];
			fft_im[i] = fft_im[j];
			fft_re[j] = tr;
			fft_im[j] = ti;
		}
	}

	/* Iterative radix-2 Cooley-Tukey butterflies */
	for (uint32_t len = 2U; len <= AUDIO_FFT_SIZE; len <<= 1U) {
		uint32_t half = len >> 1U;
		uint32_t step = AUDIO_FFT_SIZE / len;

		for (uint32_t i = 0U; i < AUDIO_FFT_SIZE; i += len) {
			uint32_t tw = 0U;

			for (uint32_t k = 0U; k < half; k++) {
				float wr = fft_cos_tbl[tw];
				float wi = fft_sin_tbl[tw];
				float vr = fft_re[i + k + half];
				float vi = fft_im[i + k + half];
				float tr = wr * vr - wi * vi;
				float ti = wr * vi + wi * vr;

				fft_re[i + k + half] = fft_re[i + k] - tr;
				fft_im[i + k + half] = fft_im[i + k] - ti;
				fft_re[i + k] += tr;
				fft_im[i + k] += ti;
				tw += step;
			}
		}
	}

	/* Aggregate bins 1..128 (93.75 Hz .. 12 kHz) into 32 visual bars (4 bins/bar) */
	uint8_t bins[FFT_NUM_BINS];
	float peak_mag = 0.0f;
	uint32_t peak_bin = 1U;
	const float norm = (float)AUDIO_FFT_SIZE * 0.25f;

	for (uint32_t b = 0U; b < FFT_NUM_BINS; b++) {
		float max_band = 0.0f;

		for (uint32_t k = 0U; k < 4U; k++) {
			uint32_t idx = 1U + (b * 4U) + k;
			float mag = sqrtf(fft_re[idx] * fft_re[idx] + fft_im[idx] * fft_im[idx]);

			if (mag > max_band) {
				max_band = mag;
			}
			if (mag > peak_mag) {
				peak_mag = mag;
				peak_bin = idx;
			}
		}
		float db = 20.0f * log10f((max_band / norm) + 1e-5f);
		float pct = ((db + 72.0f) * 100.0f) / 72.0f;

		if (pct < 0.0f) {
			pct = 0.0f;
		} else if (pct > 100.0f) {
			pct = 100.0f;
		}
		bins[b] = (uint8_t)pct;
	}

	uint32_t dt_cyc = k_cycle_get_32() - t0;
	uint32_t dt_us = (uint32_t)k_cyc_to_us_floor64(dt_cyc);
	uint32_t peak_hz = (peak_mag > 0.05f) ?
		((peak_bin * AUDIO_SAMPLE_RATE_HZ) / AUDIO_FFT_SIZE) : 0U;

	last_fft_cycles = dt_cyc;

	k_mutex_lock(&audio_lock, K_FOREVER);
	memcpy(g_aud.fft_bins, bins, sizeof(g_aud.fft_bins));
	g_aud.fft_peak_hz = peak_hz;
	g_aud.fft_db = (int16_t)(dbfs * 10.0f);
	g_aud.fft_us = dt_us;
	k_mutex_unlock(&audio_lock);
}

static size_t stream_avail_locked(void)
{
	uint32_t wr = stream_wr_idx;
	uint32_t rd = stream_rd_idx;

	return (wr >= rd) ? (size_t)(wr - rd) : (size_t)(AUDIO_STREAM_RING_LEN - rd + wr);
}

static void generate_tx_block(int16_t *out_mono, const int16_t *mic_mono)
{
	k_mutex_lock(&audio_lock, K_FOREVER);
	bool active = g_aud.playing && !g_aud.paused;
	enum audio_source src = g_aud.src;
	bool rec_now = g_aud.recording;

	if (!active) {
		memset(out_mono, 0, AUDIO_BLOCK_FRAMES * sizeof(int16_t));
		g_aud.stream_buffered_ms = (uint32_t)((stream_avail_locked() * 1000U) /
						      AUDIO_SAMPLE_RATE_HZ);
		k_mutex_unlock(&audio_lock);
		return;
	}

	switch (src) {
	case AUDIO_SRC_MIC:
		/* Suppress speaker feedback while recording unless routed strictly to BT */
		if (rec_now && g_aud.out == AUDIO_OUT_SPEAKER) {
			memset(out_mono, 0, AUDIO_BLOCK_FRAMES * sizeof(int16_t));
		} else {
			memcpy(out_mono, mic_mono, AUDIO_BLOCK_FRAMES * sizeof(int16_t));
		}
		break;

	case AUDIO_SRC_REC:
		if (g_aud.rec_samples == 0U) {
			memset(out_mono, 0, AUDIO_BLOCK_FRAMES * sizeof(int16_t));
		} else {
			for (uint32_t i = 0U; i < AUDIO_BLOCK_FRAMES; i++) {
				if (g_aud.song_pos >= g_aud.rec_samples) {
					g_aud.song_pos = 0U;
				}
				out_mono[i] = rec_pcm_buf[g_aud.song_pos++];
			}
		}
		break;

	case AUDIO_SRC_SONG:
		if (g_aud.song_samples == 0U) {
			memset(out_mono, 0, AUDIO_BLOCK_FRAMES * sizeof(int16_t));
		} else {
			for (uint32_t i = 0U; i < AUDIO_BLOCK_FRAMES; i++) {
				if (g_aud.song_pos >= g_aud.song_samples) {
					g_aud.song_pos = 0U;
				}
				out_mono[i] = song_pcm_buf[g_aud.song_pos++];
			}
		}
		break;

	case AUDIO_SRC_STREAM: {
		size_t avail = stream_avail_locked();
		size_t take = (avail < AUDIO_BLOCK_FRAMES) ? avail : AUDIO_BLOCK_FRAMES;
		uint32_t rd = stream_rd_idx;

		for (size_t i = 0U; i < take; i++) {
			out_mono[i] = stream_ring[rd];
			rd = (rd + 1U) % AUDIO_STREAM_RING_LEN;
		}
		stream_rd_idx = rd;
		if (take < AUDIO_BLOCK_FRAMES) {
			memset(&out_mono[take], 0,
			       (AUDIO_BLOCK_FRAMES - take) * sizeof(int16_t));
		}
		break;
	}
	}

	/* Apply software volume scaling when routing to BT A2DP (codec DAC handles speaker) */
	if (g_aud.muted) {
		memset(out_mono, 0, AUDIO_BLOCK_FRAMES * sizeof(int16_t));
	}

	g_aud.stream_buffered_ms = (uint32_t)((stream_avail_locked() * 1000U) /
					      AUDIO_SAMPLE_RATE_HZ);
	k_mutex_unlock(&audio_lock);
}

/**
 * @brief Prefill the I2S TX queue with silence and start the duplex stream.
 *
 * Queues up to three zeroed TX blocks so the TX side does not underrun
 * before the first audio block is produced, then triggers START.
 *
 * @return Result of i2s_trigger(), negative errno on failure.
 */
static int start_i2s_duplex(void)
{
	for (uint32_t i = 0U; i < AUDIO_I2S_BLOCKS / 2U; i++) {
		void *tx_blk = NULL;

		if (k_mem_slab_alloc(&i2s_tx_slab, &tx_blk, K_NO_WAIT) != 0) {
			break;
		}
		memset(tx_blk, 0, AUDIO_BLOCK_BYTES);
		if (i2s_write(i2s_dev, tx_blk, AUDIO_BLOCK_BYTES) < 0) {
			k_mem_slab_free(&i2s_tx_slab, tx_blk);
			break;
		}
	}
	return i2s_trigger(i2s_dev, I2S_DIR_BOTH, I2S_TRIGGER_START);
}

/**
 * @brief Count TX blocks currently queued in the driver or in DMA.
 * @return Number of TX slab blocks in use.
 */
static uint32_t tx_blocks_in_flight(void)
{
	return AUDIO_I2S_BLOCKS - k_mem_slab_num_free_get(&i2s_tx_slab);
}

/**
 * @brief Queue one stereo TX block built from dsp_mono_tx (or silence).
 * @param to_speaker True to duplicate dsp_mono_tx to both channels, false for zeros.
 * @return true if the block was queued, false on allocation or write failure.
 */
static bool queue_tx_block(bool to_speaker)
{
	void *tx_blk = NULL;

	if (k_mem_slab_alloc(&i2s_tx_slab, &tx_blk, K_MSEC(20)) != 0) {
		k_mutex_lock(&audio_lock, K_FOREVER);
		g_aud.tx_err++;
		k_mutex_unlock(&audio_lock);
		return false;
	}

	int16_t *tx_stereo = (int16_t *)tx_blk;

	if (to_speaker) {
		for (uint32_t i = 0U; i < AUDIO_BLOCK_FRAMES; i++) {
			int16_t s = dsp_mono_tx[i];

			tx_stereo[i * 2U] = s;
			tx_stereo[i * 2U + 1U] = s;
		}
	} else {
		memset(tx_stereo, 0, AUDIO_BLOCK_BYTES);
	}

	if (i2s_write(i2s_dev, tx_blk, AUDIO_BLOCK_BYTES) < 0) {
		k_mem_slab_free(&i2s_tx_slab, tx_blk);
		k_mutex_lock(&audio_lock, K_FOREVER);
		g_aud.tx_err++;
		k_mutex_unlock(&audio_lock);
		return false;
	}
	return true;
}

/**
 * @brief Audio and FFT worker thread running full-duplex I2S0 at 48 kHz.
 * @param p1 Unused thread argument 1.
 * @param p2 Unused thread argument 2.
 * @param p3 Unused thread argument 3.
 */
static void audio_dsp_thread(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);

	k_sem_take(&audio_start_sem, K_FOREVER);

	if (!g_aud.ready) {
		return;
	}

	if (start_i2s_duplex() < 0) {
		printk("[ERR] I2S0 initial start failed\n");
		k_mutex_lock(&audio_lock, K_FOREVER);
		g_aud.rx_err++;
		k_mutex_unlock(&audio_lock);
	}

	uint32_t backoff_ms = 10U;
	uint32_t fail_streak = 0U;

	while (1) {
		if (codec_hw_dirty) {
			codec_hw_dirty = false;
			apply_codec_props();
		}

		void *rx_blk = NULL;
		size_t rx_len = 0U;
		int err = i2s_read(i2s_dev, &rx_blk, &rx_len);

		if (err < 0 || rx_blk == NULL) {
			k_mutex_lock(&audio_lock, K_FOREVER);
			g_aud.rx_err++;
			k_mutex_unlock(&audio_lock);
			if (fail_streak % 100U == 0U) {
				printk("[ERR] I2S read failed: %d (streak %u)\n", err,
				       fail_streak + 1U);
			}
			fail_streak++;
			if (i2s_trigger(i2s_dev, I2S_DIR_BOTH, I2S_TRIGGER_DROP) < 0) {
				(void)i2s_trigger(i2s_dev, I2S_DIR_BOTH, I2S_TRIGGER_PREPARE);
			}
			(void)start_i2s_duplex();
			k_sleep(K_MSEC(backoff_ms));
			backoff_ms = MIN(backoff_ms * 2U, 1000U);
			continue;
		}
		backoff_ms = 10U;
		fail_streak = 0U;

		const int16_t *rx_stereo = (const int16_t *)rx_blk;

		for (uint32_t i = 0U; i < AUDIO_BLOCK_FRAMES; i++) {
			dsp_mono_rx[i] = rx_stereo[i * 2U];
		}
		k_mem_slab_free(&i2s_rx_slab, rx_blk);

		/* Record mic samples into PSRAM when recording is armed */
		k_mutex_lock(&audio_lock, K_FOREVER);
		if (g_aud.recording) {
			uint32_t avail = AUDIO_REC_MAX_SAMPLES - g_aud.rec_samples;
			uint32_t copy_n = (avail < AUDIO_BLOCK_FRAMES) ? avail : AUDIO_BLOCK_FRAMES;

			if (copy_n > 0U) {
				memcpy(&rec_pcm_buf[g_aud.rec_samples], dsp_mono_rx,
				       copy_n * sizeof(int16_t));
				g_aud.rec_samples += copy_n;
			}
			if (g_aud.rec_samples >= AUDIO_REC_MAX_SAMPLES) {
				g_aud.recording = false;
				app_mark_ui_dirty();
			}
		}
		enum audio_source cur_src = g_aud.src;
		enum audio_output cur_out = g_aud.out;
		bool cur_play = g_aud.playing && !g_aud.paused;
		bool cur_rec = g_aud.recording;
		uint8_t cur_vol = g_aud.volume;
		k_mutex_unlock(&audio_lock);

		generate_tx_block(dsp_mono_tx, dsp_mono_rx);

		/* Compute live FFT on the active signal (playback if active != mic, else mic) */
		const int16_t *fft_src = (!cur_rec && cur_play && cur_src != AUDIO_SRC_MIC) ?
					 dsp_mono_tx : dsp_mono_rx;
		compute_fft_and_level(fft_src);

		/* BT A2DP is unavailable on this port; keep output check guarded */
		if (cur_play && (cur_out == AUDIO_OUT_BT || cur_out == AUDIO_OUT_BOTH) &&
		    bt_audio_a2dp_supported()) {
			bt_audio_push_pcm(dsp_mono_tx, AUDIO_BLOCK_FRAMES, cur_vol);
		}

		/* Queue stereo TX block to ES8311 DAC via I2S0 */
		bool to_speaker = cur_play &&
				  (cur_out == AUDIO_OUT_SPEAKER || cur_out == AUDIO_OUT_BOTH);

		(void)queue_tx_block(to_speaker);

		/* Top up the TX queue: the driver consumes slightly faster than RX arrives */
		for (uint32_t n = 0U; n < AUDIO_TX_TARGET_DEPTH &&
		     tx_blocks_in_flight() < AUDIO_TX_TARGET_DEPTH; n++) {
			generate_tx_block(dsp_mono_tx, dsp_mono_rx);
			if (!queue_tx_block(to_speaker)) {
				break;
			}
		}
	}
}

K_THREAD_DEFINE(audio_dsp_tid, AUDIO_THREAD_STACK, audio_dsp_thread,
		NULL, NULL, NULL, AUDIO_THREAD_PRIO, 0, 0);

int audio_dsp_init(void)
{
	fft_init_tables();

	pa_ctrl_ready = gpio_is_ready_dt(&pa_ctrl);
	if (pa_ctrl_ready) {
		(void)gpio_pin_configure_dt(&pa_ctrl, GPIO_OUTPUT_INACTIVE);
	}

	if (!device_is_ready(es8311_dev)) {
		printk("[ERR] ES8311 audio codec not ready\n");
		return -ENODEV;
	}
	if (!device_is_ready(i2s_dev)) {
		printk("[ERR] I2S0 controller not ready\n");
		return -ENODEV;
	}

	struct audio_codec_cfg codec_cfg = {
		.dai_type = AUDIO_DAI_TYPE_I2S,
		.dai_route = AUDIO_ROUTE_PLAYBACK_CAPTURE,
		.mclk_freq = AUDIO_SAMPLE_RATE_HZ * 256U,
		.dai_cfg.i2s = {
			.word_size = AUDIO_PCM_WIDTH_16_BITS,
			.channels = 2U,
			.format = I2S_FMT_DATA_FORMAT_I2S,
			.options = I2S_OPT_BIT_CLK_TARGET | I2S_OPT_FRAME_CLK_TARGET,
			.frame_clk_freq = AUDIO_SAMPLE_RATE_HZ,
		},
	};

	int rc = audio_codec_configure(es8311_dev, &codec_cfg);

	if (rc < 0) {
		printk("[ERR] ES8311 configure failed: %d\n", rc);
		return rc;
	}
	rc = audio_codec_start(es8311_dev, AUDIO_DAI_DIR_TXRX);
	if (rc < 0) {
		printk("[ERR] ES8311 start failed: %d\n", rc);
		return rc;
	}

	struct i2s_config i2s_tx_cfg = {
		.word_size = 16U,
		.channels = 2U,
		.format = I2S_FMT_DATA_FORMAT_I2S,
		.options = I2S_OPT_BIT_CLK_CONTROLLER | I2S_OPT_FRAME_CLK_CONTROLLER,
		.frame_clk_freq = AUDIO_SAMPLE_RATE_HZ,
		.mem_slab = &i2s_tx_slab,
		.block_size = AUDIO_BLOCK_BYTES,
		.timeout = 200,
	};

	rc = i2s_configure(i2s_dev, I2S_DIR_TX, &i2s_tx_cfg);
	if (rc < 0) {
		printk("[ERR] I2S0 TX configure failed: %d\n", rc);
		return rc;
	}

	struct i2s_config i2s_rx_cfg = i2s_tx_cfg;

	i2s_rx_cfg.mem_slab = &i2s_rx_slab;
	rc = i2s_configure(i2s_dev, I2S_DIR_RX, &i2s_rx_cfg);
	if (rc < 0) {
		printk("[ERR] I2S0 RX configure failed: %d\n", rc);
		return rc;
	}

	k_mutex_lock(&audio_lock, K_FOREVER);
	g_aud.ready = true;
	k_mutex_unlock(&audio_lock);
	codec_hw_dirty = true;
	k_sem_give(&audio_start_sem);

	printk("[AUD] ES8311 + I2S0 ready (48 kHz 16-bit full-duplex, PA GPIO57=%s)\n",
	       pa_ctrl_ready ? "OK" : "ERR");
	return 0;
}

void audio_dsp_get_status(struct audio_dsp_status *out)
{
	k_mutex_lock(&audio_lock, K_FOREVER);
	*out = g_aud;
	k_mutex_unlock(&audio_lock);
}

void audio_dsp_play(void)
{
	k_mutex_lock(&audio_lock, K_FOREVER);
	g_aud.playing = true;
	g_aud.paused = false;
	k_mutex_unlock(&audio_lock);
	codec_hw_dirty = true;
	app_mark_ui_dirty();
}

void audio_dsp_pause_toggle(void)
{
	k_mutex_lock(&audio_lock, K_FOREVER);
	if (!g_aud.playing) {
		g_aud.playing = true;
		g_aud.paused = false;
	} else {
		g_aud.paused = !g_aud.paused;
	}
	k_mutex_unlock(&audio_lock);
	codec_hw_dirty = true;
	app_mark_ui_dirty();
}

void audio_dsp_stop(void)
{
	k_mutex_lock(&audio_lock, K_FOREVER);
	g_aud.playing = false;
	g_aud.paused = false;
	g_aud.recording = false;
	g_aud.song_pos = 0U;
	k_mutex_unlock(&audio_lock);
	codec_hw_dirty = true;
	app_mark_ui_dirty();
}

void audio_dsp_set_record(bool enable)
{
	k_mutex_lock(&audio_lock, K_FOREVER);
	if (enable) {
		g_aud.rec_samples = 0U;
		g_aud.song_pos = 0U;
		g_aud.recording = true;
	} else {
		g_aud.recording = false;
	}
	k_mutex_unlock(&audio_lock);
	codec_hw_dirty = true;
	app_mark_ui_dirty();
}

void audio_dsp_set_volume(uint8_t volume)
{
	k_mutex_lock(&audio_lock, K_FOREVER);
	g_aud.volume = (volume > 100U) ? 100U : volume;
	k_mutex_unlock(&audio_lock);
	codec_hw_dirty = true;
	app_mark_ui_dirty();
}

void audio_dsp_set_mute(bool muted)
{
	k_mutex_lock(&audio_lock, K_FOREVER);
	g_aud.muted = muted;
	k_mutex_unlock(&audio_lock);
	codec_hw_dirty = true;
	app_mark_ui_dirty();
}

void audio_dsp_set_mic_gain(uint8_t gain)
{
	k_mutex_lock(&audio_lock, K_FOREVER);
	g_aud.mic_gain = (gain > 100U) ? 100U : gain;
	k_mutex_unlock(&audio_lock);
	codec_hw_dirty = true;
	app_mark_ui_dirty();
}

void audio_dsp_set_source(enum audio_source src)
{
	k_mutex_lock(&audio_lock, K_FOREVER);
	if (src <= AUDIO_SRC_STREAM) {
		g_aud.src = src;
		g_aud.song_pos = 0U;
	}
	k_mutex_unlock(&audio_lock);
	codec_hw_dirty = true;
	app_mark_ui_dirty();
}

void audio_dsp_set_output(enum audio_output out)
{
	if (!bt_audio_a2dp_supported() &&
	    (out == AUDIO_OUT_BT || out == AUDIO_OUT_BOTH)) {
		out = AUDIO_OUT_SPEAKER;
	}
	k_mutex_lock(&audio_lock, K_FOREVER);
	if (out <= AUDIO_OUT_OFF) {
		g_aud.out = out;
	}
	k_mutex_unlock(&audio_lock);
	codec_hw_dirty = true;
	app_mark_ui_dirty();
}

void audio_song_begin(const char *name)
{
	k_mutex_lock(&audio_lock, K_FOREVER);
	g_aud.song_samples = 0U;
	g_aud.song_pos = 0U;
	if (name != NULL && name[0] != '\0') {
		strncpy(g_aud.song_name, name, sizeof(g_aud.song_name) - 1U);
		g_aud.song_name[sizeof(g_aud.song_name) - 1U] = '\0';
	} else {
		strncpy(g_aud.song_name, "uploaded.pcm", sizeof(g_aud.song_name) - 1U);
	}
	g_aud.src = AUDIO_SRC_SONG;
	k_mutex_unlock(&audio_lock);
	app_mark_ui_dirty();
}

size_t audio_song_append(const int16_t *samples, size_t count)
{
	if (samples == NULL || count == 0U) {
		return 0U;
	}

	k_mutex_lock(&audio_lock, K_FOREVER);
	size_t avail = (size_t)(AUDIO_SONG_MAX_SAMPLES - g_aud.song_samples);
	size_t n = (count < avail) ? count : avail;

	if (n > 0U) {
		memcpy(&song_pcm_buf[g_aud.song_samples], samples, n * sizeof(int16_t));
		g_aud.song_samples += (uint32_t)n;
	}
	k_mutex_unlock(&audio_lock);
	return n;
}

size_t audio_stream_push(const int16_t *samples, size_t count)
{
	if (samples == NULL || count == 0U) {
		return 0U;
	}

	k_mutex_lock(&audio_lock, K_FOREVER);
	size_t used = stream_avail_locked();
	size_t free_space = (AUDIO_STREAM_RING_LEN - 1U) - used;
	size_t n = (count < free_space) ? count : free_space;
	uint32_t wr = stream_wr_idx;

	for (size_t i = 0U; i < n; i++) {
		stream_ring[wr] = samples[i];
		wr = (wr + 1U) % AUDIO_STREAM_RING_LEN;
	}
	stream_wr_idx = wr;
	g_aud.stream_buffered_ms = (uint32_t)((stream_avail_locked() * 1000U) /
					      AUDIO_SAMPLE_RATE_HZ);
	k_mutex_unlock(&audio_lock);
	return n;
}

const int16_t *audio_get_recording_pcm(size_t *sample_count)
{
	if (sample_count != NULL) {
		k_mutex_lock(&audio_lock, K_FOREVER);
		*sample_count = (size_t)g_aud.rec_samples;
		k_mutex_unlock(&audio_lock);
	}
	return rec_pcm_buf;
}
