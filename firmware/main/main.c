// ECE 4180 two-way crossover.
//
//   core 0: source task -> MP3 from the "music" partition (or a test tone) -> stream buffer
//   core 1: audio task  -> stream buffer -> DSP (PEQ + LR4) -> mute -> I2S -> PCM5102A
//   core 0: UI task     -> ST7789 status screen, button
//   core 0: LED task    -> RUN LED (digital), MUTE LED (PWM breathing)
//   core 0: console     -> serial commands (type "help")
//
// Button (GPIO17): short press cycles outputs woofer (L) -> tweeter (R) -> both.
//                  long press (0.6 s) toggles mute.
//
// Safety: outputs start muted and only unmute once audio is flowing; every NVS
// write happens muted; the audio task is on the task watchdog (2 s -> reset).

#include <stdio.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "audio.h"
#include "button.h"
#include "console.h"
#include "dsp.h"
#include "lcd.h"
#include "leds.h"
#include "presets.h"
#include "source.h"

static const char *TAG = "main";

#define REFRESH_MS 500

static esp_reset_reason_t s_reset_reason;

// ---------- screen ----------

static const char *mode_label(out_mode_t m)
{
    // Same length for every mode so a redraw fully covers the previous text.
    switch (m) {
    case OUT_WOOFER_ONLY:  return "W only   (L)";
    case OUT_TWEETER_ONLY: return "T only   (R)";
    default:               return "W+T    (L+R)";
    }
}

static const char *mode_log_name(out_mode_t m)
{
    switch (m) {
    case OUT_WOOFER_ONLY:  return "woofer only";
    case OUT_TWEETER_ONLY: return "tweeter only";
    default:               return "both";
    }
}

static const char *reset_reason_str(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON:  return "power-on";
    case ESP_RST_EXT:      return "reset pin";
    case ESP_RST_SW:       return "software";
    case ESP_RST_PANIC:    return "PANIC";
    case ESP_RST_INT_WDT:  return "INT WDT";
    case ESP_RST_TASK_WDT: return "TASK WDT";
    case ESP_RST_WDT:      return "WDT";
    case ESP_RST_BROWNOUT: return "BROWNOUT";
    case ESP_RST_USB:      return "usb";
    default:               return "other";
    }
}

static bool reset_was_fault(esp_reset_reason_t r)
{
    return r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT ||
           r == ESP_RST_WDT || r == ESP_RST_BROWNOUT;
}

static void draw_mode(out_mode_t m)
{
    lcd_draw_text(0, 62, mode_label(m), 2, C_GREEN, C_BLACK);
}

static void draw_static_screen(void)
{
    char line[24];
    lcd_fill_rect(0, 0, LCD_W, LCD_H, C_BLACK);
    lcd_draw_text(3, 6, "ECE4180 XOVER", 3, C_CYAN, C_BLACK);
    draw_mode(audio_get_out_mode());
    snprintf(line, sizeof(line), "boot: %-13s", reset_reason_str(s_reset_reason));
    lcd_draw_text(0, 216, line, 2, reset_was_fault(s_reset_reason) ? C_RED : C_GREY, C_BLACK);
}

static void draw_dynamic(uint32_t rate, const audio_stats_t *st, uint32_t uptime_s)
{
    char line[24];
    dsp_params_t p;
    dsp_get_params(&p);
    source_info_t si;
    source_get_info(&si);

    snprintf(line, sizeof(line), "LR4 %-5.0f Hz", dsp_xover_hz());
    lcd_draw_text(0, 40, line, 2, C_WHITE, C_BLACK);

    if (si.is_song) {
        snprintf(line, sizeof(line), "SONG %.1fk loop %-3" PRIu32, si.sample_rate / 1000.0f,
                 si.loops);
    } else {
        snprintf(line, sizeof(line), "TONE 1k (no song)  ");
    }
    lcd_draw_text(0, 84, line, 2, C_WHITE, C_BLACK);

    // Volume, preset, EQ: e.g. "-18dB P1 EQ 2/3" or "-18dB P- EQ BYP"
    int on = 0;
    for (int k = 0; k < DSP_NUM_PEQ; k++) on += p.peq[k].on;
    char preset[4] = "P-";
    if (preset_current() >= 0) snprintf(preset, sizeof(preset), "P%d", preset_current());
    char eq[8];
    if (p.eq_bypass) snprintf(eq, sizeof(eq), "BYP");
    else             snprintf(eq, sizeof(eq), "%d/%d", on, DSP_NUM_PEQ);
    snprintf(line, sizeof(line), "%.0fdB %s EQ %-5s", DSP_HEADROOM_DB + p.volume_db, preset, eq);
    lcd_draw_text(0, 106, line, 2, C_GREY, C_BLACK);

    uint32_t m = audio_mute_mask();
    if (m == 0) {
        lcd_draw_text(0, 128, "PLAYING     ", 2, C_GREEN, C_BLACK);
    } else {
        const char *why = (m & MUTE_SYSTEM) ? "MUTED save " : (m & MUTE_USER) ? "MUTED      "
                                                                               : "MUTED boot ";
        lcd_draw_text(0, 128, why, 2, C_RED, C_BLACK);
    }

    snprintf(line, sizeof(line), "%" PRIu32 "/s dsp %" PRIu32 "us   ", rate, st->dsp_us_max);
    lcd_draw_text(0, 160, line, 2, C_YELLOW, C_BLACK);
    snprintf(line, sizeof(line), "und %-4" PRIu32 " up %" PRIu32 "s   ", st->underruns, uptime_s);
    lcd_draw_text(0, 182, line, 2, C_YELLOW, C_BLACK);
}

// ---------- UI task ----------

static void handle_button(button_event_t ev)
{
    if (ev == BUTTON_SHORT) {
        out_mode_t m = (audio_get_out_mode() + 1) % OUT_MODE_COUNT;
        audio_set_out_mode(m);
        draw_mode(m);
        ESP_LOGI(TAG, "button -> %s", mode_log_name(m));
    } else {
        bool mute = !(audio_mute_mask() & MUTE_USER);
        audio_mute(MUTE_USER, mute);
        ESP_LOGI(TAG, "button (long) -> %s", mute ? "muted" : "unmuted");
    }
}

static void ui_task(void *arg)
{
    lcd_init();
    draw_static_screen();
    button_init(xTaskGetCurrentTaskHandle());

    uint32_t last_blocks = 0;
    TickType_t last_refresh = xTaskGetTickCount();
    uint32_t refreshes = 0;

    for (;;) {
        // Sleep until the next refresh is due, or wake early on a button press.
        TickType_t now = xTaskGetTickCount();
        TickType_t due = last_refresh + pdMS_TO_TICKS(REFRESH_MS);
        TickType_t wait = (int32_t)(due - now) > 0 ? due - now : 0;

        if (ulTaskNotifyTake(pdTRUE, wait) && button_confirm_press()) {
            handle_button(button_wait_release());
        }

        now = xTaskGetTickCount();
        if ((int32_t)(now - due) < 0) continue;     // woke early for the button

        audio_stats_t st;
        audio_get_stats(&st);
        uint32_t elapsed_ms = (now - last_refresh) * portTICK_PERIOD_MS;
        uint32_t rate = elapsed_ms ? (st.blocks - last_blocks) * 1000 / elapsed_ms : 0;
        last_blocks = st.blocks;
        last_refresh = now;
        refreshes++;

        draw_dynamic(rate, &st, refreshes * REFRESH_MS / 1000);

        if (console_status_log_enabled() && refreshes % 2 == 0) {
            ESP_LOGI(TAG, "out=%s mute=0x%" PRIx32 " rate=%" PRIu32 "/s under=%" PRIu32
                     " dsp_max=%" PRIu32 "us",
                     mode_log_name(audio_get_out_mode()), audio_mute_mask(), rate,
                     st.underruns, st.dsp_us_max);
        }
    }
}

// ---------- boot ----------

void app_main(void)
{
    s_reset_reason = esp_reset_reason();
    ESP_LOGI(TAG, "boot (reset reason: %s)", reset_reason_str(s_reset_reason));
    if (reset_was_fault(s_reset_reason)) {
        ESP_LOGW(TAG, "recovered from a fault reset; outputs stay muted until audio is running");
    }

    presets_init();
    dsp_params_t p;
    if (!preset_load_boot(&p)) dsp_default_params(&p);

    uint32_t fs;
    StreamBufferHandle_t src = source_start(&fs);   // core 0: MP3 or tone

    dsp_init((float)fs, &p);
    audio_start(fs, src);                           // core 1, starts MUTED
    leds_start();
    xTaskCreatePinnedToCore(ui_task, "ui", 4096, NULL, 5, NULL, 0);

    // Unmute only once the audio task is running and the source is delivering.
    for (int i = 0; i < 300 && !audio_is_running(); i++) vTaskDelay(pdMS_TO_TICKS(10));
    audio_mute(MUTE_BOOT, false);
    ESP_LOGI(TAG, "audio running: unmuted");

    dsp_print_coeffs();
    console_start();
}
