#pragma once
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define BUTTON_LONG_MS 600

typedef enum { BUTTON_SHORT, BUTTON_LONG } button_event_t;

// Pushbutton on PIN_BUTTON to GND, internal pull-up on.
// A falling-edge GPIO interrupt sends a task notification to `notify_task`.
// The ISR only notifies; that task does the debouncing (see button_confirm_press).
void button_init(TaskHandle_t notify_task);

// Call after the notification arrives. Waits out contact bounce, then returns
// true only for a real new press (button still down, not a release bounce, and
// not within the lockout window of the previous press).
bool button_confirm_press(void);

// After a confirmed press: returns BUTTON_LONG as soon as the button has been
// held BUTTON_LONG_MS, or BUTTON_SHORT if it is released before that.
button_event_t button_wait_release(void);

bool button_is_down(void);
