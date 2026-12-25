#include "calib.h"

#include <stdlib.h>
#include <string.h>

#include "display.h"
#include "touch.h"
#include "ui.h"

#include "esp_log.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "calib";

#define NVS_NS "doom4cyd"
#define NVS_KEY "tcal"

static const int TARGETS[4][2] = {
    {CAL_X_A, CAL_Y_A}, // top-left
    {CAL_X_B, CAL_Y_A}, // top-right
    {CAL_X_B, CAL_Y_B}, // bottom-right
    {CAL_X_A, CAL_Y_B}, // bottom-left
};

bool calib_load(touch_cal_t *out)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t len = sizeof(*out);
    const esp_err_t err = nvs_get_blob(h, NVS_KEY, out, &len);
    nvs_close(h);
    if (err != ESP_OK || len != sizeof(*out) || out->magic != TOUCH_CAL_MAGIC) {
        return false;
    }
    // Plausibility: a real panel spans hundreds of raw counts (0..4095) per axis. A corrupt
    // blob with a tiny span would map every tap to a rail.
    const int span_x = abs((int)out->x_b - (int)out->x_a);
    const int span_y = abs((int)out->y_b - (int)out->y_a);
    const int16_t raws[4] = {out->x_a, out->x_b, out->y_a, out->y_b};
    for (int i = 0; i < 4; i++) {
        if (raws[i] < 0 || raws[i] > 4095) {
            return false;
        }
    }
    if (span_x < 200 || span_y < 200 || out->swap_xy > 1) {
        return false;
    }
    ESP_LOGI(TAG, "loaded calibration: x[%d,%d] y[%d,%d] swap=%u", out->x_a, out->x_b, out->y_a,
             out->y_b, out->swap_xy);
    return true;
}

bool calib_save(const touch_cal_t *cal)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "nvs open failed");
        return false;
    }
    const esp_err_t err = nvs_set_blob(h, NVS_KEY, cal, sizeof(*cal));
    if (err == ESP_OK) {
        nvs_commit(h);
    }
    nvs_close(h);
    ESP_LOGI(TAG, "saved calibration (%s)", err == ESP_OK ? "ok" : esp_err_to_name(err));
    return err == ESP_OK;
}

// Round a/b for possibly negative a.
static int div_round(int a, int b)
{
    return (a >= 0) ? (a + b / 2) / b : -((-a + b / 2) / b);
}

static int clamp_int(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

void calib_map(const touch_cal_t *cal, int raw_x, int raw_y, int *screen_x, int *screen_y)
{
    const int ax = cal->swap_xy ? raw_y : raw_x;
    const int ay = cal->swap_xy ? raw_x : raw_y;
    const int span_x = cal->x_b - cal->x_a;
    const int span_y = cal->y_b - cal->y_a;
    int x = CAL_X_A;
    int y = CAL_Y_A;
    if (span_x != 0) {
        x = CAL_X_A + div_round((ax - cal->x_a) * (CAL_X_B - CAL_X_A), span_x);
    }
    if (span_y != 0) {
        y = CAL_Y_A + div_round((ay - cal->y_a) * (CAL_Y_B - CAL_Y_A), span_y);
    }
    *screen_x = clamp_int(x, 0, 319);
    *screen_y = clamp_int(y, 0, 239);
}

// Median of 5 raw samples of one axis: rejects the single-sample glitches a resistive film
// produces on press.
static bool sample_axis_stable(int *rx, int *ry)
{
    int xs[5];
    int ys[5];
    for (int i = 0; i < 5; i++) {
        if (!touch_read_raw(&xs[i], &ys[i])) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(4));
    }
    for (int i = 0; i < 5; i++) {
        for (int j = i + 1; j < 5; j++) {
            if (xs[j] < xs[i]) {
                int t = xs[i]; xs[i] = xs[j]; xs[j] = t;
            }
            if (ys[j] < ys[i]) {
                int t = ys[i]; ys[i] = ys[j]; ys[j] = t;
            }
        }
    }
    *rx = xs[2];
    *ry = ys[2];
    return true;
}

static void draw_target(int x, int y, bool done)
{
    const uint16_t col = done ? 0x07E0 : 0xFFFF;
    ui_fill_glass(x - 14, y - 2, 29, 5, col);
    ui_fill_glass(x - 2, y - 14, 5, 29, col);
    ui_fill_glass(x - 4, y - 4, 9, 9, col);
}

static void wizard_screen(const char *title, int step)
{
    display_clear(0x0000);
    ui_draw_text(8, 8, title, 2, 0xFFFF);
    for (int i = 0; i < step && i < 4; i++) {
        draw_target(TARGETS[i][0], TARGETS[i][1], true);
    }
}

void calib_run_wizard(void)
{
    for (;;) {
        wizard_screen("TOUCH CALIBRATION", 0);
        // Let go of anything held from before the wizard started.
        while (touch_read_raw(&(int){0}, &(int){0})) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }

        int raw[4][2];
        bool ok = true;
        for (int i = 0; i < 4 && ok; i++) {
            wizard_screen("TOUCH CALIBRATION", i);
            draw_target(TARGETS[i][0], TARGETS[i][1], false);

            // Wait for a press.
            int rx = 0;
            int ry = 0;
            while (!touch_read_raw(&rx, &ry)) {
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            bool stable = sample_axis_stable(&rx, &ry);
            // Wait for release before showing the next target.
            while (touch_read_raw(&(int){0}, &(int){0})) {
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            if (!stable) {
                ok = false;
                break;
            }
            raw[i][0] = rx;
            raw[i][1] = ry;
            ESP_LOGI(TAG, "target %d at (%d,%d): raw=(%d,%d)", i, TARGETS[i][0], TARGETS[i][1], rx, ry);
        }
        if (!ok) {
            ui_draw_text(8, 60, "TOUCH NOT STABLE", 2, 0xF800);
            ui_draw_text(8, 80, "TRY AGAIN", 2, 0xFFFF);
            vTaskDelay(pdMS_TO_TICKS(1200));
            continue;
        }

        touch_cal_t cal;
        memset(&cal, 0, sizeof(cal));
        cal.magic = TOUCH_CAL_MAGIC;
        // Which raw axis follows the screen x? Compare the raw delta from the top-left to the
        // top-right target.
        const int dx_raw = raw[1][0] - raw[0][0];
        const int dx_raw_y = raw[1][1] - raw[0][1];
        cal.swap_xy = (dx_raw_y < 0 ? -dx_raw_y : dx_raw_y) > (dx_raw < 0 ? -dx_raw : dx_raw) ? 1 : 0;
        if (!cal.swap_xy) {
            cal.x_a = raw[0][0]; // top-left
            cal.x_b = raw[1][0]; // top-right
            cal.y_a = raw[0][1]; // top-left
            cal.y_b = raw[3][1]; // bottom-left
        } else {
            cal.x_a = raw[0][1];
            cal.x_b = raw[1][1];
            cal.y_a = raw[0][0];
            cal.y_b = raw[3][0];
        }

        // Validate: a sane span, and every one of the four taps must map back near its target.
        int sx, sy;
        bool good = (cal.x_b != cal.x_a) && (cal.y_b != cal.y_a);
        if (good) {
            for (int i = 0; i < 4 && good; i++) {
                const int ax = cal.swap_xy ? raw[i][1] : raw[i][0];
                const int ay = cal.swap_xy ? raw[i][0] : raw[i][1];
                calib_map(&cal, ax, ay, &sx, &sy);
                const int ex = sx - TARGETS[i][0];
                const int ey = sy - TARGETS[i][1];
                if (ex < -40 || ex > 40 || ey < -40 || ey > 40) {
                    good = false;
                }
            }
        }
        if (!good) {
            wizard_screen("CALIBRATION FAILED", 0);
            ui_draw_text(8, 60, "TAP THE 4 TARGETS", 2, 0xFFFF);
            ui_draw_text(8, 80, "MORE FIRMLY", 2, 0xFFFF);
            vTaskDelay(pdMS_TO_TICKS(1600));
            continue;
        }

        if (calib_save(&cal)) {
            wizard_screen("CALIBRATION SAVED", 4);
            vTaskDelay(pdMS_TO_TICKS(900));
            return;
        }
        wizard_screen("CALIBRATION ERROR", 0);
        ui_draw_text(8, 60, "NVS WRITE FAILED", 2, 0xF800);
        vTaskDelay(pdMS_TO_TICKS(1600));
    }
}
