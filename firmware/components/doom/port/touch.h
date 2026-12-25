#pragma once

#include <stdbool.h>
#include "esp_err.h"

// XPT2046 resistive touch on SPI3 (its own bus, separate from the display's SPI2), 2 MHz.
esp_err_t touch_init(void);

// Read one raw 12-bit sample. Returns false when the panel is not touched (PENIRQ high) or the
// sample is out of range.
bool touch_read_raw(int *raw_x, int *raw_y);
