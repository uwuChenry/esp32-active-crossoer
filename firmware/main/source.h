// Audio input (core 0): the native USB port is a USB sound card. The feedback
// endpoint locks the computer's sample rate to our I2S clock. Audio goes into
// a stream buffer that the audio task drains.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"

#define SRC_SAMPLE_RATE 48000

// Stream buffer format: interleaved stereo int32, full-scale (24-bit audio
// MSB-aligned in 32-bit slots).
#define SRC_FRAME_BYTES (2 * sizeof(int32_t))

typedef struct {
    bool streaming;           // computer has the speaker open
    bool host_mute;           // computer's mute button
} source_info_t;

// Start USB audio and return the stream buffer it fills.
StreamBufferHandle_t source_start(void);

void source_get_info(source_info_t *out);
