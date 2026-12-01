#include "source.h"

#include <math.h>
#include "esp_log.h"
#include "usb_device_uac.h"  // patched local copy, see components/usb_device_uac
#include "audio.h"           // audio_set_input_gain() for the computer's volume slider

static const char *TAG = "source";

#if CONFIG_UAC_BYTES_PER_SAMPLE != 4
#error "USB source expects 4-byte samples: set UAC bit resolution to 24-in-32 (or 32)"
#endif
#if CONFIG_UAC_SAMPLE_RATE != SRC_SAMPLE_RATE
#error "UAC sample rate must match SRC_SAMPLE_RATE"
#endif

#define SB_BYTES  (8 * 48 * SRC_FRAME_BYTES)   // 8 ms at 48 kHz: keeps latency low

static StreamBufferHandle_t s_sb;

// Computer's volume slider and mute button.
static volatile int  s_host_volume = 100;    // 0..100 (component maps -50..0 dB)
static volatile bool s_host_mute;

static void update_host_gain(void)
{
    // Component reports volume as 0..100 = -50..0 dB (linear in dB). Applied
    // in float by the audio task, so turning it down costs no resolution.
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

// Called from the UAC speaker task with 1 ms of audio: 24-bit samples,
// MSB-aligned in 32-bit slots, i.e. already full-scale int32. Passed through
// untouched. Blocking here is the point: it paces the FIFO drain to the I2S
// clock (see ECE4180_PATCH.md).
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
        .input_cb = NULL,                    // no microphone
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
