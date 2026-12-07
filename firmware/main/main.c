// core 0: usb audio, ui, leds
// core 1: audio task (dsp + i2s)

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "audio.h"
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

    StreamBufferHandle_t src = source_start();

    dsp_init((float)SRC_SAMPLE_RATE, &p);
    audio_start(SRC_SAMPLE_RATE, src);              // starts muted
    leds_start();
    ui_start(why);

    // audio task outputs silence until usb starts, so unmuting early is fine
    for (int i = 0; i < 100 && !audio_is_running(); i++) vTaskDelay(pdMS_TO_TICKS(10));
    audio_mute(MUTE_BOOT, false);
    ESP_LOGI(TAG, "boot mute released");
}
