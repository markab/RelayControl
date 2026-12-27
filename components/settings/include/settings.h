/*
 * settings: the controller's saved configuration, in NVS as one JSON document (key
 * "cfg", namespace "rc"). The same fields as the simulator's settings.json and the
 * shapes docs/API.md uses, so the web API converts directly.
 *
 * Wi-Fi credentials are not here: esp_wifi keeps them, where Matter also reads them.
 * Per-device codes are not here either: identity.h, in the fctry partition, which a
 * factory reset keeps.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "cJSON.h"
#include "door_logic.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define RC_CHANNELS 6
#define RC_NAME_MAX 32
#define RC_HOSTNAME_MAX 32
#define RC_NO_GPIO (-1)

typedef enum {
    RC_ROLE_UNUSED = 0,
    RC_ROLE_DOOR_OPEN,
    RC_ROLE_DOOR_CLOSE,
    RC_ROLE_MOMENTARY,
    RC_ROLE_SWITCH,
    RC_ROLE_LIGHT,
} rc_role_t;

typedef enum {
    RC_MATTER_WINDOW = 0, /* Window Covering: what Alexa supports today */
    RC_MATTER_CLOSURE,    /* Matter 1.5 Closure, tagged garage door */
} rc_matter_type_t;

typedef struct {
    rc_role_t role;
    char name[RC_NAME_MAX + 1];
    uint32_t pulse_ms; /* momentary only */
} rc_channel_t;

typedef struct {
    uint32_t pulse_ms;
    uint32_t open_travel_s; /* closed to open */
    uint32_t close_travel_s;
    door_stop_mode_t stop_mode;
    int closed_sensor_gpio; /* RC_NO_GPIO if not fitted */
    int open_sensor_gpio;
    /* Which way round each switch reads: "at the limit" when the magnet is present (a
     * normally open switch, closed by the magnet: the default) or absent. */
    bool closed_sensor_absent;
    bool open_sensor_absent;
    /* The door goes past the switch before it stops, so the switch only pulses (door_logic.h). */
    bool closed_sensor_passes;
    bool open_sensor_passes;
    uint32_t sensor_debounce_ms; /* RC_DEBOUNCE_MIN_MS..RC_DEBOUNCE_MAX_MS */
} rc_door_cfg_t;

#define RC_DEBOUNCE_DEFAULT_MS 50
#define RC_DEBOUNCE_MIN_MS 10
#define RC_DEBOUNCE_MAX_MS 500

typedef struct {
    rc_channel_t ch[RC_CHANNELS];
    rc_door_cfg_t door;
} rc_relays_t;

/* Adds open_travel_s, close_travel_s and travel_s (the longer, for firmware and clients from
 * before 0.1.7, which know only that) to a door object. */
void settings_door_travel_to_json(cJSON *door, const rc_door_cfg_t *cfg);

typedef struct {
    bool set;
    uint8_t salt[16];
    uint32_t iterations;
    uint8_t hash[32];
} rc_admin_t;

typedef struct {
    rc_admin_t admin;
    rc_relays_t relays;
    char name[RC_NAME_MAX + 1];
    char hostname[RC_HOSTNAME_MAX + 1];
    bool matter_allow_open;
    rc_matter_type_t matter_type;
} rc_settings_t;

/* GPIOs offered for reed switches: on header H1 (4, 5, 6, 7) and H2 (15, 16), and used
 * for nothing else on the ESP32-S3-Relay-6CH (Waveshare's schematic; docs/API.md). */
extern const int RC_SENSOR_GPIO_OPTIONS[];
extern const size_t RC_SENSOR_GPIO_OPTION_COUNT;

/* Loads the saved settings, or defaults built from identity.h. Call after nvs_flash_init
 * and identity_init. */
esp_err_t settings_init(void);

/* A copy of the current settings. */
void settings_get(rc_settings_t *out);

/* Replaces and saves the settings. */
esp_err_t settings_set(const rc_settings_t *in);

/* Back to defaults (factory reset); the per-device identity is kept. */
esp_err_t settings_reset(void);
/* Factory reset: erases the whole "nvs" partition (settings, Wi-Fi, admin password,
 * HomeKit and Matter pairings), keeping identity.h's codes in fctry. Restart straight
 * after: the running stacks still hold their copies. */
esp_err_t settings_erase_all(void);

/* Door state to assume at boot, and saving it when the door comes to rest. */
door_state_t settings_load_door_state(void);
void settings_save_door_state(door_state_t s);

/* Helpers shared by the web API and the HomeKit/Matter bridges. */
const char *settings_role_str(rc_role_t r);
bool settings_door_enabled(const rc_relays_t *r);
int settings_door_channel(const rc_relays_t *r, rc_role_t which); /* 0-based, or -1 */
/* A string naming the devices Apple Home and Alexa see; if it changes they may need re-pairing. */
void settings_exposed_signature(const rc_relays_t *r, char *out, size_t len);
/* The signature plus the names those devices carry: if it changes, the bridges must restart
 * to show the new names (no re-pairing). */
#define RC_EXPOSED_NAMES_LEN 320
void settings_exposed_names(const rc_settings_t *s, char *out, size_t len);

/* docs/API.md "Relay roles": JSON in and out, with its validation. On failure, err gets
 * a message for the person and false is returned. */
cJSON *settings_relays_to_json(const rc_relays_t *r);
bool settings_relays_from_json(const cJSON *j, rc_relays_t *out, char *err, size_t err_len);

bool settings_valid_hostname(const char *h);

#ifdef __cplusplus
}
#endif
