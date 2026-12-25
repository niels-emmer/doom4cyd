#pragma once

#include "esp_err.h"

// Save games and the engine's settings record, backed by the "saves" flash partition
// (32 KB). GBADoom keeps 8 save slots plus a settings record; the engine talks to a
// 4 KB RAM shadow, flushed to flash on every SramWrite.
esp_err_t sram_init(void);
