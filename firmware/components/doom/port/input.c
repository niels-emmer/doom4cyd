#include "input.h"

#include <string.h>

#include "board.h"
#include "ui.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "d_event.h"
#include "doomdef.h"

#define TAG "input"

extern void D_PostEvent(event_t *ev);

// Debug hooks served from doom_platform.c (serial keyboard only).
void screenshot_request(void);
void status_request(void);

static void post_key(evtype_t type, int key)
{
    event_t ev;
    ev.type = type;
    ev.data1 = key;
    ev.data2 = 0;
    ev.data3 = 0;
    D_PostEvent(&ev);
}

// ------------------------------------------------------------------ serial keys
// A tiny keyboard over the CH340 console: w/a/s/d move+turn, q/e strafe, f fire, space use,
// m menu, t automap. Each key is held for SERIAL_KEY_HOLD_MS after the last byte so a held
// key repeats. Handy on the bench and testable without a finger on the glass.

#define SERIAL_KEY_HOLD_US (180 * 1000)
#define MAX_SERIAL_KEYS 8

static struct {
    int key;
    int64_t expiry;
} s_serial_keys[MAX_SERIAL_KEYS];

static int serial_char_to_key(int c)
{
    switch (c) {
    case 'w':
    case 'W':
        return KEYD_UP;
    case 's':
    case 'S':
        return KEYD_DOWN;
    case 'a':
    case 'A':
        return KEYD_LEFT;
    case 'd':
    case 'D':
        return KEYD_RIGHT;
    case 'q':
    case 'Q':
        return KEYD_L;
    case 'e':
    case 'E':
        return KEYD_R;
    case 'f':
    case 'F':
        return KEYD_B; // fire
    case ' ':
        return KEYD_A; // use / confirm
    case 'm':
    case 'M':
    case '\r':
    case '\n':
        return KEYD_START;
    case 't':
    case 'T':
    case '\t':
        return KEYD_SELECT;
    case 'p':
    case 'P':
        return -2; // screenshot dump request (handled in serial_poll)
    case '?':
        return -3; // status line request
    default:
        return -1;
    }
}

static void serial_poll(void)
{
    const int64_t now = esp_timer_get_time();
    uint8_t buf[32];
    int n;
    while ((n = uart_read_bytes(UART_NUM_0, buf, sizeof(buf), 0)) > 0) {
        for (int i = 0; i < n; i++) {
            const int key = serial_char_to_key(buf[i]);
            if (key == -2) {
                screenshot_request();
                continue;
            }
            if (key == -3) {
                status_request();
                continue;
            }
            if (key < 0) {
                continue;
            }
            int slot = -1;
            for (int s = 0; s < MAX_SERIAL_KEYS; s++) {
                if (s_serial_keys[s].key == key) {
                    slot = s;
                    break;
                }
                if (slot < 0 && s_serial_keys[s].key == -1) {
                    slot = s;
                }
            }
            if (slot < 0) {
                continue;
            }
            if (s_serial_keys[slot].key == -1) {
                s_serial_keys[slot].key = key;
                post_key(ev_keydown, key);
            }
            s_serial_keys[slot].expiry = now + SERIAL_KEY_HOLD_US;
        }
    }
    for (int s = 0; s < MAX_SERIAL_KEYS; s++) {
        if (s_serial_keys[s].key != -1 && now >= s_serial_keys[s].expiry) {
            post_key(ev_keyup, s_serial_keys[s].key);
            s_serial_keys[s].key = -1;
        }
    }
}

// ------------------------------------------------------------------ BOOT button

static bool s_boot_held;

static void boot_poll(void)
{
    const bool down = gpio_get_level(BOARD_BOOT_GPIO) == 0;
    if (down != s_boot_held) {
        post_key(down ? ev_keydown : ev_keyup, KEYD_START);
        s_boot_held = down;
    }
}

// ------------------------------------------------------------------ api

void input_init(void)
{
    const gpio_config_t boot = {
        .pin_bit_mask = 1ULL << BOARD_BOOT_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&boot));

    for (int s = 0; s < MAX_SERIAL_KEYS; s++) {
        s_serial_keys[s].key = -1;
    }

    // RX ring for the serial keyboard, 256 bytes, no TX buffer, no event queue.
    const esp_err_t err = uart_driver_install(UART_NUM_0, 256, 0, 0, NULL, 0);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "uart driver not installed (%s); serial keys disabled", esp_err_to_name(err));
    }
}

void input_poll(void)
{
    boot_poll();
    serial_poll();
    ui_poll();
}
