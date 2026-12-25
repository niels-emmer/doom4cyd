#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

// CYD display: ILI9341 320x240 on SPI2, 40 MHz.
// The field guide's proven init (vendor VCOM/gamma table, RGB order, inversion off, software
// horizontal mirror because MADCTL is inert on this unit) lives in display.c.

typedef void (*display_row_hook_t)(int y, uint16_t *row);

esp_err_t display_init(void);
void display_backlight(uint8_t percent);

// 256-entry GBA RGB15 palette (GBAPAL: 5 bits per channel, red in the low bits, as the engine
// gets it from the WAD). Builds the RGB565 lookup table.
void display_set_palette(const uint16_t *rgb15);

// Present one 240x160 8bpp game frame: nearest-neighbour 4/3 scale to 320x213, centred
// vertically, horizontally mirrored, palette-mapped, DMA pushed in bands.
void display_present(const uint8_t *frame);

// Solid fill / rectangles in physical screen coordinates (RGB565). Synchronous.
void display_clear(uint16_t rgb565);
void display_fill_rect(int x, int y, int w, int h, uint16_t rgb565);

// Optional per-output-row hook, called during display_present() for each of the 213 output rows
// after palette conversion. The touch-control overlay draws itself through this.
void display_set_row_hook(display_row_hook_t hook);

// Current 256-entry RGB565 lookup table (byte-swapped for the panel) - debug/screenshot dumps.
const uint16_t *display_palette_lut(void);
