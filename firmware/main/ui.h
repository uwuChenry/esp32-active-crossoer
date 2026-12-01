// User interface: ST7789 home/status screen + settings menu, driven by the
// pushbutton and the rotary encoder. Runs as one task on core 0.
//
// Home screen:   turn = volume     press = open menu      hold = mute toggle
// In the menu:   turn = move / adjust   press = select / done   hold = back
#pragma once
#include "esp_system.h"

void ui_start(esp_reset_reason_t reset_reason);
