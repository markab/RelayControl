/*
 * control: owns the relay and door state machines, serialises access to them and
 * drives the GPIOs. Every front end (console, web UI, HomeKit, Matter) goes through here.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "door_logic.h"
#include "esp_err.h"
#include "relay_logic.h"

typedef struct {
    bool relay_on[RELAY_MAX_CHANNELS];
    uint8_t relay_count;
    door_state_t door_state;
    door_state_t door_target;
    bool door_obstruction;
    uint8_t door_open_ch;  /* 0-based */
    uint8_t door_close_ch; /* 0-based */
} control_status_t;

esp_err_t control_init(void);

/* ch is 0-based */
relay_err_t control_relay_on(uint8_t ch);
relay_err_t control_relay_off(uint8_t ch);
relay_err_t control_relay_pulse(uint8_t ch, uint32_t ms);
void control_all_off(void);

door_err_t control_door(door_cmd_t cmd);

void control_get_status(control_status_t *out);
