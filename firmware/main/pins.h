#pragma once
#include "driver/gpio.h"

// ST7789 on SPI2
#define PIN_LCD_SCK   GPIO_NUM_12   // SCL
#define PIN_LCD_MOSI  GPIO_NUM_11   // SDA
#define PIN_LCD_CS    GPIO_NUM_10
#define PIN_LCD_DC    GPIO_NUM_14
#define PIN_LCD_RST   GPIO_NUM_13

// PCM5102A, no MCLK
#define PIN_I2S_BCK   GPIO_NUM_4
#define PIN_I2S_WS    GPIO_NUM_5    // LCK
#define PIN_I2S_DOUT  GPIO_NUM_6    // DIN

// 36/37 are shared with PSRAM, move these if PSRAM gets enabled
#define PIN_ENC_A     GPIO_NUM_36
#define PIN_ENC_B     GPIO_NUM_37
#define PIN_BUTTON    GPIO_NUM_17
#define PIN_LED_RUN   GPIO_NUM_2
#define PIN_LED_MUTE  GPIO_NUM_1
