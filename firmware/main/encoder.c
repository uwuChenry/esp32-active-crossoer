// Quadrature decoding in hardware: two PCNT channels count every edge of A and
// B, using the other signal's level to decide direction (x4 decoding). The CPU
// only reads the counter, so no edges are missed however fast the knob turns.
//
// The AMT103 has push-pull 5 V outputs; each goes through a 4.7k (series) /
// 10k (to GND) divider. The internal pull-DOWN is enabled so the inputs sit low
// (no phantom counts) before the encoder is wired; with the divider fitted it
// barely changes the high level (~3.2 V).

#include "encoder.h"

#include "driver/gpio.h"
#include "driver/pulse_cnt.h"
#include "esp_log.h"
#include "pins.h"

static const char *TAG = "encoder";

#define PCNT_LIMIT 30000

static pcnt_unit_handle_t s_unit;
static int s_steps_reported;
static bool s_seen;

void encoder_init(void)
{
    // accum_count: the driver extends the 16-bit hardware counter in software
    // each time it hits a limit, so pcnt_unit_get_count() never wraps.
    pcnt_unit_config_t unit_cfg = {
        .high_limit = PCNT_LIMIT,
        .low_limit = -PCNT_LIMIT,
        .flags.accum_count = 1,
    };
    ESP_ERROR_CHECK(pcnt_new_unit(&unit_cfg, &s_unit));
    ESP_ERROR_CHECK(pcnt_unit_add_watch_point(s_unit, PCNT_LIMIT));
    ESP_ERROR_CHECK(pcnt_unit_add_watch_point(s_unit, -PCNT_LIMIT));

    // Ignore pulses shorter than 1 us (noise on the wires).
    pcnt_glitch_filter_config_t filter = { .max_glitch_ns = 1000 };
    ESP_ERROR_CHECK(pcnt_unit_set_glitch_filter(s_unit, &filter));

    pcnt_chan_config_t a_cfg = { .edge_gpio_num = PIN_ENC_A, .level_gpio_num = PIN_ENC_B };
    pcnt_chan_config_t b_cfg = { .edge_gpio_num = PIN_ENC_B, .level_gpio_num = PIN_ENC_A };
    pcnt_channel_handle_t ch_a, ch_b;
    ESP_ERROR_CHECK(pcnt_new_channel(s_unit, &a_cfg, &ch_a));
    ESP_ERROR_CHECK(pcnt_new_channel(s_unit, &b_cfg, &ch_b));

    ESP_ERROR_CHECK(pcnt_channel_set_edge_action(ch_a, PCNT_CHANNEL_EDGE_ACTION_DECREASE,
                                                 PCNT_CHANNEL_EDGE_ACTION_INCREASE));
    ESP_ERROR_CHECK(pcnt_channel_set_level_action(ch_a, PCNT_CHANNEL_LEVEL_ACTION_KEEP,
                                                  PCNT_CHANNEL_LEVEL_ACTION_INVERSE));
    ESP_ERROR_CHECK(pcnt_channel_set_edge_action(ch_b, PCNT_CHANNEL_EDGE_ACTION_INCREASE,
                                                 PCNT_CHANNEL_EDGE_ACTION_DECREASE));
    ESP_ERROR_CHECK(pcnt_channel_set_level_action(ch_b, PCNT_CHANNEL_LEVEL_ACTION_KEEP,
                                                  PCNT_CHANNEL_LEVEL_ACTION_INVERSE));

    // Internal pull-up OFF (the divider sets the level), pull-down ON (see top).
    gpio_pullup_dis(PIN_ENC_A);
    gpio_pullup_dis(PIN_ENC_B);
    gpio_pulldown_en(PIN_ENC_A);
    gpio_pulldown_en(PIN_ENC_B);

    ESP_ERROR_CHECK(pcnt_unit_enable(s_unit));
    ESP_ERROR_CHECK(pcnt_unit_clear_count(s_unit));
    ESP_ERROR_CHECK(pcnt_unit_start(s_unit));
    ESP_LOGI(TAG, "PCNT quadrature on A=%d B=%d", PIN_ENC_A, PIN_ENC_B);
}

int encoder_take_steps(void)
{
    int count = 0;
    pcnt_unit_get_count(s_unit, &count);

    // x4 decoding: 4 * ENC_PPR counts per turn. Scale the absolute count to
    // steps (floor, so it behaves the same in both directions) and report
    // only the change; the fractional part simply carries over.
    const int64_t counts_per_rev = 4LL * ENC_PPR;
    int64_t num = (int64_t)count * ENC_STEPS_PER_REV;
    int64_t total = num >= 0 ? num / counts_per_rev : -((-num + counts_per_rev - 1) / counts_per_rev);

    int steps = (int)(total - s_steps_reported);
    if (steps == 0) return 0;
    s_steps_reported = (int)total;
    s_seen = true;
    return ENC_REVERSE ? -steps : steps;
}

bool encoder_seen(void)
{
    return s_seen;
}
