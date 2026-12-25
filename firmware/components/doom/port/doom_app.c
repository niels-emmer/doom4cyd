// doom4cyd - Doom (shareware, Episode 1) for the Sunton ESP32-2432S028R "Cheap Yellow Display".
//
// Boot: display -> WAD mmap -> save partition -> input -> Doom task (engine).
// The Doom task owns core 1 and never returns; its 24 KB stack is static so the zone
// allocator below gets the largest free heap block.
#include <stdio.h>

#include "board.h"
#include "calib.h"
#include "display.h"
#include "input.h"
#include "sram.h"
#include "touch.h"
#include "ui.h"
#include "wad.h"

#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "d_main.h"
#include "global_data.h"
#include "i_video.h"
#include "z_zone.h"

static const char *TAG = "doom4cyd";

static StaticTask_t s_doom_tcb;
static StackType_t s_doom_stack[24576 / sizeof(StackType_t)];

static void doom_task(void *arg)
{
    (void)arg;

    ESP_LOGI(TAG, "before Z_Init: free=%u largest=%u", (unsigned)esp_get_free_heap_size(),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
    Z_Init();
    ESP_LOGI(TAG, "after Z_Init:  free=%u largest=%u", (unsigned)esp_get_free_heap_size(),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));

    I_PreInitGraphics();
    InitGlobals();
    D_DoomMain();

    // D_DoomMain runs the game loop forever; reaching here means the engine gave up.
    ESP_LOGE(TAG, "engine returned; halting");
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void doom_start(void)
{
    ESP_LOGI(TAG, "doom4cyd boot: free=%u largest=%u", (unsigned)esp_get_free_heap_size(),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));

    esp_err_t err = display_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "display_init failed: %s", esp_err_to_name(err));
        return;
    }

    err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "erasing NVS (%s)", esp_err_to_name(err));
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(touch_init());
    input_init(); // BOOT gpio + serial keyboard

    // Touch calibration: first boot, or when BOOT is held at power-on to re-run the wizard.
    touch_cal_t cal;
    const bool boot_held = gpio_get_level(BOARD_BOOT_GPIO) == 0;
    if (boot_held || !calib_load(&cal)) {
        ESP_LOGI(TAG, "running touch calibration wizard (%s)", boot_held ? "BOOT held" : "first boot");
        calib_run_wizard();
    }
    ui_init();

    err = wad_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no usable WAD: %s", esp_err_to_name(err));
        display_clear(0x4000);
        return;
    }
    sram_init();

    xTaskCreateStaticPinnedToCore(doom_task, "doom", sizeof(s_doom_stack) / sizeof(StackType_t), NULL,
                                  2, s_doom_stack, &s_doom_tcb, 1);
    // app_main returns: the main task is deleted, the Doom task keeps running on core 1.
}
