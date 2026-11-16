// UI task: home screen, settings menu, button + encoder input.
//
// Every setting change goes through dsp_get_params() / dsp_set_params(), the
// same path the serial console uses, so coefficients are always recomputed
// outside the audio task and swapped in atomically.

#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "nvs.h"
#include "audio.h"
#include "button.h"
#include "console.h"
#include "dsp.h"
#include "encoder.h"
#include "lcd.h"
#include "presets.h"
#include "source.h"

static const char *TAG = "ui";

#define POLL_MS          15       // encoder poll / UI loop period
#define REFRESH_MS       500      // home screen stats refresh
#define MENU_TIMEOUT_MS  30000    // back to home after this long without input
#define TOAST_MS         1500
#define MENU_CLICKS_PER_ROW  2    // encoder clicks per menu row (value editing stays 1:1)

#define C_TITLE_BG  RGB565(0, 0, 120)
#define C_DIM       RGB565(90, 90, 90)

// ============================================================ parameters

static dsp_params_t P;            // working copy for the menu

static void p_get(void)   { dsp_get_params(&P); }
static void p_apply(void) { dsp_set_params(&P); }

// Step helpers. `bo` = button-only mode: bigger steps, and wrap at the ends
// (a single button can only go "up").
static float step_add(float v, int dir, float fine, float coarse, float lo, float hi, bool bo)
{
    float n = v + dir * (bo ? coarse : fine);
    if (n > hi + 1e-4f) n = bo ? lo : hi;
    if (n < lo - 1e-4f) n = bo ? hi : lo;
    return n;
}

static float step_mul(float v, int dir, float fine_oct, float coarse_oct, float lo, float hi, bool bo)
{
    float n = v * powf(2.0f, dir * (bo ? coarse_oct : fine_oct));
    if (n > hi * 1.0001f) n = bo ? lo : hi;
    if (n < lo * 0.9999f) n = bo ? hi : lo;
    return n;
}

static int step_int(int v, int dir, int fine, int coarse, int lo, int hi, bool bo)
{
    int n = v + dir * (bo ? coarse : fine);
    if (n > hi) n = bo ? lo : hi;
    if (n < lo) n = bo ? hi : lo;
    return n;
}

static int cycle(int v, int dir, int count)
{
    return ((v + dir) % count + count) % count;
}

static void fmt_hz(float hz, char *o, size_t n)
{
    if (hz >= 10000.0f)     snprintf(o, n, "%.1fk", hz / 1000.0f);
    else if (hz >= 1000.0f) snprintf(o, n, "%.2fk", hz / 1000.0f);
    else                    snprintf(o, n, "%.0fHz", hz);
}

// ============================================================ menu items

typedef enum { IT_SUB, IT_VAL, IT_TOGGLE, IT_ACTION, IT_BACK } kind_t;

typedef struct menu_s menu_t;
typedef struct {
    const char *label;
    kind_t kind;
    const menu_t *sub;                                 // IT_SUB
    void (*fmt)(int ctx, char *out, size_t n);         // value text (may be NULL)
    void (*step)(int ctx, int dir, bool bo);           // IT_VAL adjust / IT_TOGGLE flip
    void (*act)(int ctx);                              // IT_ACTION
    int ctx;
} item_t;

struct menu_s {
    const char *title;
    const item_t *items;
    int n;
};

static int  s_slot;               // preset slot chosen in the Presets menu
static char s_toast[40];
static TickType_t s_toast_until;

static void toast(const char *msg)
{
    snprintf(s_toast, sizeof(s_toast), "%s", msg);
    s_toast_until = xTaskGetTickCount() + pdMS_TO_TICKS(TOAST_MS);
}

// --- crossover / volume / bypass / output / mute
static void fmt_xover(int c, char *o, size_t n)  { fmt_hz(dsp_xover_hz(), o, n); }
static void step_xover(int c, int d, bool bo)
{
    p_get();
    P.xover_hz = step_add(P.xover_hz, d, 10.0f, 100.0f, XOVER_MIN_HZ, 5000.0f, bo);
    p_apply();
}
static void fmt_vol(int c, char *o, size_t n)    { snprintf(o, n, "%.1fdB", P.volume_db); }
static void step_vol(int c, int d, bool bo)
{
    p_get();
    P.volume_db = step_add(P.volume_db, d, 0.5f, 2.0f, -60.0f, 0.0f, bo);
    p_apply();
}
static void fmt_bypass(int c, char *o, size_t n) { snprintf(o, n, "%s", P.eq_bypass ? "ON" : "off"); }
static void step_bypass(int c, int d, bool bo)   { p_get(); P.eq_bypass = !P.eq_bypass; p_apply(); }

static const char *out_mode_name(out_mode_t m)
{
    switch (m) {
    case OUT_WOOFER_ONLY:  return "W only";
    case OUT_TWEETER_ONLY: return "T only";
    default:               return "W+T";
    }
}
static void fmt_outmode(int c, char *o, size_t n) { snprintf(o, n, "%s", out_mode_name(audio_get_out_mode())); }
static void step_outmode(int c, int d, bool bo)
{
    audio_set_out_mode((out_mode_t)cycle(audio_get_out_mode(), d, OUT_MODE_COUNT));
}
static void fmt_mute(int c, char *o, size_t n)   { snprintf(o, n, "%s", (audio_mute_mask() & MUTE_USER) ? "ON" : "off"); }
static void step_mute(int c, int d, bool bo)     { audio_mute(MUTE_USER, !(audio_mute_mask() & MUTE_USER)); }

// --- PEQ band (ctx = band index)
static void fmt_peq_on(int b, char *o, size_t n)   { snprintf(o, n, "%s", P.peq[b].on ? "ON" : "off"); }
static void step_peq_on(int b, int d, bool bo)     { p_get(); P.peq[b].on = !P.peq[b].on; p_apply(); }
static void fmt_peq_type(int b, char *o, size_t n)
{
    static const char *names[] = { "peak", "lo shelf", "hi shelf" };
    snprintf(o, n, "%s", names[P.peq[b].type % PEQ_TYPE_COUNT]);
}
static void step_peq_type(int b, int d, bool bo)
{
    p_get(); P.peq[b].type = (peq_type_t)cycle(P.peq[b].type, d, PEQ_TYPE_COUNT); p_apply();
}
static void fmt_peq_hz(int b, char *o, size_t n)   { fmt_hz(P.peq[b].hz, o, n); }
static void step_peq_hz(int b, int d, bool bo)
{
    // 1/12 octave per click (1/3 octave per press in button-only mode)
    p_get(); P.peq[b].hz = step_mul(P.peq[b].hz, d, 1.0f / 12, 1.0f / 3, 20.0f, 20000.0f, bo); p_apply();
}
static void fmt_peq_q(int b, char *o, size_t n)    { snprintf(o, n, "%.2f", P.peq[b].q); }
static void step_peq_q(int b, int d, bool bo)
{
    p_get(); P.peq[b].q = step_mul(P.peq[b].q, d, 1.0f / 8, 1.0f / 2, 0.3f, 8.0f, bo); p_apply();
}
static void fmt_peq_gain(int b, char *o, size_t n) { snprintf(o, n, "%+.1fdB", P.peq[b].gain_db); }
static void step_peq_gain(int b, int d, bool bo)
{
    p_get(); P.peq[b].gain_db = step_add(P.peq[b].gain_db, d, 0.5f, 1.5f, -15.0f, 15.0f, bo); p_apply();
}

// --- outputs (ctx = OUT_W / OUT_T)
static void fmt_out_gain(int o_, char *o, size_t n)  { snprintf(o, n, "%+.1fdB", P.out[o_].gain_db); }
static void step_out_gain(int o_, int d, bool bo)
{
    p_get(); P.out[o_].gain_db = step_add(P.out[o_].gain_db, d, 0.5f, 1.0f, -20.0f, 6.0f, bo); p_apply();
}
static void fmt_out_delay(int o_, char *o, size_t n)
{
    source_info_t si;
    source_get_info(&si);
    snprintf(o, n, "%d %.0fus", P.out[o_].delay, P.out[o_].delay * 1e6f / si.sample_rate);
}
static void step_out_delay(int o_, int d, bool bo)
{
    p_get(); P.out[o_].delay = step_int(P.out[o_].delay, d, 1, 5, 0, DSP_DELAY_MAX, bo); p_apply();
}
static void fmt_out_inv(int o_, char *o, size_t n)   { snprintf(o, n, "%s", P.out[o_].invert ? "INVERT" : "normal"); }
static void step_out_inv(int o_, int d, bool bo)     { p_get(); P.out[o_].invert = !P.out[o_].invert; p_apply(); }

// --- presets
static void fmt_slot(int c, char *o, size_t n)  { snprintf(o, n, "P%d", s_slot); }
static void step_slot(int c, int d, bool bo)    { s_slot = cycle(s_slot, d, PRESET_SLOTS); }
static void act_save(int c)
{
    char msg[32];
    p_get();
    bool ok = preset_save(s_slot, &P) == ESP_OK;
    snprintf(msg, sizeof(msg), ok ? "Saved to P%d" : "Save to P%d FAILED", s_slot);
    toast(msg);
}
static void act_load(int c)
{
    char msg[32];
    esp_err_t err = preset_load(s_slot);
    if (err == ESP_OK)                   snprintf(msg, sizeof(msg), "Loaded P%d", s_slot);
    else if (err == ESP_ERR_NVS_NOT_FOUND) snprintf(msg, sizeof(msg), "P%d is empty", s_slot);
    else                                 snprintf(msg, sizeof(msg), "Load P%d FAILED", s_slot);
    toast(msg);
}

// --- watchdog demo: needs two presses within the toast time, so a stray
// click can't reset the board in the middle of music.
static TickType_t s_wdt_armed_until;
static void act_wdt(int c)
{
    TickType_t now = xTaskGetTickCount();
    if (s_wdt_armed_until && (int32_t)(now - s_wdt_armed_until) < 0) {
        s_wdt_armed_until = 0;
        toast("Audio task hung: reset in 2s");
        audio_wdt_test();
    } else {
        s_wdt_armed_until = now + pdMS_TO_TICKS(TOAST_MS);
        toast("Press again to hang audio");
    }
}

// --- menu tables (sub-menus first so the main menu can point at them)
#define PEQ_ITEMS(b) {                                                   \
    { "On",     IT_TOGGLE, NULL, fmt_peq_on,   step_peq_on,   NULL, b }, \
    { "Type",   IT_VAL,    NULL, fmt_peq_type, step_peq_type, NULL, b }, \
    { "Freq",   IT_VAL,    NULL, fmt_peq_hz,   step_peq_hz,   NULL, b }, \
    { "Q",      IT_VAL,    NULL, fmt_peq_q,    step_peq_q,    NULL, b }, \
    { "Gain",   IT_VAL,    NULL, fmt_peq_gain, step_peq_gain, NULL, b }, \
    { "< Back", IT_BACK,   NULL, NULL, NULL, NULL, 0 } }

#define OUT_ITEMS(o) {                                                      \
    { "Gain",     IT_VAL,    NULL, fmt_out_gain,  step_out_gain,  NULL, o }, \
    { "Delay",    IT_VAL,    NULL, fmt_out_delay, step_out_delay, NULL, o }, \
    { "Polarity", IT_TOGGLE, NULL, fmt_out_inv,   step_out_inv,   NULL, o }, \
    { "< Back",   IT_BACK,   NULL, NULL, NULL, NULL, 0 } }

static const item_t peq1_items[] = PEQ_ITEMS(0);
static const item_t peq2_items[] = PEQ_ITEMS(1);
static const item_t peq3_items[] = PEQ_ITEMS(2);
static const item_t woof_items[] = OUT_ITEMS(OUT_W);
static const item_t twee_items[] = OUT_ITEMS(OUT_T);
static const item_t preset_items[] = {
    { "Slot",   IT_VAL,    NULL, fmt_slot, step_slot, NULL,     0 },
    { "Save",   IT_ACTION, NULL, NULL,     NULL,      act_save, 0 },
    { "Load",   IT_ACTION, NULL, NULL,     NULL,      act_load, 0 },
    { "< Back", IT_BACK,   NULL, NULL,     NULL,      NULL,     0 },
};

#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))
static const menu_t m_peq1   = { "PEQ 1",   peq1_items,   N(peq1_items) };
static const menu_t m_peq2   = { "PEQ 2",   peq2_items,   N(peq2_items) };
static const menu_t m_peq3   = { "PEQ 3",   peq3_items,   N(peq3_items) };
static const menu_t m_woof   = { "Woofer",  woof_items,   N(woof_items) };
static const menu_t m_twee   = { "Tweeter", twee_items,   N(twee_items) };
static const menu_t m_preset = { "Presets", preset_items, N(preset_items) };

static const item_t main_items[] = {
    { "Crossover", IT_VAL,    NULL,      fmt_xover,   step_xover,   NULL, 0 },
    { "Volume",    IT_VAL,    NULL,      fmt_vol,     step_vol,     NULL, 0 },
    { "PEQ 1",     IT_SUB,    &m_peq1,   NULL,        NULL,         NULL, 0 },
    { "PEQ 2",     IT_SUB,    &m_peq2,   NULL,        NULL,         NULL, 0 },
    { "PEQ 3",     IT_SUB,    &m_peq3,   NULL,        NULL,         NULL, 0 },
    { "EQ bypass", IT_TOGGLE, NULL,      fmt_bypass,  step_bypass,  NULL, 0 },
    { "Woofer",    IT_SUB,    &m_woof,   NULL,        NULL,         NULL, 0 },
    { "Tweeter",   IT_SUB,    &m_twee,   NULL,        NULL,         NULL, 0 },
    { "Output",    IT_VAL,    NULL,      fmt_outmode, step_outmode, NULL, 0 },
    { "Mute",      IT_TOGGLE, NULL,      fmt_mute,    step_mute,    NULL, 0 },
    { "Presets",   IT_SUB,    &m_preset, NULL,        NULL,         NULL, 0 },
    { "WDT test",  IT_ACTION, NULL,      NULL,        NULL,         act_wdt, 0 },
    { "< Exit",    IT_BACK,   NULL,      NULL,        NULL,         NULL, 0 },
};
static const menu_t m_main = { "Settings", main_items, N(main_items) };

// ============================================================ menu state

#define MAX_DEPTH  3
#define ROWS       8
#define ROW_Y0     36
#define ROW_H      24

typedef struct { const menu_t *m; int cur; int top; } level_t;

static bool    s_in_menu;
static bool    s_editing;
static level_t s_stack[MAX_DEPTH];
static int     s_depth;                 // index of current level
static TickType_t s_last_input;
static esp_reset_reason_t s_reset_reason;
static int     s_move_acc;              // encoder clicks not yet turned into a row move

static level_t *lvl(void) { return &s_stack[s_depth]; }
static bool button_only(void) { return !encoder_seen(); }

// ============================================================ drawing

static void draw_hint(void)
{
    const char *h;
    uint16_t col = C_GREY;
    if (s_toast_until && (int32_t)(xTaskGetTickCount() - s_toast_until) < 0) {
        h = s_toast;
        col = C_YELLOW;
    } else if (button_only()) {
        h = s_editing ? "press: +step      hold: done" : "press: next       hold: select";
    } else {
        h = s_editing ? "turn: adjust   press/hold: done" : "turn: move  press: ok  hold: back";
    }
    char line[41];
    snprintf(line, sizeof(line), "%-40s", h);
    lcd_draw_text(0, 228, line, 1, col, C_BLACK);
}

static void draw_row(int idx)
{
    level_t *L = lvl();
    int r = idx - L->top;
    if (r < 0 || r >= ROWS) return;
    int y = ROW_Y0 + r * ROW_H;

    if (idx >= L->m->n) {               // empty row below the last item
        lcd_fill_rect(0, y, LCD_W, ROW_H, C_BLACK);
        return;
    }
    const item_t *it = &L->m->items[idx];
    bool sel = idx == L->cur;
    uint16_t bg = !sel ? C_BLACK : (s_editing ? C_YELLOW : C_CYAN);
    uint16_t fg = !sel ? (it->kind == IT_BACK ? C_DIM : C_WHITE) : C_BLACK;

    char val[16] = "";
    if (it->fmt) it->fmt(it->ctx, val, sizeof(val));
    else if (it->kind == IT_SUB) snprintf(val, sizeof(val), ">");

    // 19 characters at scale 2 (12 px each) starting at x = 6.
    char line[24];
    int vlen = (int)strlen(val);
    snprintf(line, sizeof(line), "%-*.*s%s", 19 - vlen, 19 - vlen, it->label, val);

    lcd_fill_rect(0, y, LCD_W, ROW_H, bg);
    lcd_draw_text(6, y + 4, line, 2, fg, bg);
}

static void draw_menu_full(void)
{
    level_t *L = lvl();
    lcd_fill_rect(0, 0, LCD_W, 30, C_TITLE_BG);
    char title[24];
    snprintf(title, sizeof(title), "%s", L->m->title);
    lcd_draw_text(6, 7, title, 2, C_WHITE, C_TITLE_BG);
    lcd_fill_rect(0, 30, LCD_W, ROW_Y0 - 30, C_BLACK);
    p_get();
    for (int i = L->top; i < L->top + ROWS; i++) draw_row(i);
    lcd_fill_rect(0, ROW_Y0 + ROWS * ROW_H, LCD_W, 228 - (ROW_Y0 + ROWS * ROW_H), C_BLACK);
    draw_hint();
}

// ---------- home screen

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

static void draw_home_mode(void)
{
    char line[24];
    snprintf(line, sizeof(line), "OUT %-8s", out_mode_name(audio_get_out_mode()));
    lcd_draw_text(0, 62, line, 2, C_GREEN, C_BLACK);
}

static void draw_home_volume(void)
{
    char line[24];
    p_get();
    int on = 0;
    for (int k = 0; k < DSP_NUM_PEQ; k++) on += P.peq[k].on;
    char preset[4] = "P-";
    if (preset_current() >= 0) snprintf(preset, sizeof(preset), "P%d", preset_current());
    char eq[6];
    if (P.eq_bypass) snprintf(eq, sizeof(eq), "BYP");
    else             snprintf(eq, sizeof(eq), "%d/%d", on, DSP_NUM_PEQ);
    snprintf(line, sizeof(line), "VOL%6.1f %s EQ%-4s", P.volume_db, preset, eq);
    lcd_draw_text(0, 106, line, 2, C_WHITE, C_BLACK);
}

static void draw_home_static(void)
{
    char line[41];
    lcd_fill_rect(0, 0, LCD_W, LCD_H, C_BLACK);
    lcd_draw_text(3, 6, "ECE4180 XOVER", 3, C_CYAN, C_BLACK);
    snprintf(line, sizeof(line), "boot: %-10s push:menu hold:mute", reset_reason_str(s_reset_reason));
    lcd_draw_text(0, 228, line, 1, reset_was_fault(s_reset_reason) ? C_RED : C_GREY, C_BLACK);
    draw_home_mode();
    draw_home_volume();
}

static void draw_home_dynamic(uint32_t rate, const audio_stats_t *st, uint32_t uptime_s)
{
    char line[24];
    source_info_t si;
    source_get_info(&si);

    snprintf(line, sizeof(line), "LR4 %-5.0f Hz", dsp_xover_hz());
    lcd_draw_text(0, 40, line, 2, C_WHITE, C_BLACK);

    switch (si.kind) {
    case SRC_USB:
        snprintf(line, sizeof(line), "USB 48k %-11s",
                 !si.usb_streaming ? "idle" : si.host_mute ? "host mute" : "PLAY");
        break;
    case SRC_SONG:
        snprintf(line, sizeof(line), "SONG %.1fk loop %-3" PRIu32, si.sample_rate / 1000.0f, si.loops);
        break;
    default:
        snprintf(line, sizeof(line), "TONE 1k (no song)  ");
        break;
    }
    lcd_draw_text(0, 84, line, 2, C_WHITE, C_BLACK);

    draw_home_volume();

    uint32_t m = audio_mute_mask();
    if (m == 0) {
        lcd_draw_text(0, 128, "PLAYING     ", 2, C_GREEN, C_BLACK);
    } else {
        const char *why = (m & MUTE_SYSTEM) ? "MUTED save " : (m & MUTE_USER) ? "MUTED      "
                                                                               : "MUTED boot ";
        lcd_draw_text(0, 128, why, 2, C_RED, C_BLACK);
    }

    snprintf(line, sizeof(line), "%" PRIu32 "/s dsp %" PRIu32 "us   ", rate, st->dsp_us_max);
    lcd_draw_text(0, 156, line, 2, C_YELLOW, C_BLACK);
    snprintf(line, sizeof(line), "und %-4" PRIu32 " up %" PRIu32 "s   ", st->underruns, uptime_s);
    lcd_draw_text(0, 178, line, 2, C_YELLOW, C_BLACK);
    // Buffer levels. With USB, "fifo" should hover around 2156 (half of the
    // 4312-byte TinyUSB FIFO at 24-bit): the feedback endpoint holding the clocks locked.
    if (si.kind == SRC_USB) snprintf(line, sizeof(line), "fifo %-4u buf %-5u", (unsigned)si.usb_fifo, (unsigned)si.buf_bytes);
    else                    snprintf(line, sizeof(line), "buf %-6u          ", (unsigned)si.buf_bytes);
    lcd_draw_text(0, 200, line, 2, C_GREY, C_BLACK);
}

// ============================================================ navigation

static void menu_open(void)
{
    s_in_menu = true;
    s_editing = false;
    s_move_acc = 0;
    s_depth = 0;
    s_stack[0] = (level_t){ &m_main, 0, 0 };
    s_slot = preset_current() < 0 ? 0 : preset_current();
    draw_menu_full();
}

static void menu_close(void)
{
    s_in_menu = false;
    s_editing = false;
    draw_home_static();
}

static void menu_back(void)
{
    if (s_depth == 0) {
        menu_close();
    } else {
        s_depth--;
        draw_menu_full();
    }
}

static void menu_move(int delta)
{
    level_t *L = lvl();
    int old = L->cur;
    int n = L->m->n;
    L->cur = ((L->cur + delta) % n + n) % n;
    if (L->cur == old) return;

    int old_top = L->top;
    if (L->cur < L->top) L->top = L->cur;
    if (L->cur >= L->top + ROWS) L->top = L->cur - ROWS + 1;
    if (L->top != old_top) {
        draw_menu_full();
    } else {
        p_get();
        draw_row(old);
        draw_row(L->cur);
    }
}

static void menu_select(void)
{
    level_t *L = lvl();
    const item_t *it = &L->m->items[L->cur];
    switch (it->kind) {
    case IT_SUB:
        if (s_depth + 1 < MAX_DEPTH) {
            s_depth++;
            s_stack[s_depth] = (level_t){ it->sub, 0, 0 };
            draw_menu_full();
        }
        break;
    case IT_VAL:
        s_editing = !s_editing;      // enter or leave edit mode
        p_get();
        draw_row(L->cur);
        draw_hint();
        break;
    case IT_TOGGLE:
        it->step(it->ctx, 1, false);
        p_get();
        draw_row(L->cur);
        break;
    case IT_ACTION:
        it->act(it->ctx);
        draw_hint();                 // shows the toast
        break;
    case IT_BACK:
        menu_back();
        break;
    }
}

static void menu_adjust(int dir, bool bo)
{
    level_t *L = lvl();
    const item_t *it = &L->m->items[L->cur];
    it->step(it->ctx, dir, bo);
    p_get();
    draw_row(L->cur);
}

// ---------- input handlers

static void on_turn(int steps)
{
    if (!s_in_menu) {                 // home: volume, 0.5 dB per click
        p_get();
        P.volume_db = step_add(P.volume_db, steps, 0.5f, 0.5f, -60.0f, 0.0f, false);
        p_apply();
        draw_home_volume();
        return;
    }
    if (s_editing) {
        // Multiple clicks in one poll: apply them one at a time (steps may be multiplicative).
        int dir = steps > 0 ? 1 : -1;
        for (int i = 0; i < (steps > 0 ? steps : -steps); i++) {
            const item_t *it = &lvl()->m->items[lvl()->cur];
            it->step(it->ctx, dir, false);
        }
        p_get();
        draw_row(lvl()->cur);
    } else {
        // Half speed for moving the cursor. Leftover clicks carry over, but a
        // change of direction drops them so reversing responds immediately.
        if (s_move_acc * steps < 0) s_move_acc = 0;
        s_move_acc += steps;
        int rows = s_move_acc / MENU_CLICKS_PER_ROW;
        s_move_acc -= rows * MENU_CLICKS_PER_ROW;
        if (rows) menu_move(rows);
    }
}

static void on_button(button_event_t ev)
{
    if (!s_in_menu) {
        if (ev == BUTTON_SHORT) {
            menu_open();
        } else {
            bool mute = !(audio_mute_mask() & MUTE_USER);
            audio_mute(MUTE_USER, mute);
            ESP_LOGI(TAG, "%s", mute ? "muted" : "unmuted");
        }
        return;
    }

    if (button_only()) {
        // press = next item / +1 step, hold = select / done
        if (ev == BUTTON_SHORT) {
            if (s_editing) menu_adjust(+1, true);
            else           menu_move(+1);
        } else {
            menu_select();
        }
    } else {
        // press = select / done, hold = back (or done while editing)
        if (ev == BUTTON_SHORT) {
            menu_select();
        } else if (s_editing) {
            menu_select();           // leave edit mode
        } else {
            menu_back();
        }
    }
}

// ============================================================ task

static void ui_task(void *arg)
{
    lcd_init();
    encoder_init();
    button_init(xTaskGetCurrentTaskHandle());
    draw_home_static();

    uint32_t last_blocks = 0;
    TickType_t last_refresh = xTaskGetTickCount();
    uint32_t refreshes = 0;
    bool toast_shown = false;
    s_last_input = xTaskGetTickCount();

    for (;;) {
        if (ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(POLL_MS)) && button_confirm_press()) {
            s_last_input = xTaskGetTickCount();
            on_button(button_wait_release());
        }

        int steps = encoder_take_steps();
        if (steps) {
            s_last_input = xTaskGetTickCount();
            on_turn(steps);
        }

        TickType_t now = xTaskGetTickCount();

        if (s_in_menu) {
            // Clear an expired toast once.
            bool toast_live = s_toast_until && (int32_t)(now - s_toast_until) < 0;
            if (toast_shown && !toast_live) draw_hint();
            toast_shown = toast_live;

            if (now - s_last_input > pdMS_TO_TICKS(MENU_TIMEOUT_MS)) menu_close();
        }

        if (now - last_refresh >= pdMS_TO_TICKS(REFRESH_MS)) {
            audio_stats_t st;
            audio_get_stats(&st);
            uint32_t elapsed_ms = (now - last_refresh) * portTICK_PERIOD_MS;
            uint32_t rate = elapsed_ms ? (st.blocks - last_blocks) * 1000 / elapsed_ms : 0;
            last_blocks = st.blocks;
            last_refresh = now;
            refreshes++;

            if (!s_in_menu) {
                draw_home_mode();
                draw_home_dynamic(rate, &st, refreshes * REFRESH_MS / 1000);
            }

            if (console_status_log_enabled() && refreshes % 2 == 0) {
                source_info_t si;
                source_get_info(&si);
                ESP_LOGI(TAG, "mute=0x%" PRIx32 " rate=%" PRIu32 "/s under=%" PRIu32
                         " dsp_max=%" PRIu32 "us buf=%u fifo=%u stream=%d",
                         audio_mute_mask(), rate, st.underruns, st.dsp_us_max,
                         (unsigned)si.buf_bytes, (unsigned)si.usb_fifo, si.usb_streaming);
            }
        }
    }
}

void ui_start(esp_reset_reason_t reset_reason)
{
    s_reset_reason = reset_reason;
    xTaskCreatePinnedToCore(ui_task, "ui", 6144, NULL, 5, NULL, 0);
}
