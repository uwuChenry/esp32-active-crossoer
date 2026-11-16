// Final pin map (see "final project plan.md"). Keep this the single source of truth.
#pragma once
#include "driver/gpio.h"

// ST7789 240x240 LCD on SPI2 (FSPI native pins). Write-only, no MISO.
#define PIN_LCD_SCK   GPIO_NUM_12   // labeled SCL on the module
#define PIN_LCD_MOSI  GPIO_NUM_11   // labeled SDA on the module
#define PIN_LCD_CS    GPIO_NUM_10
#define PIN_LCD_DC    GPIO_NUM_14   // low = command, high = data
#define PIN_LCD_RST   GPIO_NUM_13
// LCD BLK: not connected (module pulls it up = backlight on).

// PCM5102A DAC over I2S. No MCLK: the DAC derives its clock from BCK.
#define PIN_I2S_BCK   GPIO_NUM_4
#define PIN_I2S_WS    GPIO_NUM_5    // LCK on the module
#define PIN_I2S_DOUT  GPIO_NUM_6    // DIN on the module
#define PIN_DAC_XMT   GPIO_NUM_7    // unused: XMT tied to 3V3; muting is done in software

// UI
// Encoder on GPIO36/37: on this ESP32-S3 (8 MB in-package octal PSRAM) GPIO33-37
// are also wired to the PSRAM. Fine while PSRAM is disabled (CONFIG_SPIRAM off,
// as now); enabling PSRAM would require moving the encoder (e.g. to GPIO15/16).
#define PIN_ENC_A     GPIO_NUM_36
#define PIN_ENC_B     GPIO_NUM_37
#define PIN_BUTTON    GPIO_NUM_17
#define PIN_LED_RUN   GPIO_NUM_2
#define PIN_LED_MUTE  GPIO_NUM_1

// Scope timing pin: high while the audio task computes a block.
#define PIN_SCOPE     GPIO_NUM_8
