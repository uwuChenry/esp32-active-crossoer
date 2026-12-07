#include "source.h"

#include <math.h>
#include "esp_log.h"
#include "usb_device_uac.h" 
#include "audio.h"

static const char *TAG = "source";

#if CONFIG_UAC_BYTES_PER_SAMPLE != 4
#error "USB source expects 4-byte samples: set UAC bit resolution to 24-in-32 (or 32)"
#endif
#if CONFIG_UAC_SAMPLE_RATE != SRC_SAMPLE_RATE
#error "UAC sample rate must match SRC_SAMPLE_RATE"
#endif

#define SB_BYTES  (8 * 48 * SRC_FRAME_BYTES)   // 8 ms

static StreamBufferHandle_t s_sb;

static volatile int  s_host_volume = 100;    // 0..100
static volatile bool s_host_mute;

static void update_host_gain(void)
{
    // 0..100 maps to -50..0 dB
    int v = s_host_volume;
    audio_set_input_gain((s_host_mute || v <= 0) ? 0.0f : powf(10.0f, (v / 2.0f - 50.0f) / 20.0f));
}

static void usb_set_volume(uint32_t volume, void *ctx)
{
    s_host_volume = (int)volume;
    update_host_gain();
}

static void usb_set_mute(uint32_t mute, void *ctx)
{
    s_host_mute = mute != 0;
    update_host_gain();
}


static esp_err_t usb_output(uint8_t *buf, size_t len, void *ctx)
{
    xStreamBufferSend(s_sb, buf, len, portMAX_DELAY);
    return ESP_OK;
}

StreamBufferHandle_t source_start(void)
{
    s_sb = xStreamBufferCreate(SB_BYTES, 1);
    assert(s_sb);

    uac_device_config_t cfg = {
        .skip_tinyusb_init = false,
        .output_cb = usb_output,
        .input_cb = NULL,
        .set_mute_cb = usb_set_mute,
        .set_volume_cb = usb_set_volume,
        .cb_ctx = NULL,
    };
    ESP_ERROR_CHECK(uac_device_init(&cfg));
    ESP_LOGI(TAG, "USB audio: %d Hz stereo 24-bit speaker on the native USB port", SRC_SAMPLE_RATE);
    return s_sb;
}

void source_get_info(source_info_t *out)
{
    out->streaming = uac_device_spk_active();
    out->host_mute = s_host_mute;
}
