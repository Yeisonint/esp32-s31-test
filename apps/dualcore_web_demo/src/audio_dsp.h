/*
 * Copyright (c) 2026
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef DUALCORE_WEB_DEMO_AUDIO_DSP_H_
#define DUALCORE_WEB_DEMO_AUDIO_DSP_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "app_state.h"

#define AUDIO_SAMPLE_RATE_HZ   48000U
#define AUDIO_BLOCK_FRAMES     512U
#define AUDIO_FFT_SIZE         4096U /* 11.7 Hz bins over an 85 ms window */
#define AUDIO_FFT_BAR_MIN_HZ   80U  /* log-spaced spectrum bars */
#define AUDIO_FFT_BAR_MAX_HZ   16000U
#define AUDIO_REC_MAX_SAMPLES  1048576U /* 2 MB mono 16-bit (~21.8 s @ 48 kHz) */
#define AUDIO_SONG_MAX_SAMPLES 2097152U /* 4 MB mono 16-bit (~43.6 s @ 48 kHz) */

/**
 * @brief Snapshot of audio engine and FFT telemetry populated for /api/status.
 */
struct audio_dsp_status {
	bool ready; /**< True when ES8311 and I2S0 initialized */
	bool playing; /**< True when playback is active */
	bool paused; /**< True when playback is paused */
	bool recording; /**< True when recording mic PCM into PSRAM */
	uint8_t volume; /**< Output volume percentage (0..100) */
	bool muted; /**< Output mute flag */
	uint8_t mic_gain; /**< Mic gain percentage (0..100) */
	enum audio_source src; /**< Active audio source */
	enum audio_output out; /**< Active audio output target */
	uint32_t rec_samples; /**< Recorded sample count */
	uint32_t song_samples; /**< Uploaded song sample count */
	uint32_t song_pos; /**< Current playback sample index */
	char song_name[SONG_NAME_MAX_LEN]; /**< Uploaded song filename */
	uint32_t stream_buffered_ms; /**< Buffered HTTP stream duration in ms */
	uint32_t rx_err; /**< I2S RX error counter */
	uint32_t tx_err; /**< I2S TX error counter */
	uint8_t fft_bins[FFT_NUM_BINS]; /**< Normalized 32-band FFT spectrum (0..100) */
	uint32_t fft_peak_hz; /**< Dominant FFT frequency in Hz */
	int16_t fft_db; /**< RMS audio level in tenths of dBFS */
	uint32_t fft_us; /**< Last FFT computation time in microseconds */
	uint16_t pitch_hz; /**< Voice fundamental (YIN) in Hz, 0 when no voice is detected */
	uint32_t pitch_us; /**< Last pitch estimation time in microseconds */
};

/**
 * @brief Initialize ES8311 codec, NS4150B PA GPIO, I2S0, FFT tables, and DSP thread.
 * @return 0 on success, negative errno if audio hardware could not initialize.
 */
int audio_dsp_init(void);

/**
 * @brief Copy current audio engine and FFT state safely.
 * @param[out] out Destination audio status structure.
 */
void audio_dsp_get_status(struct audio_dsp_status *out);

/**
 * @brief Start or resume audio playback (and mic pass-through if source is mic).
 */
void audio_dsp_play(void);

/**
 * @brief Toggle pause/resume on active playback.
 */
void audio_dsp_pause_toggle(void);

/**
 * @brief Stop playback and recording and reset song/recording playback cursor.
 */
void audio_dsp_stop(void);

/**
 * @brief Start or stop real-time microphone recording into PSRAM.
 * @param enable True to start a new recording, false to stop recording.
 */
void audio_dsp_set_record(bool enable);

/**
 * @brief Set output volume percentage (0..100) and apply to ES8311 DAC.
 * @param volume Volume percentage clamped to 0..100.
 */
void audio_dsp_set_volume(uint8_t volume);

/**
 * @brief Set output mute state and update ES8311 + NS4150B PA enable GPIO.
 * @param muted True to mute output, false to unmute.
 */
void audio_dsp_set_mute(bool muted);

/**
 * @brief Set microphone gain percentage (0..100) and apply to ES8311 ADC.
 * @param gain Gain percentage clamped to 0..100.
 */
void audio_dsp_set_mic_gain(uint8_t gain);

/**
 * @brief Select active audio source (mic, recording, uploaded song, or live stream).
 * @param src Target audio source enum value.
 */
void audio_dsp_set_source(enum audio_source src);

/**
 * @brief Select active audio output sink (speaker, Bluetooth A2DP, both, or off).
 * @param out Target audio output enum value.
 */
void audio_dsp_set_output(enum audio_output out);

/**
 * @brief Reset uploaded song buffer in PSRAM and set song display name.
 * @param name Song filename or title string.
 */
void audio_song_begin(const char *name);

/**
 * @brief Append 48 kHz mono signed 16-bit PCM samples to the PSRAM song buffer.
 * @param samples Pointer to PCM int16 samples.
 * @param count Number of samples to append.
 * @return Number of samples actually stored before reaching capacity.
 */
size_t audio_song_append(const int16_t *samples, size_t count);

/**
 * @brief Push 48 kHz mono signed 16-bit PCM samples into the live HTTP stream ring buffer.
 * @param samples Pointer to PCM int16 samples.
 * @param count Number of samples to enqueue.
 * @return Number of samples accepted by the ring buffer.
 */
size_t audio_stream_push(const int16_t *samples, size_t count);

/**
 * @brief Drop the oldest stream samples beyond a limit (bounds live-audio latency).
 * @param max_samples Samples to keep at most.
 */
void audio_stream_limit(size_t max_samples);

/**
 * @brief Access recorded mono 48 kHz 16-bit PCM buffer in PSRAM for WAV export.
 * @param[out] sample_count Number of valid recorded samples.
 * @return Pointer to recorded int16 PCM buffer in PSRAM.
 */
const int16_t *audio_get_recording_pcm(size_t *sample_count);

#endif /* DUALCORE_WEB_DEMO_AUDIO_DSP_H_ */
