// ST7789 240x240 over SPI using ESP-IDF's esp_lcd driver, plus a tiny text renderer.
//
// Drawing goes through one DMA strip buffer (240 x 32 px). Each draw waits for
// its DMA transfer to finish before the buffer is reused.
//
// Troubleshooting (from the plan):
//   - Screen stays black/garbled -> try LCD_SPI_MODE 3, or lower LCD_PCLK_HZ.
//   - Colours inverted (white looks black) -> flip LCD_INVERT.
//   - Red and blue swapped -> use LCD_RGB_ELEMENT_ORDER_BGR.

#include "lcd.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "pins.h"
#include "font5x7.h"

#define LCD_HOST      SPI2_HOST
#define LCD_PCLK_HZ   (40 * 1000 * 1000)   // drop to 20 MHz if long jumper wires glitch
#define LCD_SPI_MODE  0
#define LCD_INVERT    true                 // IPS ST7789 panels usually need inversion on
#define STRIP_ROWS    32

static const char *TAG = "lcd";

static esp_lcd_panel_handle_t s_panel;
static uint16_t *s_buf;                    // DMA-capable, LCD_W * STRIP_ROWS pixels
static SemaphoreHandle_t s_done;

static bool on_color_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *e,
                          void *ctx)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_done, &woken);
    return woken == pdTRUE;
}

// SPI sends bytes in memory order, but the ST7789 wants RGB565 high byte first.
static inline uint16_t swap16(uint16_t c) { return (uint16_t)((c >> 8) | (c << 8)); }

static void blit(int x, int y, int w, int h)
{
    ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(s_panel, x, y, x + w, y + h, s_buf));
    xSemaphoreTake(s_done, portMAX_DELAY);
}

void lcd_init(void)
{
    s_done = xSemaphoreCreateBinary();

    spi_bus_config_t bus = {
        .sclk_io_num = PIN_LCD_SCK,
        .mosi_io_num = PIN_LCD_MOSI,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_W * STRIP_ROWS * sizeof(uint16_t),
    };
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_handle_t io;
    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = PIN_LCD_CS,
        .dc_gpio_num = PIN_LCD_DC,
        .spi_mode = LCD_SPI_MODE,
        .pclk_hz = LCD_PCLK_HZ,
        .trans_queue_depth = 10,
        .on_color_trans_done = on_color_done,
        .user_ctx = NULL,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_HOST, &io_cfg, &io));

    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = PIN_LCD_RST,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io, &panel_cfg, &s_panel));

    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(s_panel, LCD_INVERT));
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(s_panel, true));

    s_buf = heap_caps_malloc(LCD_W * STRIP_ROWS * sizeof(uint16_t), MALLOC_CAP_DMA);
    assert(s_buf);

    ESP_LOGI(TAG, "ST7789 up: %dx%d, SPI mode %d @ %d MHz", LCD_W, LCD_H, LCD_SPI_MODE,
             LCD_PCLK_HZ / 1000000);
}

void lcd_fill_rect(int x, int y, int w, int h, uint16_t color)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > LCD_W) w = LCD_W - x;
    if (y + h > LCD_H) h = LCD_H - y;
    if (w <= 0 || h <= 0) return;

    const uint16_t c = swap16(color);
    const int rows_per_strip = (LCD_W * STRIP_ROWS) / w;
    for (int i = 0; i < w * (h < rows_per_strip ? h : rows_per_strip); i++) s_buf[i] = c;

    for (int row = 0; row < h; row += rows_per_strip) {
        int n = h - row < rows_per_strip ? h - row : rows_per_strip;
        blit(x, y + row, w, n);
    }
}

void lcd_draw_text(int x, int y, const char *s, int scale, uint16_t fg, uint16_t bg)
{
    if (scale < 1) scale = 1;
    if (scale > STRIP_ROWS / FONT5X7_H) scale = STRIP_ROWS / FONT5X7_H;
    if (x < 0 || y < 0 || x >= LCD_W || y >= LCD_H) return;

    const int cell_w = 6 * scale;
    int n = (int)strlen(s);
    if (n > (LCD_W - x) / cell_w) n = (LCD_W - x) / cell_w;
    if (n <= 0) return;

    int w = n * cell_w;
    int h = FONT5X7_H * scale;
    if (y + h > LCD_H) h = LCD_H - y;

    const uint16_t f = swap16(fg), b = swap16(bg);
    for (int row = 0; row < h; row++) {
        const int fy = row / scale;              // font row 0..7
        uint16_t *line = s_buf + row * w;
        for (int ci = 0; ci < n; ci++) {
            const uint8_t *glyph = &font5x7[(uint8_t)s[ci] * 5];
            for (int col = 0; col < 6; col++) {  // column 5 = 1 px gap
                bool on = col < 5 && ((glyph[col] >> fy) & 1);
                uint16_t px = on ? f : b;
                uint16_t *dst = line + (ci * 6 + col) * scale;
                for (int k = 0; k < scale; k++) dst[k] = px;
            }
        }
    }
    blit(x, y, w, h);
}
