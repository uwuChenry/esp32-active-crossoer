// Audio input source (core 0). Fills a stream buffer with interleaved stereo
// int16 PCM that the audio task drains. Temporary stand-in for USB audio
// (stage 4), which will feed the same stream buffer.
//
//   - If the "music" flash partition holds a song image (tools/make_music_bin.py),
//     the MP3 is decoded and played on loop at its own sample rate.
//   - Otherwise a 1 kHz test tone is generated at 48 kHz.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"

typedef struct {
    bool     is_song;
    uint32_t sample_rate;
    uint32_t loops;          // times the song has wrapped around
    uint32_t decode_errors;
} source_info_t;

// Detects the source, starts its task, and returns the stream buffer.
// *sample_rate_out is the rate the I2S/DSP must run at.
StreamBufferHandle_t source_start(uint32_t *sample_rate_out);

void source_get_info(source_info_t *out);
