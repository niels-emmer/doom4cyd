#pragma once

#include "esp_err.h"

// Maps the "wad" flash partition and exposes it to the engine as doom_iwad (the engine reads
// lumps by pointer straight out of the memory-mapped flash; nothing is copied to RAM).
esp_err_t wad_init(void);
