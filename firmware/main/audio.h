#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"

#define AUDIO_BLOCK_FRAMES  48      // 1 ms per block at 48 kHz
#define AUDIO_MUTE_RAMP_MS  20      // fade time for mute / unmute

// Which crossover outputs reach the DAC. The button cycles these.
// Muting happens after the DSP, so the tweeter is always high-passed.
typedef enum {
    OUT_WOOFER_ONLY,    // DAC left
    OUT_TWEETER_ONLY,   // DAC right
    OUT_BOTH,
    OUT_MODE_COUNT
} out_mode_t;

#define OUT_DEFAULT_MODE    OUT_BOTH

// Mute reasons. Output is muted while ANY bit is set.
#define MUTE_BOOT    (1u << 0)  // set at start-up until the pipeline is running
#define MUTE_USER    (1u << 1)  // button long-press / console "mute"
#define MUTE_SYSTEM  (1u << 2)  // preset load / NVS write in progress

typedef struct {
    uint32_t blocks;        // blocks written since boot (= fs / 48 per second)
    uint32_t underruns;     // blocks where the source hadn't delivered enough audio
    uint32_t short_writes;  // i2s_channel_write returned fewer bytes than asked
    uint32_t dsp_us_max;    // worst block compute time since the last call
} audio_stats_t;

// Init I2S at `sample_rate` and start the audio task pinned to core 1.
// Starts muted (MUTE_BOOT). Call dsp_init() first.
void audio_start(uint32_t sample_rate, StreamBufferHandle_t src);

// Snapshot the counters (resets dsp_us_max). Safe to call from another core.
void audio_get_stats(audio_stats_t *out);

// Takes effect on the next block with a 1-block gain ramp (no click).
void audio_set_out_mode(out_mode_t mode);
out_mode_t audio_get_out_mode(void);

// Input gain (the computer's volume slider for USB audio), linear 0..1.
// Applied in float before the DSP; ramped per block. Safe from any task.
void audio_set_input_gain(float linear);

// Set or clear one mute reason (fades over AUDIO_MUTE_RAMP_MS).
void audio_mute(uint32_t reason, bool on);
uint32_t audio_mute_mask(void);

// Block until the output has been fully silent long enough that every I2S DMA
// buffer holds zeros. Then a flash write can stall the CPU without the DMA
// replaying audio. Returns false on timeout.
bool audio_wait_silent(uint32_t timeout_ms);

// True when the audio task is running and the source is delivering (muted or not).
bool audio_is_running(void);

// True when unmuted and audio is flowing from the source.
bool audio_is_playing(void);

// Watchdog demo: makes the audio task hang (stop feeding the task watchdog).
// The chip resets ~2 s later. Never returns normally.
void audio_wdt_test(void);
