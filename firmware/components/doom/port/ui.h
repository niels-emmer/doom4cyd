#pragma once

#include <stdbool.h>
#include <stdint.h>

// Touch controls + on-screen overlay.
//
// Layout (320x240 screen, the game window is 320x213 at y=13):
//
//   +------------------------------+------+
//   | MENU                         |  MAP |
//   +------------------------+-----+------+
//   |                        |    USE    |
//   |   virtual stick        +-----------+
//   |   (drag: up/down =     |    RUN    |  toggle: run on/off
//   |    fwd/back,           +-----------+
//   |    left/right = turn   |   STRAFE  |  toggle: stick X strafes
//   |    or strafe)          +-----------+
//   |                        |           |
//   |                        |   FIRE    |
//   +------------------------+-----------+
//
// The overlay is drawn by display.c's per-row hook after palette conversion, so it costs
// nothing when the overlay is off and does not touch the engine's frame buffer.

void ui_init(void); // installs the overlay row hook
void ui_poll(void); // read the touch panel, drive the key layer (called once per tic)

// All UI coordinates are GLASS coordinates: x=0 is what the user sees on the left. The panel
// scan is horizontally reversed (the engine's frames are flipped in display.c's scaler), so
// these helpers mirror direct draws into panel columns.
void ui_fill_glass(int x, int y, int w, int h, uint16_t rgb565);

// Opaque 5x7 font text (used by the calibration wizard; the overlay has its own blending
// row path). Scale 1 = 5x7 px glyphs, 2 = 10x14. Returns the pixel width.
int ui_draw_text(int x, int y, const char *text, int scale, uint16_t rgb565);
int ui_text_width(const char *text, int scale);
