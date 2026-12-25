#include "touch.h"

#include "board.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "touch";

static spi_device_handle_t s_dev;

static bool xpt_axis(uint8_t command, int *value)
{
    uint8_t tx[3] = {command, 0x00, 0x00};
    uint8_t rx[3] = {0};
    spi_transaction_t t = {
        .length = 8 * sizeof(tx),
        .tx_buffer = tx,
        .rx_buffer = rx,
    };
    if (spi_device_transmit(s_dev, &t) != ESP_OK) {
        return false;
    }
    // 12 bits right-aligned behind one dummy bit.
    *value = (int)((((uint16_t)rx[1] << 8) | rx[2]) >> 3);
    return true;
}

esp_err_t touch_init(void)
{
    const spi_bus_config_t bus = {
        .sclk_io_num = BOARD_TOUCH_SCLK,
        .mosi_io_num = BOARD_TOUCH_MOSI,
        .miso_io_num = BOARD_TOUCH_MISO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 16,
    };
    // Deliberately SPI3: the touch controller is on its own bus on this board.
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_DISABLED), TAG,
                        "touch SPI bus init failed");

    const spi_device_interface_config_t dev = {
        .clock_speed_hz = BOARD_TOUCH_PCLK_HZ,
        .mode = 0,
        .spics_io_num = BOARD_TOUCH_CS,
        .queue_size = 3,
    };
    ESP_RETURN_ON_ERROR(spi_bus_add_device(SPI3_HOST, &dev, &s_dev), TAG,
                        "touch SPI device add failed");

    const gpio_config_t irq = {
        .pin_bit_mask = 1ULL << BOARD_TOUCH_IRQ,
        .mode = GPIO_MODE_INPUT,
        // GPIO36 is an input-only pad with no internal pull-up; the module pulls IRQ up.
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&irq), TAG, "touch IRQ gpio config failed");

    ESP_LOGI(TAG, "xpt2046 on SPI3 @ %d kHz", BOARD_TOUCH_PCLK_HZ / 1000);
    return ESP_OK;
}

bool touch_read_raw(int *raw_x, int *raw_y)
{
    // PENIRQ is low while the glass is pressed.
    if (gpio_get_level(BOARD_TOUCH_IRQ) != 0) {
        return false;
    }
    int x = 0;
    int y = 0;
    if (!xpt_axis(0x90, &x) || !xpt_axis(0xD0, &y)) {
        return false;
    }
    // Reject samples that are at the rails (release bounce, film open).
    if (x <= 0 || x >= 4095 || y <= 0 || y >= 4095) {
        return false;
    }
    *raw_x = x;
    *raw_y = y;
    return true;
}
