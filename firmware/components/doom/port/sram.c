#include "sram.h"

#include <string.h>

#include "esp_log.h"
#include "esp_partition.h"

static const char *TAG = "saves";

#define SRAM_SHADOW_SIZE 4096

static const esp_partition_t *s_part;
static unsigned char s_shadow[SRAM_SHADOW_SIZE];

esp_err_t sram_init(void)
{
    s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x41, "saves");
    if (s_part == NULL) {
        ESP_LOGE(TAG, "no 'saves' partition in the partition table");
        return ESP_ERR_NOT_FOUND;
    }
    if (s_part->size < SRAM_SHADOW_SIZE) {
        ESP_LOGE(TAG, "'saves' partition is %u bytes, need %u", (unsigned)s_part->size,
                 (unsigned)SRAM_SHADOW_SIZE);
        return ESP_ERR_INVALID_SIZE;
    }

    esp_err_t err = esp_partition_read(s_part, 0, s_shadow, SRAM_SHADOW_SIZE);
    if (err != ESP_OK) {
        return err;
    }

    // Fresh flash reads as 0xFF; GBADoom expects zero-filled virgin SRAM.
    bool blank = true;
    for (int i = 0; i < 64; i++) {
        if (s_shadow[i] != 0xFF) {
            blank = false;
            break;
        }
    }
    if (blank) {
        memset(s_shadow, 0, SRAM_SHADOW_SIZE);
    }
    ESP_LOGI(TAG, "save partition ready (%s)", blank ? "blank" : "existing data");
    return ESP_OK;
}

static void sram_flush(void)
{
    if (s_part == NULL) {
        return;
    }
    esp_err_t err = esp_partition_erase_range(s_part, 0, SRAM_SHADOW_SIZE);
    if (err == ESP_OK) {
        err = esp_partition_write(s_part, 0, s_shadow, SRAM_SHADOW_SIZE);
    }
    if (err == ESP_OK) {
        // Read back: a save that is only in RAM is worse than a reported failure.
        unsigned char check[16];
        err = esp_partition_read(s_part, 0, check, sizeof(check));
        if (err == ESP_OK && memcmp(check, s_shadow, sizeof(check)) != 0) {
            err = ESP_ERR_INVALID_CRC;
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "save flush failed: %s", esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "saved %u bytes to flash", (unsigned)SRAM_SHADOW_SIZE);
    }
}

// Engine contract (include/gba_functions.h): SaveSRAM/LoadSRAM call these.
void SramRead(unsigned char *dst, unsigned int size, unsigned int offset)
{
    if (offset + size > SRAM_SHADOW_SIZE) {
        ESP_LOGE(TAG, "SramRead out of range (%u+%u)", offset, size);
        memset(dst, 0, size);
        return;
    }
    memcpy(dst, s_shadow + offset, size);
}

void SramWrite(const unsigned char *src, unsigned int size, unsigned int offset)
{
    if (offset + size > SRAM_SHADOW_SIZE) {
        ESP_LOGE(TAG, "SramWrite out of range (%u+%u)", offset, size);
        return;
    }
    memcpy(s_shadow + offset, src, size);
    sram_flush();
}
