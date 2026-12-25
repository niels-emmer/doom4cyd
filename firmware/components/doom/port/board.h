#pragma once

// Sunton ESP32-2432S028R "Cheap Yellow Display" (original micro-USB ILI9341 unit).
// Pin map and bus split: docs/ARCHITECTURE.md; proven on hardware by cyd4agents.

// Display: SPI2 (HSPI). 40 MHz, mode 0.
#define BOARD_LCD_SCLK 14
#define BOARD_LCD_MOSI 13
#define BOARD_LCD_MISO 12
#define BOARD_LCD_CS 15
#define BOARD_LCD_DC 2
#define BOARD_LCD_BL 21 // LEDC PWM, 5 kHz, 8-bit, active high
#define BOARD_LCD_H_RES 320
#define BOARD_LCD_V_RES 240
#define BOARD_LCD_PCLK_HZ (40 * 1000 * 1000)

// Touch: XPT2046 on SPI3 (VSPI), a separate bus from the display. 2 MHz, mode 0.
#define BOARD_TOUCH_SCLK 25
#define BOARD_TOUCH_MOSI 32
#define BOARD_TOUCH_MISO 39
#define BOARD_TOUCH_CS 33
#define BOARD_TOUCH_IRQ 36 // input-only pad: no internal pull-up
#define BOARD_TOUCH_PCLK_HZ (2 * 1000 * 1000)

// Speaker: 8002A amp on DAC2 (GPIO 26). Mono.
#define BOARD_SPEAKER_GPIO 26

// BOOT strapping button, active low. Used as the hardware MENU button.
#define BOARD_BOOT_GPIO 0

// RGB status LED, active low (unused by the game; available for diagnostics).
#define BOARD_LED_R 4
#define BOARD_LED_G 16
#define BOARD_LED_B 17
