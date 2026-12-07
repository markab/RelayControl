/* Waveshare ESP32-S3-Relay-6CH pin map (https://docs.waveshare.com/ESP32-S3-Relay-6CH) */
#pragma once

#define BOARD_RELAY_COUNT 6
/* CH1..CH6. GPIO45/46 (CH5/CH6) are strapping pins: check boot behaviour before using them. */
#define BOARD_RELAY_GPIOS {1, 2, 41, 42, 45, 46}

#define BOARD_GPIO_RGB_LED 38 /* WS2812 */
#define BOARD_GPIO_BUZZER  21 /* passive */
#define BOARD_GPIO_BOOT_BTN 0
#define BOARD_GPIO_RS485_TX 17
#define BOARD_GPIO_RS485_RX 18
