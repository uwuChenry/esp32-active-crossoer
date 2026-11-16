// Audio input source (core 0). Fills a stream buffer with interleaved stereo
// int16 PCM that the audio task drains.
//
// Chosen at build time (menuconfig -> ECE4180 Crossover -> Audio input source):
//   - USB:  the native USB port is a USB sound card (48 kHz). The feedback
//           endpoint locks the computer's sample rate to our I2S clock.
//   - SONG: the MP3 in the "music" flash partition on loop, or a 1 kHz test
//           tone if none is flashed.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"

// Stream buffer format: interleaved stereo int32, full-scale (MSB-aligned).
// USB delivers 24-bit audio in 32-bit slots; the MP3 player shifts 16-bit up.
#define SRC_FRAME_BYTES (2 * sizeof(int32_t))

typedef enum { SRC_TONE, SRC_SONG, SRC_USB } source_kind_t;

typedef struct {
    source_kind_t kind;
    uint32_t sample_rate;
    size_t   buf_bytes;       // bytes waiting in the stream buffer
    // SONG
    uint32_t loops;           // times the song has wrapped around
    uint32_t decode_errors;
    // USB
    bool     usb_streaming;   // host has the speaker interface open
    size_t   usb_fifo;        // bytes in TinyUSB's FIFO (feedback holds this near half)
    int      host_volume;     // computer's volume slider, 0..100
    bool     host_mute;
} source_info_t;

// Detects / starts the source and returns the stream buffer.
// *sample_rate_out is the rate the I2S/DSP must run at.
StreamBufferHandle_t source_start(uint32_t *sample_rate_out);

void source_get_info(source_info_t *out);
