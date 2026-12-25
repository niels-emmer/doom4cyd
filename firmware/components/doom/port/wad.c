#include "wad.h"

#include "esp_log.h"
#include "esp_partition.h"

static const char *TAG = "wad";

// Engine contract (include/doom_iwad.h in the gbadoom component): the IWAD is a plain memory
// region, not a linked-in array.
const unsigned char *doom_iwad = NULL;
unsigned int doom_iwad_len = 0;

esp_err_t wad_init(void)
{
    const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x40, "wad");
    if (part == NULL) {
        ESP_LOGE(TAG, "no 'wad' partition in the partition table");
        return ESP_ERR_NOT_FOUND;
    }

    esp_partition_mmap_handle_t handle;
    const void *ptr = NULL;
    esp_err_t err = esp_partition_mmap(part, 0, part->size, ESP_PARTITION_MMAP_DATA, &ptr, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "mmap failed: %s", esp_err_to_name(err));
        return err;
    }

    const unsigned char *p = (const unsigned char *)ptr;
    if (part->size < 12 || p[0] != 'I' || p[1] != 'W' || p[2] != 'A' || p[3] != 'D') {
        ESP_LOGE(TAG, "wad partition does not hold an IWAD (flash the wad image at 0xB0000)");
        return ESP_ERR_INVALID_STATE;
    }

    doom_iwad = p;
    doom_iwad_len = part->size;
    ESP_LOGI(TAG, "IWAD mapped at %p (%u bytes)", ptr, (unsigned)part->size);
    return ESP_OK;
}
