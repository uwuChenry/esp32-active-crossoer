#pragma once
#include <stdint.h>

#define LCD_W 240
#define LCD_H 240

// 8-bit r, g, b -> RGB565
#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

#define C_BLACK  RGB565(0, 0, 0)
#define C_WHITE  RGB565(255, 255, 255)
#define C_RED    RGB565(255, 0, 0)
#define C_GREEN  RGB565(0, 255, 0)
#define C_BLUE   RGB565(0, 0, 255)
#define C_CYAN   RGB565(0, 255, 255)
#define C_YELLOW RGB565(255, 255, 0)
#define C_GREY   RGB565(128, 128, 128)

void lcd_init(void);
void lcd_fill_rect(int x, int y, int w, int h, uint16_t color);

// 5x7 font in a 6x8 cell, scaled by `scale` (1..4). Text that runs off the
// right edge is cut. Background is painted, so redrawing overwrites old text.
void lcd_draw_text(int x, int y, const char *s, int scale, uint16_t fg, uint16_t bg);
