// usb audio in (core 0) -> stream buffer
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"

#define SRC_SAMPLE_RATE 48000

// interleaved stereo int32
#define SRC_FRAME_BYTES (2 * sizeof(int32_t))

typedef struct {
    bool streaming;
    bool host_mute;
} source_info_t;

StreamBufferHandle_t source_start(void);

void source_get_info(source_info_t *out);
