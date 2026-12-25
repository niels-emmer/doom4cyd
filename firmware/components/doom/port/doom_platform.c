// ESP-IDF implementation of GBADoom's platform API (include/i_system_e32.h).
//
// The engine's only ties to the platform are these functions: the screen buffer, the palette
// upload, the frame present, the 35 Hz clock, key polling and the error/exit hooks.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "display.h"
#include "input.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "mbedtls/base64.h"

#include "doomdef.h"
#include "doomtype.h"
#include "global_data.h"
#include "i_system_e32.h"
#include "w_wad.h"

static const char *TAG = "doom";

// The engine's 8bpp screen: 120x160 uint16 words = 240x160 bytes (two pixels per word, the GBA
// layout GBADoom's renderer writes). Static so Z_Init's zone gets the largest heap block.
static unsigned char s_screen[120 * 160 * 2] __attribute__((aligned(4)));

// Serial debug hooks (see input.c: 'p' screenshot, '?' status).
static volatile bool s_shot_requested;

void screenshot_request(void)
{
    s_shot_requested = true;
}

void status_request(void)
{
    unsigned nonzero = 0;
    for (int i = 0; i < 120 * 160 * 2; i++) {
        if (s_screen[i] != 0) {
            nonzero++;
        }
    }
    ESP_LOGI(TAG,
             "status: gamestate=%d gamemode=%d skill=%d map=E%dM%d pagelump=%d pagetic=%d "
             "gametic=%d screen_nonzero=%u heap_free=%u largest=%u",
             (int)_g->gamestate, (int)_g->gamemode, (int)_g->gameskill, (int)_g->gameepisode,
             (int)_g->gamemap, (int)_g->pagelump, (int)_g->pagetic, (int)_g->gametic, nonzero,
             (unsigned)esp_get_free_heap_size(),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    uint32_t aw = 0, as = 0;
    int aa = 0, ap = 0;
    audio_get_stats(&aw, &as, &aa, &ap);
    ESP_LOGI(TAG, "audio: dac_writes=%u sfx_started=%u voices_active=%d peak=%d", (unsigned)aw,
             (unsigned)as, aa, ap);
}

// Dump the current 240x160 8bpp frame + the palette LUT as base64 lines over the console.
// Host side: scripts/screenshot.py.
static void dump_screenshot(const unsigned char *frame)
{
    const uint16_t *lut = display_palette_lut();
    printf("SHOT 240 160\nLUT ");
    for (int i = 0; i < 256; i++) {
        printf("%04x", lut[i]);
    }
    printf("\n");
    for (int off = 0; off < 240 * 160; off += 48) {
        unsigned char b64[80];
        size_t olen = 0;
        mbedtls_base64_encode(b64, sizeof(b64), &olen, frame + off, 48);
        printf("B64 %.*s\n", (int)olen, (char *)b64);
    }
    printf("SHOTEND\n");
    fflush(stdout);
}

void I_InitScreen_e32(void)
{
    memset(s_screen, 0, sizeof(s_screen));
}

unsigned short *I_GetBackBuffer(void)
{
    return (unsigned short *)s_screen;
}

unsigned short *I_GetFrontBuffer(void)
{
    return (unsigned short *)s_screen;
}

void I_CreateWindow_e32(void)
{
}

void I_CreateBackBuffer_e32(void)
{
}

int I_GetVideoWidth_e32(void)
{
    return 240; // bytes per row of the 8bpp screen
}

int I_GetVideoHeight_e32(void)
{
    return 160;
}

void I_FinishUpdate_e32(const byte *srcBuffer, const unsigned short *pallete,
                        const unsigned int width, const unsigned int height)
{
    (void)pallete;
    (void)width;
    (void)height;

    if (srcBuffer != NULL) {
        display_present(srcBuffer);
        if (s_shot_requested) {
            s_shot_requested = false;
            dump_screenshot(srcBuffer);
        }
    }

    // Frame rate + memory health on the console every 5 seconds.
    static uint32_t frames;
    static int64_t last_report;
    frames++;
    const int64_t now = esp_timer_get_time();
    if (last_report == 0) {
        last_report = now;
    } else if (now - last_report >= 5000000) {
        ESP_LOGI(TAG, "fps=%.1f heap_free=%u heap_largest=%u", frames * 1000000.0f / (float)(now - last_report),
                 (unsigned)esp_get_free_heap_size(),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
        frames = 0;
        last_report = now;
    }
}

void I_SetPallete_e32(const unsigned short *pallete)
{
    if (pallete != NULL) {
        display_set_palette(pallete);
    }
}

void I_ProcessKeyEvents(void)
{
    input_poll();
}

int I_GetTime_e32(void)
{
    // 35 Hz Doom tics, same cadence as the original.
    return (int)((esp_timer_get_time() * 35) / 1000000);
}

void I_Error(const char *error, ...)
{
    char msg[256];
    va_list v;
    va_start(v, error);
    vsnprintf(msg, sizeof(msg), error, v);
    va_end(v);

    ESP_LOGE(TAG, "I_Error: %s", msg);
    // Red screen: unmistakable at a glance; the message is on the console.
    display_clear(0x4000);
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void I_Quit_e32(void)
{
    esp_restart();
}
