// Status LEDs.
//
// PWM breathing: the LEDC peripheral switches the MUTE LED fully on/off 5000
// times a second (too fast to see). The fraction of each period it is on (the
// duty cycle) sets the perceived brightness. A small task changes the duty
// every 20 ms along a smooth curve, so the LED fades up and down: "breathing".
// The curve is squared because the eye's response to brightness isn't linear;
// without it the LED would look like it sits near full brightness most of the time.

#include "leds.h"

#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "audio.h"
#include "pins.h"

#define PWM_MODE       LEDC_LOW_SPEED_MODE
#define PWM_TIMER      LEDC_TIMER_0
#define PWM_CHANNEL    LEDC_CHANNEL_0
#define PWM_FREQ_HZ    5000
#define PWM_RES        LEDC_TIMER_13_BIT
#define PWM_MAX_DUTY   ((1 << 13) - 1)

#define TICK_MS        20
#define BREATH_MS      2500        // one full fade-in + fade-out

static void leds_task(void *arg)
{
    float phase = 0.0f;            // 0..1 through one breath
    for (;;) {
        // RUN LED: plain digital output.
        gpio_set_level(PIN_LED_RUN, audio_is_playing() ? 1 : 0);

        // MUTE LED: PWM duty cycle.
        uint32_t duty = 0;
        if (audio_mute_mask() != 0) {
            float b = 0.5f - 0.5f * cosf(6.2831853f * phase);   // 0 -> 1 -> 0, smooth
            duty = (uint32_t)(b * b * PWM_MAX_DUTY);             // squared: perceptual
            phase += (float)TICK_MS / BREATH_MS;
            if (phase >= 1.0f) phase -= 1.0f;
        } else {
            phase = 0.0f;          // next mute starts from dark
        }
        ledc_set_duty(PWM_MODE, PWM_CHANNEL, duty);
        ledc_update_duty(PWM_MODE, PWM_CHANNEL);

        vTaskDelay(pdMS_TO_TICKS(TICK_MS));
    }
}

void leds_start(void)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << PIN_LED_RUN,
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&io));
    gpio_set_level(PIN_LED_RUN, 0);

    ledc_timer_config_t timer = {
        .speed_mode = PWM_MODE,
        .timer_num = PWM_TIMER,
        .duty_resolution = PWM_RES,
        .freq_hz = PWM_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));

    ledc_channel_config_t ch = {
        .gpio_num = PIN_LED_MUTE,
        .speed_mode = PWM_MODE,
        .channel = PWM_CHANNEL,
        .timer_sel = PWM_TIMER,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&ch));

    xTaskCreatePinnedToCore(leds_task, "leds", 2048, NULL, 3, NULL, 0);
}
