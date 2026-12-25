#pragma once

#include <stdbool.h>
#include <stdint.h>

// Touch calibration: resistive ranges are per-board, so nothing is hard-coded. The first-boot
// wizard records the raw reading at four known screen corners and the linear mapping is
// derived from them (including a swapped-axis check and a sign check, so a reversed film needs
// no special case).

typedef struct {
    uint32_t magic;
    int16_t x_a;    // raw reading of the screen-x axis at screen x = CAL_X_A (20)
    int16_t x_b;    // raw reading of the screen-x axis at screen x = CAL_X_B (300)
    int16_t y_a;    // raw reading of the screen-y axis at screen y = CAL_Y_A (20)
    int16_t y_b;    // raw reading of the screen-y axis at screen y = CAL_Y_B (220)
    uint8_t swap_xy;
    uint8_t reserved;
} touch_cal_t;

#define TOUCH_CAL_MAGIC 0x43414C32u /* "CAL2": glass coordinates (CAL1 was panel-mirrored) */
#define CAL_X_A 20
#define CAL_X_B 300
#define CAL_Y_A 20
#define CAL_Y_B 220

// Load / store from NVS (namespace "doom4cyd", key "tcal").
bool calib_load(touch_cal_t *out);
bool calib_save(const touch_cal_t *cal);

// Raw 12-bit reading -> screen pixel (0..319, 0..239), clamped.
void calib_map(const touch_cal_t *cal, int raw_x, int raw_y, int *screen_x, int *screen_y);

// The first-boot wizard: draws four targets, waits for a tap on each, validates and stores
// the result. Blocks until a valid calibration was saved (loops on a failed try).
void calib_run_wizard(void);
