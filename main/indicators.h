/* RGB status LED (WS2812) and passive buzzer. */
#pragma once

#include <stdint.h>

#include "esp_err.h"

esp_err_t indicators_init(void);
void indicators_led(uint8_t r, uint8_t g, uint8_t b);
/* Non-blocking: starts a tone that stops itself after ms. */
void indicators_beep(uint32_t freq_hz, uint32_t ms);
/* Blink blue and beep a few times (runs in its own short-lived task). */
void indicators_identify(void);
