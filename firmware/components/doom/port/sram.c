#include "sram.h"

#include <string.h>

#include "esp_log.h"
#include "esp_partition.h"

static const char *TAG = "saves";

// Save games and the engine's settings record, backed by the "saves" flash partition (32 KB).
// The engine talks to a 4 KB RAM shadow; SramWrite updates it and flushes to flash.
//
// Flash wear and power loss: the partition holds TWO copies ("slots") of the shadow, each
// 16-byte header + 4 KB data in its own 8 KB region. A flush erases and rewrites the inactive
// slot only, so the previous good copy stays intact if power dies mid-write, and a write that
// would not change anything (the engine saves settings on every menu tick) costs no erase.

#define SRAM_SHADOW_SIZE 4096
#define SLOT_MAGIC 0x53415632u /* "SAV2" */
#define SLOT_HEADER 16         /* magic, seq, crc32, reserved */
#define SLOT_STRIDE 0x2000     /* 8 KB per slot: two 4 KB erase sectors */

static const esp_partition_t *s_part;
static unsigned char s_shadow[SRAM_SHADOW_SIZE]; // what the engine reads and writes
static unsigned char s_saved[SRAM_SHADOW_SIZE];  // last state verified in flash
static int s_active_slot = -1;                   // slot holding s_saved (-1: none yet)
static uint32_t s_active_seq;

static uint32_t crc32(const unsigned char *p, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

static void put_u32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

static uint32_t get_u32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

esp_err_t sram_init(void)
{
    s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, 0x41, "saves");
    if (s_part == NULL) {
        ESP_LOGE(TAG, "no 'saves' partition in the partition table");
        return ESP_ERR_NOT_FOUND;
    }
    if (s_part->size < 2 * SLOT_STRIDE) {
        ESP_LOGE(TAG, "'saves' partition is %u bytes, need %u", (unsigned)s_part->size,
                 (unsigned)(2 * SLOT_STRIDE));
        s_part = NULL;
        return ESP_ERR_INVALID_SIZE;
    }

    memset(s_shadow, 0, sizeof(s_shadow));
    memset(s_saved, 0, sizeof(s_saved));
    s_active_slot = -1;
    s_active_seq = 0;

    // Pick the newest copy whose CRC still matches; a torn write fails that check and the
    // other copy wins.
    for (int slot = 0; slot < 2; slot++) {
        unsigned char hdr[SLOT_HEADER];
        unsigned char data[SRAM_SHADOW_SIZE];
        const size_t base = (size_t)slot * SLOT_STRIDE;
        if (esp_partition_read(s_part, base, hdr, sizeof(hdr)) != ESP_OK ||
            esp_partition_read(s_part, base + SLOT_HEADER, data, sizeof(data)) != ESP_OK) {
            continue;
        }
        if (get_u32(hdr) != SLOT_MAGIC || crc32(data, sizeof(data)) != get_u32(hdr + 8)) {
            continue;
        }
        const uint32_t seq = get_u32(hdr + 4);
        if (s_active_slot < 0 || (int32_t)(seq - s_active_seq) > 0) {
            s_active_slot = slot;
            s_active_seq = seq;
            memcpy(s_shadow, data, sizeof(s_shadow));
            memcpy(s_saved, data, sizeof(s_saved));
        }
    }

    if (s_active_slot >= 0) {
        ESP_LOGI(TAG, "save partition ready (slot %d, seq %u)", s_active_slot, (unsigned)s_active_seq);
    } else {
        ESP_LOGI(TAG, "save partition blank");
    }
    return ESP_OK;
}

static void sram_flush(void)
{
    if (s_part == NULL) {
        return;
    }
    if (memcmp(s_shadow, s_saved, SRAM_SHADOW_SIZE) == 0) {
        return; // nothing changed since the last verified write: no erase, no wear
    }

    const int target = (s_active_slot == 0) ? 1 : 0;
    const uint32_t seq = s_active_seq + 1;
    const size_t base = (size_t)target * SLOT_STRIDE;

    unsigned char hdr[SLOT_HEADER];
    put_u32(hdr, SLOT_MAGIC);
    put_u32(hdr + 4, seq);
    put_u32(hdr + 8, crc32(s_shadow, SRAM_SHADOW_SIZE));
    put_u32(hdr + 12, 0);

    esp_err_t err = esp_partition_erase_range(s_part, base, SLOT_STRIDE);
    if (err == ESP_OK) {
        err = esp_partition_write(s_part, base, hdr, sizeof(hdr));
    }
    if (err == ESP_OK) {
        err = esp_partition_write(s_part, base + SLOT_HEADER, s_shadow, SRAM_SHADOW_SIZE);
    }
    if (err == ESP_OK) {
        // Read back: a save that is only in RAM is worse than a reported failure.
        unsigned char rh[SLOT_HEADER];
        unsigned char check[32];
        err = esp_partition_read(s_part, base, rh, sizeof(rh));
        if (err == ESP_OK) {
            err = esp_partition_read(s_part, base + SLOT_HEADER, check, sizeof(check));
        }
        if (err == ESP_OK && (memcmp(rh, hdr, sizeof(hdr)) != 0 || memcmp(check, s_shadow, sizeof(check)) != 0)) {
            err = ESP_ERR_INVALID_CRC;
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "save flush failed: %s", esp_err_to_name(err));
        return;
    }
    s_active_slot = target;
    s_active_seq = seq;
    memcpy(s_saved, s_shadow, sizeof(s_saved));
    ESP_LOGI(TAG, "saved %u bytes to flash (slot %d, seq %u)", (unsigned)SRAM_SHADOW_SIZE, target,
             (unsigned)seq);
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
