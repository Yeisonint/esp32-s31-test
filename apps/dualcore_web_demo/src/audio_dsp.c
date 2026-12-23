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
#define AUDIO_MIC_HPF_HZ      80.0f /* keeps the fundamental of a male voice */

/** Second-order IIR section (Direct Form II Transposed). */
struct biquad {
	float b0, b1, b2, a1, a2;
	float z1, z2;
};

/* Two cascaded stages form a 4th-order Butterworth high-pass on the mic */
static struct biquad mic_hpf[2];

/**
 * @brief Initialize a biquad as an RBJ cookbook high-pass filter.
 *
 * @param bq Filter section to initialize (state is zeroed).
 * @param fs Sample rate in Hz.
 * @param fc Cutoff frequency in Hz.
 * @param q  Quality factor.
 */
static void biquad_hpf_init(struct biquad *bq, float fs, float fc, float q)
{
	float w0 = 2.0f * M_PI_F * fc / fs;
	float alpha = sinf(w0) / (2.0f * q);
	float cw = cosf(w0);
	float a0 = 1.0f + alpha;

	bq->b0 = ((1.0f + cw) / 2.0f) / a0;
	bq->b1 = (-(1.0f + cw)) / a0;
	bq->b2 = bq->b0;
	bq->a1 = (-2.0f * cw) / a0;
	bq->a2 = (1.0f - alpha) / a0;
	bq->z1 = 0.0f;
	bq->z2 = 0.0f;
}

/**
 * @brief Process one sample through a biquad section.
 *
 * @param bq Filter section.
 * @param x  Input sample.
 * @return Filtered sample.
 */
static inline float biquad_run(struct biquad *bq, float x)
{
	float y = bq->b0 * x + bq->z1;

	bq->z1 = bq->b1 * x - bq->a1 * y + bq->z2;
	bq->z2 = bq->b2 * x - bq->a2 * y;
	return y;
}

static const struct gpio_dt_spec pa_ctrl =
	GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), pa_ctrl_gpios);
static const struct device *const es8311_dev = DEVICE_DT_GET(DT_NODELABEL(es8311));
static const struct device *const i2s_dev = DEVICE_DT_GET(DT_NODELABEL(i2s0));

#define AUDIO_RX_BLOCKS       4U
#define AUDIO_TX_BLOCKS       6U
#define AUDIO_TX_TARGET_DEPTH (AUDIO_TX_BLOCKS / 2U)

/* DMA-capable internal SRAM slab pools (2048 B per block, 64-byte aligned) */
K_MEM_SLAB_DEFINE_STATIC(i2s_rx_slab, AUDIO_BLOCK_BYTES, AUDIO_RX_BLOCKS, 64);
K_MEM_SLAB_DEFINE_STATIC(i2s_tx_slab, AUDIO_BLOCK_BYTES, AUDIO_TX_BLOCKS, 64);

/* Large PCM and DSP buffers placed in external PSRAM */
static int16_t __attribute__((section(".ext_ram.bss"))) rec_pcm_buf[AUDIO_REC_MAX_SAMPLES];
static int16_t __attribute__((section(".ext_ram.bss"))) song_pcm_buf[AUDIO_SONG_MAX_SAMPLES];
static int16_t __attribute__((section(".ext_ram.bss"))) stream_ring[AUDIO_STREAM_RING_LEN];
static float __attribute__((section(".ext_ram.bss"))) fft_win[AUDIO_FFT_SIZE];

#define FFT_HOP_BLOCKS 4U /* new spectrum every 43 ms */
#define FFT_AVG_ALPHA 0.25f /* power averaging, about 150 ms time constant */
#define FFT_PEAK_PROMINENCE 30.0f /* peak power over the mean bin power */
#define FFT_PEAK_MIN_AMPL 3e-4f /* -70 dBFS */

#define VOICE_HARMONICS 30U /* reaches the high formants of closed vowels such as "i" */
#define VOICE_MIN_HARMONICS 3U
#define VOICE_HARMONIC_PROMINENCE 10.0f /* harmonic power over the valleys next to it */
#define VOICE_HARMONIC_MIN_POW 1e-6f /* -60 dBFS */
#define VOICE_SUBHARMONIC 0.02f /* power at f0 over 2 f0 below which f0 is an octave low */
#define VOICE_HOLD_RUNS 12U /* pitch runs (about 0.5 s) a voice stays shown after it stops */

#define PITCH_DECIM 4U
#define PITCH_FS (AUDIO_SAMPLE_RATE_HZ / PITCH_DECIM)
#define PITCH_MIN_HZ 60U
#define PITCH_MAX_HZ 500U
#define PITCH_TAU_MIN (PITCH_FS / PITCH_MAX_HZ)
#define PITCH_TAU_MAX (PITCH_FS / PITCH_MIN_HZ)
#define PITCH_WIN 512U
#define PITCH_BUF_LEN 1024U
#define PITCH_RUN_BLOCKS 4U
#define PITCH_THRESHOLD 0.15f
#define PITCH_MIN_DBFS -50.0f
#define PITCH_OCTAVE_MIN 0.03f
#define PITCH_OCTAVE_RATIO 0.8f
BUILD_ASSERT(PITCH_WIN + PITCH_TAU_MAX < PITCH_BUF_LEN, "YIN window exceeds pitch history");
BUILD_ASSERT((PITCH_WIN % 4U) == 0U, "YIN inner loop is unrolled by 4");

static float __attribute__((section(".ext_ram.bss"))) pitch_buf[PITCH_BUF_LEN];
static float __attribute__((section(".ext_ram.bss"))) pitch_cmnd[PITCH_TAU_MAX + 1U];
static uint32_t pitch_blocks;
static float last_dbfs = -90.0f;
static uint16_t pitch_hist[3];
static uint16_t pitch_prev;
static float __attribute__((section(".ext_ram.bss"))) fft_cos_tbl[AUDIO_FFT_SIZE / 2U];
static float __attribute__((section(".ext_ram.bss"))) fft_sin_tbl[AUDIO_FFT_SIZE / 2U];
/* The real FFT packs two samples into each complex point */
#define FFT_CPLX_SIZE (AUDIO_FFT_SIZE / 2U)
static float __attribute__((section(".ext_ram.bss"))) fft_re[FFT_CPLX_SIZE];
static float __attribute__((section(".ext_ram.bss"))) fft_im[FFT_CPLX_SIZE];
static float __attribute__((section(".ext_ram.bss"))) fft_pow[AUDIO_FFT_SIZE / 2U];
static int16_t __attribute__((section(".ext_ram.bss"))) fft_hist[AUDIO_FFT_SIZE];
/* First FFT bin of each spectrum bar, plus the end of the last one */
static uint16_t fft_bar_bin[FFT_NUM_BINS + 1U];
static uint32_t fft_blocks;
static uint16_t voice_hz;
static uint32_t voice_hold;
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
	for (uint32_t b = 0U; b <= FFT_NUM_BINS; b++) {
		float hz = (float)AUDIO_FFT_BAR_MIN_HZ *
			   powf((float)AUDIO_FFT_BAR_MAX_HZ / (float)AUDIO_FFT_BAR_MIN_HZ,
				(float)b / (float)FFT_NUM_BINS);

		fft_bar_bin[b] = (uint16_t)(hz * (float)AUDIO_FFT_SIZE /
					    (float)AUDIO_SAMPLE_RATE_HZ + 0.5f);
	}
}

/**
 * @brief Run the FFT of the sample history and publish the bars and the peak.
 *
 * The samples are real, so an N point transform is computed as an N/2 point complex
 * FFT (even samples in the real part, odd ones in the imaginary part) followed by a
 * split pass. This halves the work and the PSRAM footprint.
 *
 * The window spans several RX blocks: it needs a gapless capture, see
 * CONFIG_I2S_ESP32_RX_RING_BLOCK_SIZE.
 */
static void compute_spectrum(void)
{
	uint32_t t0 = k_cycle_get_32();

	for (uint32_t i = 0U; i < FFT_CPLX_SIZE; i++) {
		fft_re[i] = ((float)fft_hist[2U * i] / 32768.0f) * fft_win[2U * i];
		fft_im[i] = ((float)fft_hist[2U * i + 1U] / 32768.0f) * fft_win[2U * i + 1U];
	}

	/* Bit-reversal permutation */
	uint32_t j = 0U;

	for (uint32_t i = 1U; i < FFT_CPLX_SIZE; i++) {
		uint32_t bit = FFT_CPLX_SIZE >> 1U;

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
	for (uint32_t len = 2U; len <= FFT_CPLX_SIZE; len <<= 1U) {
		uint32_t half = len >> 1U;
		uint32_t step = AUDIO_FFT_SIZE / len;

		for (uint32_t i = 0U; i < FFT_CPLX_SIZE; i += len) {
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

	/* Hann coherent gain is 0.5: a full-scale sine reads N / 4 */
	const float norm = (float)AUDIO_FFT_SIZE * 0.25f;
	/* Skip the bins below the first bar (the mic is high-passed there) */
	const uint32_t first = fft_bar_bin[0];
	const uint32_t last = (AUDIO_FFT_SIZE / 2U) - 2U;
	float sum = 0.0f;
	float peak_pow = 0.0f;
	uint32_t peak_bin = first;

	for (uint32_t k = first - 1U; k <= last + 1U; k++) {
		/* Split: spectra of the even and odd samples, then one more butterfly */
		uint32_t m = (FFT_CPLX_SIZE - k) & (FFT_CPLX_SIZE - 1U);
		float er = 0.5f * (fft_re[k] + fft_re[m]);
		float ei = 0.5f * (fft_im[k] - fft_im[m]);
		float odr = 0.5f * (fft_im[k] + fft_im[m]);
		float odi = 0.5f * (fft_re[m] - fft_re[k]);
		float xr = er + fft_cos_tbl[k] * odr - fft_sin_tbl[k] * odi;
		float xi = ei + fft_cos_tbl[k] * odi + fft_sin_tbl[k] * odr;
		float p = (xr * xr + xi * xi) / (norm * norm);

		fft_pow[k] += FFT_AVG_ALPHA * (p - fft_pow[k]);
	}
	for (uint32_t k = first; k <= last; k++) {
		sum += fft_pow[k];
		if (fft_pow[k] > peak_pow) {
			peak_pow = fft_pow[k];
			peak_bin = k;
		}
	}

	uint8_t bins[FFT_NUM_BINS];

	for (uint32_t b = 0U; b < FFT_NUM_BINS; b++) {
		uint32_t end = MAX(fft_bar_bin[b + 1U], fft_bar_bin[b] + 1U);
		float band = 0.0f;

		for (uint32_t k = fft_bar_bin[b]; k < end; k++) {
			band = MAX(band, fft_pow[k]);
		}
		float db = 10.0f * log10f(band + 1e-10f);
		float pct = ((db + 72.0f) * 100.0f) / 72.0f;

		bins[b] = (uint8_t)CLAMP(pct, 0.0f, 100.0f);
	}

	uint32_t peak_hz = 0U;
	float mean = sum / (float)(last - first + 1U);

	/* Report a peak only when a tone stands out of the noise */
	if (peak_pow > FFT_PEAK_MIN_AMPL * FFT_PEAK_MIN_AMPL &&
	    peak_pow > FFT_PEAK_PROMINENCE * mean) {
		/* Parabolic interpolation of the log power around the peak bin */
		float la = log10f(fft_pow[peak_bin - 1U] + 1e-12f);
		float lb = log10f(fft_pow[peak_bin] + 1e-12f);
		float lc = log10f(fft_pow[peak_bin + 1U] + 1e-12f);
		float den = la - 2.0f * lb + lc;
		float delta = (den != 0.0f) ? (0.5f * (la - lc) / den) : 0.0f;

		delta = CLAMP(delta, -0.5f, 0.5f);
		peak_hz = (uint32_t)(((float)peak_bin + delta) *
				     (float)AUDIO_SAMPLE_RATE_HZ / (float)AUDIO_FFT_SIZE + 0.5f);
	}

	last_fft_cycles = k_cycle_get_32() - t0;

	k_mutex_lock(&audio_lock, K_FOREVER);
	memcpy(g_aud.fft_bins, bins, sizeof(g_aud.fft_bins));
	g_aud.fft_peak_hz = peak_hz;
	g_aud.fft_us = (uint32_t)k_cyc_to_us_floor64(last_fft_cycles);
	k_mutex_unlock(&audio_lock);
}

/**
 * @brief Publish the block level and update the spectrum every FFT_HOP_BLOCKS blocks.
 *
 * @param mono One block of AUDIO_BLOCK_FRAMES mono samples.
 */
static void compute_fft_and_level(const int16_t *mono)
{
	float sum_sq = 0.0f;

	for (uint32_t i = 0U; i < AUDIO_BLOCK_FRAMES; i++) {
		float s = (float)mono[i] / 32768.0f;

		sum_sq += s * s;
	}

	float rms = sqrtf(sum_sq / (float)AUDIO_BLOCK_FRAMES);
	float dbfs = (rms > 1e-6f) ? (20.0f * log10f(rms)) : -90.0f;

	last_dbfs = MAX(dbfs, -90.0f);
	k_mutex_lock(&audio_lock, K_FOREVER);
	g_aud.fft_db = (int16_t)(last_dbfs * 10.0f);
	k_mutex_unlock(&audio_lock);

	memmove(fft_hist, &fft_hist[AUDIO_BLOCK_FRAMES],
		(AUDIO_FFT_SIZE - AUDIO_BLOCK_FRAMES) * sizeof(int16_t));
	memcpy(&fft_hist[AUDIO_FFT_SIZE - AUDIO_BLOCK_FRAMES], mono,
	       AUDIO_BLOCK_FRAMES * sizeof(int16_t));
	/* Offset by half a hop so the FFT and the pitch estimate run in different blocks */
	if (++fft_blocks % FFT_HOP_BLOCKS == FFT_HOP_BLOCKS / 2U) {
		compute_spectrum();
	}
}

/**
 * @brief Run YIN on the decimated history and return the fundamental frequency.
 * @return Estimated F0 in Hz, or 0 when the block is unvoiced.
 */
static uint16_t pitch_yin(void)
{
	float run_sum = 0.0f;
	uint32_t found = 0U;

	if (last_dbfs < PITCH_MIN_DBFS) {
		return 0U;
	}

	/* Compare the newest PITCH_WIN + PITCH_TAU_MAX samples (lowest latency). */
	const float *a = pitch_buf + (PITCH_BUF_LEN - PITCH_WIN - PITCH_TAU_MAX);
	uint32_t dip = 0U;
	uint32_t end = PITCH_TAU_MAX;

	/*
	 * d'(tau) only depends on smaller lags, so compute lags in order and stop one lag
	 * after the first dip below the threshold stops falling (its local minimum), then
	 * carry on to twice that lag for the octave check.
	 */
	pitch_cmnd[0] = 1.0f;
	for (uint32_t tau = 1U; tau <= end; tau++) {
		const float *b = a + tau;
		/* Four partial sums break the FPU add dependency chain. */
		float d0 = 0.0f;
		float d1 = 0.0f;
		float d2 = 0.0f;
		float d3 = 0.0f;

		for (uint32_t j = 0U; j < PITCH_WIN; j += 4U) {
			float e0 = a[j] - b[j];
			float e1 = a[j + 1U] - b[j + 1U];
			float e2 = a[j + 2U] - b[j + 2U];
			float e3 = a[j + 3U] - b[j + 3U];

			d0 += e0 * e0;
			d1 += e1 * e1;
			d2 += e2 * e2;
			d3 += e3 * e3;
		}

		float d = (d0 + d1) + (d2 + d3);

		run_sum += d;
		pitch_cmnd[tau] = (run_sum > 0.0f) ? ((d * (float)tau) / run_sum) : 1.0f;

		if (found != 0U) {
			continue;
		}
		if (dip != 0U) {
			if (pitch_cmnd[tau] < pitch_cmnd[dip]) {
				dip = tau;
			} else {
				found = dip;
				end = MIN(2U * found + 2U, PITCH_TAU_MAX);
			}
		} else if (tau >= PITCH_TAU_MIN && pitch_cmnd[tau] < PITCH_THRESHOLD) {
			dip = tau;
		}
	}
	if (found == 0U) {
		found = dip; /* dip still falling at PITCH_TAU_MAX, or 0 when unvoiced */
	}
	if (found == 0U) {
		return 0U;
	}

	/*
	 * Voiced sounds with strong even harmonics dip at half the period first. Take the
	 * double lag when it matches clearly better and the first dip was not near perfect.
	 */
	if (pitch_cmnd[found] > PITCH_OCTAVE_MIN && 2U * found + 2U <= end) {
		uint32_t best = 2U * found - 2U;

		for (uint32_t tau = best + 1U; tau <= 2U * found + 2U; tau++) {
			if (pitch_cmnd[tau] < pitch_cmnd[best]) {
				best = tau;
			}
		}
		if (pitch_cmnd[best] < PITCH_OCTAVE_RATIO * pitch_cmnd[found]) {
			found = best;
		}
	}

	float t = (float)found;

	if (found > 1U && found < PITCH_TAU_MAX) {
		float y0 = pitch_cmnd[found - 1U];
		float y1 = pitch_cmnd[found];
		float y2 = pitch_cmnd[found + 1U];
		float den = y0 - 2.0f * y1 + y2;

		if (den > 1e-9f) {
			t += CLAMP(0.5f * (y0 - y2) / den, -0.5f, 0.5f);
		}
	}

	float f0 = (float)PITCH_FS / t;

	return (uint16_t)(f0 + 0.5f);
}

/**
 * @brief Strongest averaged bin power within two bins of a frequency.
 * @param bin Frequency in FFT bins, at least 2 and below the last bin by 2.
 */
static float peak_near(float bin)
{
	uint32_t k = (uint32_t)(bin + 0.5f);
	float best = 0.0f;

	for (uint32_t j = k - 2U; j <= k + 2U; j++) {
		best = MAX(best, fft_pow[j]);
	}

	return best;
}

/**
 * @brief Fundamental of a voice, judged by the harmonics in the spectrum.
 *
 * A pure tone is periodic too, but has a single spectral line. A harmonic counts
 * when it stands out of the valleys half a fundamental away, so a very strong
 * fundamental does not hide the weak upper ones.
 *
 * @param f0 Fundamental found by YIN, in Hz.
 * @return f0, doubled if YIN landed an octave low, or 0 when it is not a voice.
 */
static uint16_t voice_fundamental(uint16_t f0)
{
	float step = (float)f0 * (float)AUDIO_FFT_SIZE / (float)AUDIO_SAMPLE_RATE_HZ;
	uint32_t found = 0U;

	if (peak_near(step) < VOICE_SUBHARMONIC * peak_near(2.0f * step)) {
		f0 *= 2U;
		step *= 2.0f;
	}

	for (uint32_t h = 1U; h <= VOICE_HARMONICS && found < VOICE_MIN_HARMONICS; h++) {
		float bin = (float)h * step;

		if (bin + step >= (float)(AUDIO_FFT_SIZE / 2U)) {
			break;
		}

		float power = peak_near(bin);
		float valleys = 0.5f * (fft_pow[(uint32_t)(bin - 0.5f * step + 0.5f)] +
					fft_pow[(uint32_t)(bin + 0.5f * step + 0.5f)]);

		if (power > VOICE_HARMONIC_MIN_POW &&
		    power > VOICE_HARMONIC_PROMINENCE * valleys) {
			found++;
		}
	}

	return (found >= VOICE_MIN_HARMONICS) ? f0 : 0U;
}

/**
 * @brief Feed one audio block to the pitch estimator and publish F0 periodically.
 * @param mono Mono 48 kHz block of AUDIO_BLOCK_FRAMES samples.
 */
static void pitch_feed(const int16_t *mono)
{
	const uint32_t n_out = AUDIO_BLOCK_FRAMES / PITCH_DECIM;

	memmove(pitch_buf, pitch_buf + n_out, (PITCH_BUF_LEN - n_out) * sizeof(float));
	for (uint32_t i = 0U; i < n_out; i++) {
		const int16_t *p = &mono[i * PITCH_DECIM];
		float acc = (float)p[0] + (float)p[1] + (float)p[2] + (float)p[3];

		pitch_buf[PITCH_BUF_LEN - n_out + i] = acc * (0.25f / 32768.0f);
	}

	if (++pitch_blocks < PITCH_RUN_BLOCKS) {
		return;
	}
	pitch_blocks = 0U;

	uint32_t t0 = k_cycle_get_32();
	uint16_t f0 = pitch_yin();
	uint32_t dt_us = (uint32_t)k_cyc_to_us_floor64(k_cycle_get_32() - t0);
	uint16_t pub;

	if (f0 == 0U) {
		pitch_prev = 0U;
		pub = 0U;
	} else if (pitch_prev == 0U) {
		pitch_hist[0] = f0;
		pitch_hist[1] = f0;
		pitch_hist[2] = f0;
		pub = f0;
		pitch_prev = f0;
	} else {
		pitch_hist[0] = pitch_hist[1];
		pitch_hist[1] = pitch_hist[2];
		pitch_hist[2] = f0;

		uint16_t a = pitch_hist[0];
		uint16_t b = pitch_hist[1];
		uint16_t c = pitch_hist[2];

		pub = MAX(MIN(a, b), MIN(MAX(a, b), c));
		pitch_prev = pub;
	}

	/* Publish a voice fundamental only, held over short pauses */
	uint16_t voiced = (pub != 0U) ? voice_fundamental(pub) : 0U;

	if (voiced != 0U) {
		voice_hz = voiced;
		voice_hold = VOICE_HOLD_RUNS;
	} else if (voice_hold > 0U) {
		voice_hold--;
	} else {
		voice_hz = 0U;
	}

	k_mutex_lock(&audio_lock, K_FOREVER);
	g_aud.pitch_hz = voice_hz;
	g_aud.pitch_us = dt_us;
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

	if (!active) {
		memset(out_mono, 0, AUDIO_BLOCK_FRAMES * sizeof(int16_t));
		g_aud.stream_buffered_ms = (uint32_t)((stream_avail_locked() * 1000U) /
						      AUDIO_SAMPLE_RATE_HZ);
		k_mutex_unlock(&audio_lock);
		return;
	}

	switch (src) {
	case AUDIO_SRC_MIC:
		/* Monitoring the mic on the on-board speaker howls: Bluetooth sink only */
		if (g_aud.out == AUDIO_OUT_BT) {
			memcpy(out_mono, mic_mono, AUDIO_BLOCK_FRAMES * sizeof(int16_t));
		} else {
			memset(out_mono, 0, AUDIO_BLOCK_FRAMES * sizeof(int16_t));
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
	for (uint32_t i = 0U; i < AUDIO_TX_TARGET_DEPTH; i++) {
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
	return AUDIO_TX_BLOCKS - k_mem_slab_num_free_get(&i2s_tx_slab);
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

#define REC_NORM_TARGET_PEAK 29204
#define REC_NORM_MIN_PEAK    64
#define REC_NORM_MAX_GAIN_Q8 (16 * 256)
#define REC_NORM_MIN_GAIN_Q8 (256 + 26)
#define REC_NORM_CHUNK       4096U

static struct k_work rec_norm_work;

#define REC_GATE_WIN         480U
#define REC_GATE_HANG        15U
#define REC_GATE_LOOKAHEAD   2U
#define REC_GATE_DB_BINS     97U
#define REC_GATE_PCTL        20U
#define REC_GATE_MIN_SPAN    15
#define REC_GATE_THR_DB      10
#define REC_GATE_CLOSED_GAIN 0.1f

static uint8_t __attribute__((section(".ext_ram.bss")))
	rec_gate_db[AUDIO_REC_MAX_SAMPLES / REC_GATE_WIN + 1U];

/**
 * @brief Attenuate low-level noise between words in the recording (in place).
 *
 * Computes a 10 ms RMS level per window, estimates the noise floor as the
 * 20th percentile, and attenuates windows near the floor by 20 dB with a
 * hangover, look-ahead and per-sample gain ramps. Skipped when the level
 * spread is under 15 dB.
 *
 * @param buf Mono 16-bit PCM buffer.
 * @param n Number of samples in @p buf.
 */
static void rec_apply_noise_gate(int16_t *buf, uint32_t n)
{
	uint32_t nwin = (n + REC_GATE_WIN - 1U) / REC_GATE_WIN;
	uint32_t hist[REC_GATE_DB_BINS] = {0};
	int top_db = 0;

	for (uint32_t w = 0U; w < nwin; w++) {
		uint32_t start = w * REC_GATE_WIN;
		uint32_t end = MIN(start + REC_GATE_WIN, n);
		float acc = 0.0f;
		int db = 0;

		for (uint32_t i = start; i < end; i++) {
			float v = (float)buf[i];

			acc += v * v;
		}
		if (acc > 0.0f) {
			float rms = sqrtf(acc / (float)(end - start));
			float d = 20.0f * log10f(rms / 32768.0f) + 96.0f;

			db = (d < 0.0f) ? 0 : (d > 96.0f) ? 96 : (int)d;
		}
		rec_gate_db[w] = (uint8_t)db;
		hist[db]++;
		if (db > top_db) {
			top_db = db;
		}
		if ((w & 15U) == 15U) {
			k_yield();
		}
	}

	uint32_t target = (nwin * REC_GATE_PCTL) / 100U;
	uint32_t cum = 0U;
	int floor_db = 0;

	for (int b = 0; b < (int)REC_GATE_DB_BINS; b++) {
		cum += hist[b];
		if (cum > target) {
			floor_db = b;
			break;
		}
	}
	if (top_db - floor_db < REC_GATE_MIN_SPAN) {
		return;
	}

	int thr_db = floor_db + REC_GATE_THR_DB;
	uint32_t closed = 0U;
	uint32_t last_open = 0U;
	bool seen_open = false;
	float prev_gain = 1.0f;

	for (uint32_t w = 0U; w < nwin; w++) {
		bool open = false;

		if ((int)rec_gate_db[w] >= thr_db) {
			open = true;
			last_open = w;
			seen_open = true;
		}
		/* Look-ahead so word onsets are not clipped. */
		for (uint32_t k = 1U; !open && k <= REC_GATE_LOOKAHEAD && (w + k) < nwin; k++) {
			if ((int)rec_gate_db[w + k] >= thr_db) {
				open = true;
			}
		}
		/* Hangover after the last open window. */
		if (!open && seen_open && (w - last_open) <= REC_GATE_HANG) {
			open = true;
		}

		float gain = open ? 1.0f : REC_GATE_CLOSED_GAIN;
		uint32_t start = w * REC_GATE_WIN;
		uint32_t end = MIN(start + REC_GATE_WIN, n);

		if (!open) {
			closed++;
		}
		if (gain != 1.0f || prev_gain != 1.0f) {
			float step = (gain - prev_gain) / (float)REC_GATE_WIN;
			float g = prev_gain;

			for (uint32_t i = start; i < end; i++) {
				g += step;

				int32_t v = (int32_t)((float)buf[i] * g);

				if (v > 32767) {
					v = 32767;
				} else if (v < -32768) {
					v = -32768;
				}
				buf[i] = (int16_t)v;
			}
		}
		prev_gain = gain;
		if ((w & 15U) == 15U) {
			k_yield();
		}
	}

	printk("[AUD] noise gate: floor %d dBFS, thr %d dBFS, %u%% closed\n",
	       floor_db - 96, thr_db - 96, (closed * 100U) / nwin);
}

/**
 * @brief Peak-normalize the finished recording in place (system workqueue).
 *
 * Skips silence, in-progress recordings and gains below about 0.2 dB. The
 * audio lock is held only to snapshot the sample count.
 *
 * @param work Work item (unused).
 */
static void rec_normalize_handler(struct k_work *work)
{
	ARG_UNUSED(work);

	uint32_t n;
	bool recording;

	k_mutex_lock(&audio_lock, K_FOREVER);
	n = g_aud.rec_samples;
	recording = g_aud.recording;
	k_mutex_unlock(&audio_lock);
	if (recording || n == 0U) {
		return;
	}

	int32_t peak = 0;

	for (uint32_t i = 0U; i < n; i++) {
		int32_t v = rec_pcm_buf[i];

		if (v < 0) {
			v = -v;
		}
		if (v > peak) {
			peak = v;
		}
	}
	if (peak < REC_NORM_MIN_PEAK) {
		return;
	}

	uint32_t gain_q8 = MIN((uint32_t)(REC_NORM_TARGET_PEAK * 256) / (uint32_t)peak,
			       (uint32_t)REC_NORM_MAX_GAIN_Q8);

	if (gain_q8 > REC_NORM_MIN_GAIN_Q8) {
		for (uint32_t base = 0U; base < n; base += REC_NORM_CHUNK) {
			uint32_t end = MIN(base + REC_NORM_CHUNK, n);

			for (uint32_t i = base; i < end; i++) {
				int32_t v = ((int32_t)rec_pcm_buf[i] * (int32_t)gain_q8) >> 8;

				if (v > 32767) {
					v = 32767;
				} else if (v < -32768) {
					v = -32768;
				}
				rec_pcm_buf[i] = (int16_t)v;
			}
			k_yield();
		}

		printk("[AUD] recording normalized: %u samples, peak %d, gain x%u.%02u\n",
		       n, peak, gain_q8 >> 8, ((gain_q8 & 0xFFU) * 100U) >> 8);
	}

	rec_apply_noise_gate(rec_pcm_buf, n);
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
			for (uint32_t s = 0U; s < ARRAY_SIZE(mic_hpf); s++) {
				mic_hpf[s].z1 = 0.0f;
				mic_hpf[s].z2 = 0.0f;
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
			float y = biquad_run(&mic_hpf[0], (float)rx_stereo[i * 2U]);

			y = biquad_run(&mic_hpf[1], y);
			y += (y >= 0.0f) ? 0.5f : -0.5f;
			if (y > 32767.0f) {
				y = 32767.0f;
			} else if (y < -32768.0f) {
				y = -32768.0f;
			}
			dsp_mono_rx[i] = (int16_t)y;
		}
		k_mem_slab_free(&i2s_rx_slab, rx_blk);

		/* Record mic samples into PSRAM when recording is armed */
		bool rec_full = false;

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
				rec_full = true;
				app_mark_ui_dirty();
			}
		}
		enum audio_source cur_src = g_aud.src;
		enum audio_output cur_out = g_aud.out;
		bool cur_play = g_aud.playing && !g_aud.paused;
		bool cur_rec = g_aud.recording;
		uint8_t cur_vol = g_aud.volume;
		k_mutex_unlock(&audio_lock);
		if (rec_full) {
			k_work_submit(&rec_norm_work);
		}

		generate_tx_block(dsp_mono_tx, dsp_mono_rx);

		/* Compute live FFT on the active signal (playback if active != mic, else mic) */
		const int16_t *fft_src = (!cur_rec && cur_play && cur_src != AUDIO_SRC_MIC) ?
					 dsp_mono_tx : dsp_mono_rx;
		compute_fft_and_level(fft_src);
		pitch_feed(fft_src);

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
	biquad_hpf_init(&mic_hpf[0], (float)AUDIO_SAMPLE_RATE_HZ, AUDIO_MIC_HPF_HZ, 0.54119610f);
	biquad_hpf_init(&mic_hpf[1], (float)AUDIO_SAMPLE_RATE_HZ, AUDIO_MIC_HPF_HZ, 1.30656296f);
	k_work_init(&rec_norm_work, rec_normalize_handler);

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
	bool was_recording = g_aud.recording;

	g_aud.playing = false;
	g_aud.paused = false;
	g_aud.recording = false;
	g_aud.song_pos = 0U;
	k_mutex_unlock(&audio_lock);
	if (was_recording) {
		k_work_submit(&rec_norm_work);
	}
	codec_hw_dirty = true;
	app_mark_ui_dirty();
}

void audio_dsp_set_record(bool enable)
{
	bool was_recording;

	if (enable) {
		struct k_work_sync sync;

		/* Wait for a running normalization so it cannot scale the new take. */
		(void)k_work_cancel_sync(&rec_norm_work, &sync);
	}
	k_mutex_lock(&audio_lock, K_FOREVER);
	was_recording = g_aud.recording;
	if (enable) {
		g_aud.rec_samples = 0U;
		g_aud.song_pos = 0U;
		g_aud.recording = true;
	} else {
		g_aud.recording = false;
	}
	k_mutex_unlock(&audio_lock);
	if (!enable && was_recording) {
		k_work_submit(&rec_norm_work);
	}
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

void audio_stream_limit(size_t max_samples)
{
	k_mutex_lock(&audio_lock, K_FOREVER);
	size_t used = stream_avail_locked();

	if (used > max_samples) {
		stream_rd_idx = (stream_rd_idx + (used - max_samples)) % AUDIO_STREAM_RING_LEN;
	}
	k_mutex_unlock(&audio_lock);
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
