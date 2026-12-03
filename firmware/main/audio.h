#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"

#define AUDIO_BLOCK_FRAMES  48      // 1 ms @ 48k
#define AUDIO_MUTE_RAMP_MS  20

// applied after the dsp, so the tweeter is always high passed
typedef enum {
    OUT_WOOFER_ONLY,    // L
    OUT_TWEETER_ONLY,   // R
    OUT_BOTH,
    OUT_MODE_COUNT
} out_mode_t;

#define OUT_DEFAULT_MODE    OUT_BOTH

// muted while any bit is set
#define MUTE_BOOT    (1u << 0)
#define MUTE_USER    (1u << 1)
#define MUTE_SYSTEM  (1u << 2)  // preset load / nvs write

typedef struct {
    uint32_t underruns;
    uint32_t dsp_us_max;    // since last call
} audio_stats_t;

// starts muted. call dsp_init() first
void audio_start(uint32_t sample_rate, StreamBufferHandle_t src);

void audio_get_stats(audio_stats_t *out);

void audio_set_out_mode(out_mode_t mode);
out_mode_t audio_get_out_mode(void);

// host volume, 0..1
void audio_set_input_gain(float linear);

void audio_mute(uint32_t reason, bool on);
uint32_t audio_mute_mask(void);

// waits until every dma buffer is zeros (safe to write flash). false on timeout
bool audio_wait_silent(uint32_t timeout_ms);

bool audio_is_running(void);
bool audio_is_playing(void);

// hangs the audio task so the wdt resets the chip
void audio_wdt_test(void);
