// Status LEDs.
//   RUN  (PIN_LED_RUN,  plain digital output): on while audio is playing.
//   MUTE (PIN_LED_MUTE, LEDC PWM):              slow "breathing" while muted, off otherwise.
#pragma once

void leds_start(void);
