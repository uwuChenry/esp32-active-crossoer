// AMT103 quadrature encoder on PIN_ENC_A / PIN_ENC_B, counted in hardware by
// the PCNT (pulse counter) peripheral.
#pragma once
#include <stdbool.h>

// Must match the AMT103 DIP-switch resolution (pulses per revolution per
// channel). Factory default is 2048. Any setting works; only this number changes.
#define ENC_PPR             2048

// How many UI steps one full turn of the knob gives (volume: 0.5 dB per step).
#define ENC_STEPS_PER_REV   48

#define ENC_REVERSE         0     // set to 1 to flip direction (or swap the A/B wires)

void encoder_init(void);

// Whole steps turned since the last call (+ = clockwise). Fractions are kept.
int encoder_take_steps(void);

// True once the encoder has ever been turned (used to switch the UI from
// button-only navigation to encoder navigation).
bool encoder_seen(void);
