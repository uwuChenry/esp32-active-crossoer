// ECE 4180 two-way crossover: boot sequence.
//
//   core 0: source      -> USB audio (TinyUSB + UAC) or MP3/tone -> stream buffer
//   core 1: audio task  -> stream buffer -> DSP (PEQ + LR4) -> mute -> I2S -> PCM5102A
//   core 0: UI task     -> LCD home screen + menu, button, encoder  (ui.c)
//   core 0: LED task    -> RUN LED (digital), MUTE LED (PWM breathing)
//   core 0: console     -> serial commands on the UART port (type "help")
//
// Safety: outputs start muted and only unmute once audio is flowing; every NVS
// write happens muted; the audio task is on the task watchdog (2 s -> reset);
// the tweeter high-pass can never be set below XOVER_MIN_HZ.

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "audio.h"
#include "console.h"
#include "dsp.h"
#include "leds.h"
#include "presets.h"
#include "source.h"
#include "ui.h"

static const char *TAG = "main";

void app_main(void)
{
    esp_reset_reason_t why = esp_reset_reason();
    ESP_LOGI(TAG, "boot (reset reason %d)", why);
    if (why == ESP_RST_TASK_WDT || why == ESP_RST_INT_WDT || why == ESP_RST_PANIC) {
        ESP_LOGW(TAG, "recovered from a fault reset; outputs stay muted until audio is running");
    }

    presets_init();
    dsp_params_t p;
    if (!preset_load_boot(&p)) dsp_default_params(&p);

    uint32_t fs;
    StreamBufferHandle_t src = source_start(&fs);   // core 0: USB, MP3 or tone

    dsp_init((float)fs, &p);
    audio_start(fs, src);                           // core 1, starts MUTED
    leds_start();
    ui_start(why);

    // Unmute once the audio task is running. With USB the source may stay idle
    // until the computer starts playing; the audio task outputs silence until
    // then, so it is safe to drop the boot mute after a short wait regardless.
    for (int i = 0; i < 100 && !audio_is_running(); i++) vTaskDelay(pdMS_TO_TICKS(10));
    audio_mute(MUTE_BOOT, false);
    ESP_LOGI(TAG, "boot mute released");

    dsp_print_coeffs();
    console_start();
}
