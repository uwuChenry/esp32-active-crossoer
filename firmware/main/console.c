#include "console.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "esp_console.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "audio.h"
#include "dsp.h"
#include "presets.h"
#include "source.h"

static volatile bool s_status_log;

bool console_status_log_enabled(void) { return s_status_log; }

// ---------- helpers ----------

static bool parse_float(const char *s, float *out)
{
    char *end;
    float v = strtof(s, &end);
    if (end == s || *end != '\0') return false;
    *out = v;
    return true;
}

static bool parse_int(const char *s, int *out)
{
    char *end;
    long v = strtol(s, &end, 10);
    if (end == s || *end != '\0') return false;
    *out = (int)v;
    return true;
}

static bool parse_onoff(const char *s, bool *out)
{
    if (!strcasecmp(s, "1") || !strcasecmp(s, "on"))  { *out = true;  return true; }
    if (!strcasecmp(s, "0") || !strcasecmp(s, "off")) { *out = false; return true; }
    return false;
}

static int usage(const char *u)
{
    printf("usage: %s\n", u);
    return 1;
}

// ---------- commands ----------

static int cmd_show(int argc, char **argv)
{
    dsp_print_coeffs();
    int cur = preset_current();
    if (cur < 0) printf("preset: none (defaults)\n");
    else         printf("preset: %d\n", cur);
    return 0;
}

static int cmd_xover(int argc, char **argv)
{
    float hz;
    if (argc != 2 || !parse_float(argv[1], &hz)) return usage("xover <hz>");
    dsp_params_t p;
    dsp_get_params(&p);
    p.xover_hz = hz;
    dsp_set_params(&p);
    float eff = dsp_xover_hz();
    if (eff != hz) printf("clamped: %.0f Hz -> %.0f Hz (min %.0f)\n", hz, eff, XOVER_MIN_HZ);
    printf("xover = %.0f Hz\n", eff);
    return 0;
}

static int cmd_vol(int argc, char **argv)
{
    float db;
    if (argc != 2 || !parse_float(argv[1], &db)) return usage("vol <dB, -90..0>");
    if (db > 0.0f) db = 0.0f;
    if (db < -90.0f) db = -90.0f;
    dsp_params_t p;
    dsp_get_params(&p);
    p.volume_db = db;
    dsp_set_params(&p);
    printf("volume = %.1f dB (total %.1f dB with headroom)\n", db, db + DSP_HEADROOM_DB);
    return 0;
}

static int cmd_peq(int argc, char **argv)
{
    const char *u = "peq <1-3> on|off\n"
                    "       peq <1-3> peak|lowshelf|highshelf <hz> <q> <gain_dB>";
    int band;
    if (argc < 3 || !parse_int(argv[1], &band) || band < 1 || band > DSP_NUM_PEQ) return usage(u);

    dsp_params_t p;
    dsp_get_params(&p);
    peq_band_t *b = &p.peq[band - 1];

    bool on;
    if (argc == 3 && parse_onoff(argv[2], &on)) {
        b->on = on;
    } else if (argc == 6) {
        peq_type_t t;
        if      (!strcasecmp(argv[2], "peak"))      t = PEQ_PEAK;
        else if (!strcasecmp(argv[2], "lowshelf"))  t = PEQ_LOWSHELF;
        else if (!strcasecmp(argv[2], "highshelf")) t = PEQ_HIGHSHELF;
        else return usage(u);
        float hz, q, g;
        if (!parse_float(argv[3], &hz) || !parse_float(argv[4], &q) || !parse_float(argv[5], &g)) {
            return usage(u);
        }
        *b = (peq_band_t){ .on = true, .type = t, .hz = hz, .q = q, .gain_db = g };
    } else {
        return usage(u);
    }
    dsp_set_params(&p);
    printf("peq%d: %s %s %.1f Hz Q %.3f %+.1f dB\n", band, b->on ? "ON" : "off",
           dsp_peq_type_name(b->type), b->hz, b->q, b->gain_db);
    return 0;
}

static int cmd_bypass(int argc, char **argv)
{
    bool on;
    if (argc != 2 || !parse_onoff(argv[1], &on)) return usage("bypass on|off   (EQ only; crossover always on)");
    dsp_params_t p;
    dsp_get_params(&p);
    p.eq_bypass = on;
    dsp_set_params(&p);
    printf("eq bypass %s\n", on ? "ON" : "off");
    return 0;
}

static int cmd_out(int argc, char **argv)
{
    const char *u = "out w|t gain <dB> | delay <samples> | invert on|off";
    if (argc != 4) return usage(u);
    int o;
    if      (!strcasecmp(argv[1], "w")) o = OUT_W;
    else if (!strcasecmp(argv[1], "t")) o = OUT_T;
    else return usage(u);

    dsp_params_t p;
    dsp_get_params(&p);
    float f; int i; bool b;
    if (!strcasecmp(argv[2], "gain") && parse_float(argv[3], &f))           p.out[o].gain_db = f;
    else if (!strcasecmp(argv[2], "delay") && parse_int(argv[3], &i))       p.out[o].delay = i;
    else if (!strcasecmp(argv[2], "invert") && parse_onoff(argv[3], &b))    p.out[o].invert = b;
    else return usage(u);
    dsp_set_params(&p);
    printf("%s: gain %+.1f dB, delay %d, polarity %s\n", o == OUT_W ? "woofer" : "tweeter",
           p.out[o].gain_db, p.out[o].delay, p.out[o].invert ? "inverted" : "normal");
    return 0;
}

static int cmd_mute(int argc, char **argv)
{
    bool on;
    if (argc == 1) on = !(audio_mute_mask() & MUTE_USER);   // toggle
    else if (argc != 2 || !parse_onoff(argv[1], &on)) return usage("mute [on|off]");
    audio_mute(MUTE_USER, on);
    printf("%s\n", on ? "muted" : "unmuted");
    return 0;
}

static int cmd_save(int argc, char **argv)
{
    int slot = preset_current() < 0 ? 0 : preset_current();
    if (argc == 2 && (!parse_int(argv[1], &slot))) return usage("save [0-3]");
    if (argc > 2 || slot < 0 || slot >= PRESET_SLOTS) return usage("save [0-3]");
    dsp_params_t p;
    dsp_get_params(&p);
    return preset_save(slot, &p) == ESP_OK ? 0 : 1;
}

static int cmd_load(int argc, char **argv)
{
    int slot;
    if (argc != 2 || !parse_int(argv[1], &slot) || slot < 0 || slot >= PRESET_SLOTS) {
        return usage("load <0-3>");
    }
    return preset_load(slot) == ESP_OK ? 0 : 1;
}

static int cmd_defaults(int argc, char **argv)
{
    dsp_params_t p;
    dsp_default_params(&p);
    dsp_set_params(&p);
    printf("defaults applied (not saved; use 'save' to keep)\n");
    return 0;
}

static int cmd_stat(int argc, char **argv)
{
    audio_stats_t st;
    audio_get_stats(&st);
    source_info_t si;
    source_get_info(&si);
    static const char *kind[] = { "tone", "song", "usb" };
    printf("blocks=%lu under=%lu short=%lu dsp_max=%luus mute=0x%lx playing=%d\n",
           (unsigned long)st.blocks, (unsigned long)st.underruns,
           (unsigned long)st.short_writes, (unsigned long)st.dsp_us_max,
           (unsigned long)audio_mute_mask(), audio_is_playing());
    printf("src=%s %lu Hz buf=%u", kind[si.kind], (unsigned long)si.sample_rate,
           (unsigned)si.buf_bytes);
    if (si.kind == SRC_USB) {
        printf(" streaming=%d fifo=%u (target ~2156) host_vol=%d host_mute=%d\n",
               si.usb_streaming, (unsigned)si.usb_fifo, si.host_volume, si.host_mute);
    } else {
        printf(" loops=%lu mp3err=%lu\n", (unsigned long)si.loops,
               (unsigned long)si.decode_errors);
    }
    return 0;
}

static int cmd_log(int argc, char **argv)
{
    bool on;
    if (argc != 2 || !parse_onoff(argv[1], &on)) return usage("log on|off");
    s_status_log = on;
    return 0;
}

static int cmd_wdt_test(int argc, char **argv)
{
    audio_wdt_test();
    return 0;
}

// ---------- start ----------

static void reg(const char *name, const char *help, esp_console_cmd_func_t fn)
{
    const esp_console_cmd_t cmd = { .command = name, .help = help, .func = fn };
    ESP_ERROR_CHECK(esp_console_cmd_register(&cmd));
}

void console_start(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t rc = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    rc.prompt = "xover> ";
    rc.max_cmdline_length = 128;
    rc.task_stack_size = 6144;
    rc.task_core_id = 0;            // keep core 1 for audio

#if CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG
    esp_console_dev_usb_serial_jtag_config_t hw = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_usb_serial_jtag(&hw, &rc, &repl));
#else
    esp_console_dev_uart_config_t hw = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_uart(&hw, &rc, &repl));
#endif

    esp_console_register_help_command();
    reg("show",     "Print all DSP settings and biquad coefficients", cmd_show);
    reg("xover",    "xover <hz>: crossover frequency (clamped to the tweeter minimum)", cmd_xover);
    reg("vol",      "vol <dB>: master volume, -90..0", cmd_vol);
    reg("peq",      "peq <1-3> on|off  |  peq <1-3> peak|lowshelf|highshelf <hz> <q> <gain_dB>", cmd_peq);
    reg("bypass",   "bypass on|off: EQ bypass (crossover always stays on)", cmd_bypass);
    reg("out",      "out w|t gain <dB> | delay <samples> | invert on|off", cmd_out);
    reg("mute",     "mute [on|off]: toggle or set the user mute", cmd_mute);
    reg("save",     "save [0-3]: save current settings to a preset slot (NVS)", cmd_save);
    reg("load",     "load <0-3>: load a preset slot", cmd_load);
    reg("defaults", "Apply default settings (not saved)", cmd_defaults);
    reg("stat",     "Print audio / source counters once", cmd_stat);
    reg("log",      "log on|off: 1 Hz status line", cmd_log);
    reg("wdt_test", "Hang the audio task to demo the watchdog reset", cmd_wdt_test);

    ESP_ERROR_CHECK(esp_console_start_repl(repl));
}
