/*
 * relay_driver: drives the relay GPIOs from a relay_logic_t.
 * Call relay_driver_init() before anything else at boot so every relay is
 * driven to its inactive level as early as possible.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "relay_logic.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t count;
    int gpio[RELAY_MAX_CHANNELS];
    bool active_high;
} relay_hw_cfg_t;

esp_err_t relay_driver_init(const relay_hw_cfg_t *hw);

/* Write every channel's GPIO to match the logic state. */
void relay_driver_apply(const relay_logic_t *l);

/* Drive every relay inactive directly, bypassing the logic (shutdown, faults). */
void relay_driver_force_all_off(void);

#ifdef __cplusplus
}
#endif
