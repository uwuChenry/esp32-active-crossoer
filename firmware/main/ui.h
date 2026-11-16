// User interface: ST7789 home/status screen + settings menu, driven by the
// pushbutton and the rotary encoder. Runs as one task on core 0.
//
// Home screen:   turn = volume     press = open menu      hold = mute toggle
// In the menu (encoder):      turn = move / adjust   press = select / done   hold = back
// In the menu (button only):  press = next / +step   hold = select / done
//   (button-only mode is used until the encoder is turned for the first time)
#pragma once
#include "esp_system.h"

void ui_start(esp_reset_reason_t reset_reason);
