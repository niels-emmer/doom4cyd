#include "ui.h"

#include <string.h>

#include "calib.h"
#include "display.h"
#include "input.h"
#include "touch.h"

#include "d_event.h"
#include "doomdef.h"
#include "global_data.h"

extern void D_PostEvent(event_t *ev);

// ------------------------------------------------------------------ 5x7 font
// Rows top to bottom, 5 bits each (bit 4 = leftmost). Only what a label needs.

typedef struct {
    char c;
    uint8_t rows[7];
} glyph_t;

static const glyph_t FONT[] = {
    {'A', {0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'B', {0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E}},
    {'C', {0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E}},
    {'D', {0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E}},
    {'E', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F}},
    {'F', {0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10}},
    {'G', {0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F}},
    {'H', {0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11}},
    {'I', {0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'J', {0x07, 0x02, 0x02, 0x02, 0x02, 0x12, 0x0C}},
    {'K', {0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11}},
    {'L', {0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F}},
    {'M', {0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11}},
    {'N', {0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11}},
    {'O', {0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'P', {0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10}},
    {'Q', {0x0E, 0x11, 0x11, 0x11, 0x15, 0x12, 0x0D}},
    {'R', {0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11}},
    {'S', {0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E}},
    {'T', {0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04}},
    {'U', {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E}},
    {'V', {0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04}},
    {'W', {0x11, 0x11, 0x11, 0x15, 0x15, 0x15, 0x0A}},
    {'X', {0x11, 0x11, 0x0A, 0x04, 0x0A, 0x11, 0x11}},
    {'Y', {0x11, 0x11, 0x0A, 0x04, 0x04, 0x04, 0x04}},
    {'Z', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x10, 0x1F}},
    {'0', {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E}},
    {'1', {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E}},
    {'2', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F}},
    {'3', {0x1F, 0x02, 0x04, 0x02, 0x01, 0x11, 0x0E}},
    {'4', {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02}},
    {'5', {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E}},
    {'6', {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E}},
    {'7', {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08}},
    {'8', {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E}},
    {'9', {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C}},
    {'-', {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00}},
    {'.', {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C}},
    {':', {0x00, 0x0C, 0x0C, 0x00, 0x0C, 0x0C, 0x00}},
    {'/', {0x01, 0x02, 0x02, 0x04, 0x08, 0x08, 0x10}},
    {'%', {0x19, 0x1A, 0x02, 0x04, 0x08, 0x0B, 0x13}},
    {'!', {0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x04}},
    {'?', {0x0E, 0x11, 0x01, 0x02, 0x04, 0x00, 0x04}},
};

void ui_fill_glass(int x, int y, int w, int h, uint16_t rgb565)
{
    // Glass column g is panel column 319 - g (the display scan is reversed on this panel).
    display_fill_rect(319 - (x + w - 1), y, w, h, rgb565);
}

static const glyph_t *find_glyph(char c)
{
    if (c >= 'a' && c <= 'z') {
        c = (char)(c - 'a' + 'A');
    }
    for (size_t i = 0; i < sizeof(FONT) / sizeof(FONT[0]); i++) {
        if (FONT[i].c == c) {
            return &FONT[i];
        }
    }
    return NULL;
}

int ui_text_width(const char *text, int scale)
{
    const int n = (int)strlen(text);
    return n > 0 ? (n * 6 - 1) * scale : 0;
}

int ui_draw_text(int x, int y, const char *text, int scale, uint16_t rgb565)
{
    int cx = x;
    for (const char *p = text; *p; p++, cx += 6 * scale) {
        const glyph_t *g = find_glyph(*p);
        if (g == NULL) {
            continue;
        }
        for (int r = 0; r < 7; r++) {
            for (int c = 0; c < 5; c++) {
                if (g->rows[r] & (1 << (4 - c))) {
                    ui_fill_glass(cx + c * scale, y + r * scale, scale, scale, rgb565);
                }
            }
        }
    }
    return cx - x;
}

// ------------------------------------------------------------------ overlay colours
// Normal RGB565; the row hook un-swaps the panel's byte order around each blend.

#define C_PANEL 0x18E3 // dark slate fill
#define C_EDGE 0x7BEF  // light grey outline
#define C_LABEL 0xFFFF // white text
#define C_ON 0x26E0    // green fill for an active control

static inline uint16_t bswap16(uint16_t v)
{
    return (uint16_t)((v >> 8) | (v << 8));
}

// Blend src over dst (both normal RGB565), alpha 0..8.
static inline uint16_t blend565(uint16_t dst, uint16_t src, int a)
{
    const uint16_t dr = (dst >> 11) & 0x1F;
    const uint16_t dg = (dst >> 5) & 0x3F;
    const uint16_t db = dst & 0x1F;
    const uint16_t sr = (src >> 11) & 0x1F;
    const uint16_t sg = (src >> 5) & 0x3F;
    const uint16_t sb = src & 0x1F;
    const uint16_t r = (uint16_t)((dr * (8 - a) + sr * a) >> 3);
    const uint16_t g = (uint16_t)((dg * (8 - a) + sg * a) >> 3);
    const uint16_t b = (uint16_t)((db * (8 - a) + sb * a) >> 3);
    return (uint16_t)((r << 11) | (g << 5) | b);
}

// Blend a horizontal span of one output row (row pixels are in panel byte order).
// Blend a horizontal span of one output row, given in GLASS columns. The row array is indexed
// in panel columns (the panel scan is reversed: glass g is panel column 319 - g), so the span
// is mirrored before touching the array.
static void row_span(int gx0, int gx1, uint16_t *row, uint16_t color, int alpha)
{
    if (gx0 > gx1) {
        const int t = gx0;
        gx0 = gx1;
        gx1 = t;
    }
    if (gx0 < 0) {
        gx0 = 0;
    }
    if (gx1 > 319) {
        gx1 = 319;
    }
    for (int gx = gx0; gx <= gx1; gx++) {
        const int px = 319 - gx;
        const uint16_t under = bswap16(row[px]);
        row[px] = bswap16(blend565(under, color, alpha));
    }
}

// ------------------------------------------------------------------ layout

typedef enum {
    ZONE_NONE = 0,
    ZONE_STICK,
    ZONE_USE,
    ZONE_FIRE,
    ZONE_RUN,
    ZONE_STRAFE,
    ZONE_MENU,
    ZONE_MAP,
} zone_t;

typedef struct {
    zone_t zone;
    const char *label;
    int x0, y0, x1, y1;
} ui_button_t;

static const ui_button_t BUTTONS[] = {
    {ZONE_MENU, "MENU", 0, 0, 72, 28},
    {ZONE_MAP, "MAP", 248, 0, 319, 28},
    {ZONE_USE, "USE", 200, 36, 316, 90},
    {ZONE_RUN, "RUN", 200, 96, 316, 124},
    {ZONE_STRAFE, "STRAFE", 200, 130, 316, 158},
    {ZONE_FIRE, "FIRE", 200, 164, 316, 232},
};

#define STICK_CX 92
#define STICK_CY 150
#define STICK_R 52
#define STICK_DEADZONE 16

// Key mask bits for the touch layer.
enum {
    KB_UP = 1 << 0,
    KB_DOWN = 1 << 1,
    KB_LEFT = 1 << 2,
    KB_RIGHT = 1 << 3,
    KB_A = 1 << 4,
    KB_B = 1 << 5,
    KB_L = 1 << 6,
    KB_R = 1 << 7,
};
static const int KEYMAP[8] = {
    KEYD_UP, KEYD_DOWN, KEYD_LEFT, KEYD_RIGHT, KEYD_A, KEYD_B, KEYD_L, KEYD_R,
};

// ------------------------------------------------------------------ state

static touch_cal_t s_cal;
static zone_t s_zone = ZONE_NONE;
static bool s_pressed_prev;
static int s_stick_dx; // clamped knob offset from the base centre, for drawing
static int s_stick_dy;
static int s_sent_mask;
static bool s_run;    // RUN toggle: sets the engine's alwaysRun
static bool s_strafe; // STRAFE toggle: stick left/right strafes instead of turning

static bool s_run_inited;

static void post_key(evtype_t type, int key)
{
    event_t ev;
    ev.type = type;
    ev.data1 = key;
    ev.data2 = 0;
    ev.data3 = 0;
    D_PostEvent(&ev);
}

static void tap_key(int key)
{
    post_key(ev_keydown, key);
    post_key(ev_keyup, key);
}

static zone_t hit_test(int x, int y)
{
    for (size_t i = 0; i < sizeof(BUTTONS) / sizeof(BUTTONS[0]); i++) {
        const ui_button_t *b = &BUTTONS[i];
        if (x >= b->x0 && x <= b->x1 && y >= b->y0 && y <= b->y1) {
            return b->zone;
        }
    }
    // The stick only answers inside its drawn disc (plus a small finger margin); elsewhere on
    // the left side a tap does nothing rather than grabbing the stick invisibly.
    if (x < 196 && y >= 30) {
        const int dx = x - STICK_CX;
        const int dy = y - STICK_CY;
        const int reach = STICK_R + 10;
        if (dx * dx + dy * dy <= reach * reach) {
            return ZONE_STICK;
        }
    }
    return ZONE_NONE;
}

static void apply_mask(int mask)
{
    const int changed = mask ^ s_sent_mask;
    for (int bit = 0; bit < 8; bit++) {
        if (changed & (1 << bit)) {
            post_key((mask & (1 << bit)) ? ev_keydown : ev_keyup, KEYMAP[bit]);
        }
    }
    s_sent_mask = mask;
}

void ui_poll(void)
{
    if (!s_run_inited) {
        // First poll: adopt the engine's own always-run setting (restored from the settings
        // record / changed in Options) instead of overwriting it with our default.
        s_run = _g->alwaysRun != 0;
        s_run_inited = true;
    }

    int rx = 0;
    int ry = 0;
    const bool pressed = touch_read_raw(&rx, &ry);
    int x = 0;
    int y = 0;
    if (pressed) {
        calib_map(&s_cal, rx, ry, &x, &y);
    }

    int mask = 0;

    if (pressed && !s_pressed_prev) {
        s_zone = hit_test(x, y);
        switch (s_zone) {
        case ZONE_MENU:
            tap_key(KEYD_START);
            break;
        case ZONE_MAP:
            tap_key(KEYD_SELECT);
            break;
        case ZONE_RUN:
            s_run = !s_run;
            _g->alwaysRun = s_run ? 1 : 0;
            break;
        case ZONE_STRAFE:
            s_strafe = !s_strafe;
            break;
        default:
            break;
        }
    }

    if (pressed) {
        switch (s_zone) {
        case ZONE_USE:
            mask |= KB_A;
            break;
        case ZONE_FIRE:
            mask |= KB_B;
            break;
        case ZONE_STICK: {
            int dx = x - STICK_CX;
            int dy = y - STICK_CY;
            s_stick_dx = dx > STICK_R ? STICK_R : (dx < -STICK_R ? -STICK_R : dx);
            s_stick_dy = dy > STICK_R ? STICK_R : (dy < -STICK_R ? -STICK_R : dy);
            if (dy < -STICK_DEADZONE) {
                mask |= KB_UP;
            } else if (dy > STICK_DEADZONE) {
                mask |= KB_DOWN;
            }
            if (dx < -STICK_DEADZONE) {
                mask |= s_strafe ? KB_L : KB_LEFT;
            } else if (dx > STICK_DEADZONE) {
                mask |= s_strafe ? KB_R : KB_RIGHT;
            }
            break;
        }
        default:
            break;
        }
    } else {
        s_stick_dx = 0;
        s_stick_dy = 0;
        if (s_pressed_prev) {
            s_zone = ZONE_NONE;
        }
    }
    s_pressed_prev = pressed;

    apply_mask(mask);
}

// ------------------------------------------------------------------ overlay drawing

static void draw_panel_row(int y, uint16_t *row, const ui_button_t *b, bool active)
{
    if (y < b->y0 || y > b->y1) {
        return;
    }
    const bool edge = (y <= b->y0 + 1) || (y >= b->y1 - 1);
    row_span(b->x0, b->x1, row, active ? C_ON : C_PANEL, active ? 5 : 3);
    if (edge) {
        row_span(b->x0, b->x1, row, C_EDGE, active ? 6 : 4);
    }
    // Label: 5x7 font scaled x2, vertically centred.
    const int w = ui_text_width(b->label, 2);
    const int tx = (b->x0 + b->x1 - w) / 2 + 1;
    const int ty = (b->y0 + b->y1 - 14) / 2 + 1;
    if (y >= ty && y < ty + 14) {
        const int gr = (y - ty) / 2;
        int cx = tx;
        for (const char *p = b->label; *p; p++, cx += 12) {
            const glyph_t *g = find_glyph(*p);
            if (g == NULL) {
                continue;
            }
            const uint8_t bits = g->rows[gr];
            for (int c = 0; c < 5; c++) {
                if (bits & (1 << (4 - c))) {
                    row_span(cx + c * 2, cx + c * 2 + 1, row, C_LABEL, active ? 8 : 7);
                }
            }
        }
    }
}

static void ui_overlay_row(int y, uint16_t *row)
{
    for (size_t i = 0; i < sizeof(BUTTONS) / sizeof(BUTTONS[0]); i++) {
        const ui_button_t *b = &BUTTONS[i];
        bool active = false;
        switch (b->zone) {
        case ZONE_RUN:
            active = s_run;
            break;
        case ZONE_STRAFE:
            active = s_strafe;
            break;
        case ZONE_USE:
        case ZONE_FIRE:
            active = s_pressed_prev && s_zone == b->zone;
            break;
        default:
            active = s_pressed_prev && s_zone == b->zone;
            break;
        }
        draw_panel_row(y, row, b, active);
    }

    // Virtual stick: a ring at the base position and a knob where the finger currently is.
    const int dy = y - STICK_CY;
    if (dy >= -STICK_R - 2 && dy <= STICK_R + 2) {
        const int rr = STICK_R * STICK_R - dy * dy;
        if (rr >= 0) {
            int half = 0;
            while ((half + 1) * (half + 1) <= rr) {
                half++;
            }
            // Ring: outer 3 px of the disc.
            const int inner = STICK_R - 3;
            int in_half = -1;
            if (rr > 0) {
                const int irr = inner * inner - dy * dy;
                if (irr >= 0) {
                    in_half = 0;
                    int t = 0;
                    while ((t + 1) * (t + 1) <= irr) {
                        t++;
                    }
                    in_half = t;
                }
            }
            if (in_half < 0) {
                row_span(STICK_CX - half, STICK_CX + half, row, C_EDGE, 3);
            } else {
                row_span(STICK_CX - half, STICK_CX - in_half - 1, row, C_EDGE, 3);
                row_span(STICK_CX + in_half + 1, STICK_CX + half, row, C_EDGE, 3);
            }
        }
        if (s_pressed_prev && s_zone == ZONE_STICK) {
            const int kx = STICK_CX + s_stick_dx;
            const int ky = STICK_CY + s_stick_dy;
            const int kdy = y - ky;
            if (kdy >= -18 && kdy <= 18) {
                const int kr = 18 * 18 - kdy * kdy;
                int kh = 0;
                while ((kh + 1) * (kh + 1) <= kr) {
                    kh++;
                }
                row_span(kx - kh, kx + kh, row, C_LABEL, 4);
            }
        }
    }
}

void ui_init(void)
{
    if (!calib_load(&s_cal)) {
        memset(&s_cal, 0, sizeof(s_cal));
    }
    s_zone = ZONE_NONE;
    s_pressed_prev = false;
    s_sent_mask = 0;
    display_set_row_hook(ui_overlay_row);
}
