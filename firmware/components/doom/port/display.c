#include "display.h"

#include <string.h>

#include "board.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_lcd_ili9341.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

static const char *TAG = "display";

// The engine renders 240x160 in 8bpp (as 120x160 uint16, two pixels per word). Output is a
// 4/3 nearest-neighbour upscale to 320x213, centred: 13 px black band above and below.
#define SRC_W 240
#define SRC_H 160
#define OUT_W BOARD_LCD_H_RES
#define OUT_H 213
#define OUT_Y0 ((BOARD_LCD_V_RES - OUT_H) / 2)
#define BAND_ROWS 16
#define BAND_BYTES (OUT_W * BAND_ROWS * 2)

static esp_lcd_panel_handle_t s_panel;
static esp_lcd_panel_io_handle_t s_io;
static SemaphoreHandle_t s_done; // one token per completed DMA band
static volatile int s_inflight;

static uint16_t s_lut[256]; // palette index -> RGB565, byte order as the SPI panel wants it
static uint16_t s_band[2][OUT_W * BAND_ROWS] __attribute__((aligned(4)));
static uint8_t s_xmap[OUT_W]; // output x -> source x (mirrored + 4/3 scaled)
static uint8_t s_ymap[OUT_H]; // output y -> source y (4/3 scaled)
static display_row_hook_t s_row_hook;

static bool IRAM_ATTR on_color_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata,
                                    void *user_ctx)
{
    (void)io;
    (void)edata;
    (void)user_ctx;
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_done, &woken);
    return woken == pdTRUE;
}

static inline void wait_one(void)
{
    xSemaphoreTake(s_done, portMAX_DELAY);
    s_inflight--;
}

static void backlight_init(void)
{
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_8_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));

    const ledc_channel_config_t channel = {
        .gpio_num = BOARD_LCD_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&channel));
}

void display_backlight(uint8_t percent)
{
    const int duty = (255 * (percent > 100 ? 100 : percent)) / 100;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

esp_err_t display_init(void)
{
    for (int x = 0; x < OUT_W; x++) {
        // Mirror horizontally: display column x shows unscaled column (319 - x).
        // MADCTL is inert on this panel (field guide), so the flip is done here at pixel level.
        const int mx = OUT_W - 1 - x;
        s_xmap[x] = (uint8_t)((mx * SRC_W) / OUT_W);
    }
    for (int y = 0; y < OUT_H; y++) {
        s_ymap[y] = (uint8_t)((y * SRC_H) / OUT_H);
    }

    // Identity grayscale palette (RGB15) until the engine uploads GBAPAL.
    uint16_t gray[256];
    for (int i = 0; i < 256; i++) {
        const uint16_t g = (uint16_t)(i >> 3);
        gray[i] = (uint16_t)(g | (g << 5) | (g << 10));
    }
    display_set_palette(gray);

    s_done = xSemaphoreCreateCounting(2, 0);
    if (s_done == NULL) {
        return ESP_ERR_NO_MEM;
    }

    const spi_bus_config_t bus = {
        .sclk_io_num = BOARD_LCD_SCLK,
        .mosi_io_num = BOARD_LCD_MOSI,
        .miso_io_num = BOARD_LCD_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = BAND_BYTES,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO), TAG,
                        "display SPI bus init failed");

    const esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = BOARD_LCD_DC,
        .cs_gpio_num = BOARD_LCD_CS,
        .pclk_hz = BOARD_LCD_PCLK_HZ,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 10,
        .on_color_trans_done = on_color_done,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_config, &s_io),
                        TAG, "panel io init failed");

    // Classic CYD / Adafruit ILI9341 power, VCOM and gamma values - without them this panel's
    // blacks render mid-grey. Exact table from the field guide (docs/ARCHITECTURE.md).
    const ili9341_lcd_init_cmd_t cyd_init_cmds[] = {
        {0xCF, (uint8_t[]){0x00, 0xC1, 0x30}, 3, 0},
        {0xED, (uint8_t[]){0x64, 0x03, 0x12, 0x81}, 4, 0},
        {0xE8, (uint8_t[]){0x85, 0x00, 0x78}, 3, 0},
        {0xCB, (uint8_t[]){0x39, 0x2C, 0x00, 0x34, 0x02}, 5, 0},
        {0xF7, (uint8_t[]){0x20}, 1, 0},
        {0xEA, (uint8_t[]){0x00, 0x00}, 2, 0},
        {0xC0, (uint8_t[]){0x23}, 1, 0},
        {0xC1, (uint8_t[]){0x10}, 1, 0},
        {0xC5, (uint8_t[]){0x3E, 0x28}, 2, 0},
        {0xC7, (uint8_t[]){0x86}, 1, 0},
        {0xB1, (uint8_t[]){0x00, 0x18}, 2, 0},
        {0xB6, (uint8_t[]){0x08, 0x82, 0x27}, 3, 0},
        {0xF2, (uint8_t[]){0x00}, 1, 0},
        {0x26, (uint8_t[]){0x01}, 1, 0},
        {0xE0,
         (uint8_t[]){0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1, 0x37, 0x07, 0x10, 0x03, 0x0E,
                     0x09, 0x00},
         15, 0},
        {0xE1,
         (uint8_t[]){0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1, 0x48, 0x08, 0x0F, 0x0C, 0x31,
                     0x36, 0x0F},
         15, 0},
    };
    const ili9341_vendor_config_t vendor_config = {
        .init_cmds = cyd_init_cmds,
        .init_cmds_size = sizeof(cyd_init_cmds) / sizeof(cyd_init_cmds[0]),
    };
    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = -1, // the CYD wires no LCD reset pin; the component soft-resets
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config = (void *)&vendor_config,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ili9341(s_io, &panel_config, &s_panel), TAG,
                        "ili9341 init failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "panel reset failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "panel init failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(s_panel, false), TAG, "invert failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_swap_xy(s_panel, false), TAG, "swap_xy failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(s_panel, false, false), TAG, "mirror failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_set_gap(s_panel, 0, 0), TAG, "gap failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(s_panel, true), TAG, "display on failed");

    backlight_init();
    display_backlight(100);

    ESP_LOGI(TAG, "ili9341 %dx%d, game window %dx%d at y=%d", BOARD_LCD_H_RES, BOARD_LCD_V_RES, OUT_W,
             OUT_H, OUT_Y0);
    return ESP_OK;
}

void display_set_palette(const uint16_t *rgb15)
{
    // GBAPAL words are GBA RGB15: 0bbbbbgggggrrrrr. Expand to RGB565, then byte-swap because
    // the SPI link is big-endian (MSB first) while the panel's pixel word is little-endian.
    for (int i = 0; i < 256; i++) {
        const uint16_t v = rgb15[i];
        const uint16_t r5 = v & 0x1F;
        const uint16_t g5 = (v >> 5) & 0x1F;
        const uint16_t b5 = (v >> 10) & 0x1F;
        const uint16_t c = (uint16_t)((r5 << 11) | (g5 << 6) | b5);
        s_lut[i] = (uint16_t)((c >> 8) | (c << 8));
    }
}

void display_set_row_hook(display_row_hook_t hook)
{
    s_row_hook = hook;
}

const uint16_t *display_palette_lut(void)
{
    return s_lut;
}

void display_present(const uint8_t *frame)
{
    int buf = 0;
    for (int y0 = 0; y0 < OUT_H; y0 += BAND_ROWS) {
        const int rows = (OUT_H - y0) > BAND_ROWS ? BAND_ROWS : (OUT_H - y0);
        if (s_inflight >= 2) {
            wait_one();
        }
        uint16_t *out = s_band[buf];
        for (int r = 0; r < rows; r++) {
            const int oy = y0 + r;
            const uint8_t *src = frame + (size_t)s_ymap[oy] * SRC_W;
            uint16_t *row = out + (size_t)r * OUT_W;
            for (int x = 0; x < OUT_W; x++) {
                row[x] = s_lut[src[s_xmap[x]]];
            }
            if (s_row_hook != NULL) {
                s_row_hook(oy, row);
            }
        }
        esp_lcd_panel_draw_bitmap(s_panel, 0, OUT_Y0 + y0, OUT_W, OUT_Y0 + y0 + rows, out);
        s_inflight++;
        buf ^= 1;
    }
    while (s_inflight > 0) {
        wait_one();
    }
}

void display_fill_rect(int x, int y, int w, int h, uint16_t rgb565)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    if (x < 0) {
        w += x;
        x = 0;
    }
    if (y < 0) {
        h += y;
        y = 0;
    }
    if (x + w > OUT_W) {
        w = OUT_W - x;
    }
    if (y + h > BOARD_LCD_V_RES) {
        h = BOARD_LCD_V_RES - y;
    }
    if (w <= 0 || h <= 0) {
        return;
    }

    // s_band[0] may still be the source of a DMA band left in flight by display_present();
    // let the bus drain before overwriting it.
    while (s_inflight > 0) {
        wait_one();
    }

    const uint16_t pixel = (uint16_t)((rgb565 >> 8) | (rgb565 << 8));
    const int cols = w > OUT_W ? OUT_W : w;
    const int rows = h > BAND_ROWS ? BAND_ROWS : h;
    uint16_t *band = s_band[0];
    for (int i = 0; i < cols * rows; i++) {
        band[i] = pixel;
    }

    int row = 0;
    while (row < h) {
        const int n = (h - row) > BAND_ROWS ? BAND_ROWS : (h - row);
        if (s_inflight >= 2) {
            wait_one();
        }
        esp_lcd_panel_draw_bitmap(s_panel, x, y + row, x + w, y + row + n, band);
        s_inflight++;
        wait_one();
        row += n;
    }
}

void display_clear(uint16_t rgb565)
{
    display_fill_rect(0, 0, OUT_W, BOARD_LCD_V_RES, rgb565);
}
