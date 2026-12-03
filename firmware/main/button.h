#pragma once
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define BUTTON_LONG_MS 600

typedef enum { BUTTON_SHORT, BUTTON_LONG } button_event_t;

// isr only notifies notify_task, debounce happens in the task
void button_init(TaskHandle_t notify_task);

// call after the notification. true = real new press
bool button_confirm_press(void);

button_event_t button_wait_release(void);
