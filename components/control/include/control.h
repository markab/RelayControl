/*
 * control: owns the relay and door state machines, serialises access to them and
 * drives the GPIOs. Every front end (console, web page, HomeKit, Matter) goes through here.
 *
 * Relay roles, door settings and door sensors come from settings (control_apply).
 * Front ends that show state register a listener, called after any door or relay change.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "door_logic.h"
#include "esp_err.h"
#include "relay_logic.h"
#include "settings.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool relay_on[RELAY_MAX_CHANNELS];
    uint8_t relay_count;
    bool door_enabled;
    door_state_t door_state;
    door_state_t door_target;
    bool door_obstruction;
    uint8_t door_position; /* percent open; estimated without sensors */
    bool door_sensors;
    /* The reed switches themselves, debounced: contact = the switch is closed (input at GND). */
    bool door_closed_sensor_fitted, door_closed_sensor_contact;
    bool door_open_sensor_fitted, door_open_sensor_contact;
    int door_open_ch;  /* 0-based, -1 without a door */
    int door_close_ch; /* 0-based, -1 without a door */
} control_status_t;

/* Drives every relay off. First thing at boot, before NVS or anything that can fail. */
esp_err_t control_init(void);

/* (Re)configures roles, door and sensors from settings. All relays go off first. */
void control_apply(const rc_relays_t *cfg, door_state_t initial);

typedef void (*control_listener_t)(void);
/* Called from the control timer task after a change; keep it short. Up to 4. */
void control_add_listener(control_listener_t fn);

door_err_t control_door(door_cmd_t cmd);

/* The web page's relay test (docs/API.md POST /api/relay): ch 1-6, action "on", "off" or
 * "pulse", ms < 0 for the default. Door relays and momentary relays only pulse. On refusal,
 * err says why and ESP_ERR_INVALID_ARG (bad request) or ESP_ERR_INVALID_STATE (refused). */
esp_err_t control_relay_test(int ch, const char *action, int ms, char *err, size_t err_len);

/* For HomeKit and Matter: a switch or light relay on or off, or a momentary relay's pulse.
 * ch is 0-based. */
esp_err_t control_output_set(int ch, bool on);
esp_err_t control_output_pulse(int ch);

void control_get_status(control_status_t *out);

/* Bring-up console: raw relay access, interlock still enforced. ch is 0-based. */
relay_err_t control_relay_on(uint8_t ch);
relay_err_t control_relay_off(uint8_t ch);
relay_err_t control_relay_pulse(uint8_t ch, uint32_t ms);
void control_all_off(void);

#ifdef __cplusplus
}
#endif
