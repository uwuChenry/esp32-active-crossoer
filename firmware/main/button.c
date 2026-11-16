#include "button.h"

#include "driver/gpio.h"
#include "esp_attr.h"
#include "pins.h"

#define DEBOUNCE_MS   30    // wait this long, then the contacts have settled
#define LOCKOUT_MS    150   // ignore new presses this soon after the last one

static TaskHandle_t s_notify;
static TickType_t s_last_press;

static void IRAM_ATTR button_isr(void *arg)
{
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR(s_notify, &woken);
    portYIELD_FROM_ISR(woken);
}

void button_init(TaskHandle_t notify_task)
{
    s_notify = notify_task;

    gpio_config_t io = {
        .pin_bit_mask = 1ULL << PIN_BUTTON,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,      // pressed = pulled to GND
    };
    ESP_ERROR_CHECK(gpio_config(&io));
    ESP_ERROR_CHECK(gpio_install_isr_service(0));
    ESP_ERROR_CHECK(gpio_isr_handler_add(PIN_BUTTON, button_isr, NULL));
}

bool button_confirm_press(void)
{
    vTaskDelay(pdMS_TO_TICKS(DEBOUNCE_MS));
    ulTaskNotifyTake(pdTRUE, 0);             // drop notifications from the bounce

    // Release bounce also makes falling edges, but by now the pin reads high.
    if (gpio_get_level(PIN_BUTTON) != 0) return false;

    TickType_t now = xTaskGetTickCount();
    if (now - s_last_press < pdMS_TO_TICKS(LOCKOUT_MS)) return false;
    s_last_press = now;
    return true;
}

button_event_t button_wait_release(void)
{
    // Called right after button_confirm_press(): the button is down.
    // A long press is reported while still held; the later release only makes
    // bounce edges, which button_confirm_press() rejects (pin reads high).
    TickType_t start = xTaskGetTickCount();
    while (gpio_get_level(PIN_BUTTON) == 0) {
        if (xTaskGetTickCount() - start >= pdMS_TO_TICKS(BUTTON_LONG_MS)) {
            return BUTTON_LONG;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return BUTTON_SHORT;
}

bool button_is_down(void)
{
    return gpio_get_level(PIN_BUTTON) == 0;
}
