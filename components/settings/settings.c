#include "settings.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "identity.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

static const char *TAG = "settings";
static const char *NS = "rc";

const int RC_SENSOR_GPIO_OPTIONS[] = {4, 5, 6, 7, 15, 16};
const size_t RC_SENSOR_GPIO_OPTION_COUNT = sizeof(RC_SENSOR_GPIO_OPTIONS) / sizeof(int);

static SemaphoreHandle_t s_lock;
static rc_settings_t s_cfg;

static const char *ROLE_NAMES[] = {
    [RC_ROLE_UNUSED] = "unused",       [RC_ROLE_DOOR_OPEN] = "door_open",
    [RC_ROLE_DOOR_CLOSE] = "door_close", [RC_ROLE_MOMENTARY] = "momentary",
    [RC_ROLE_SWITCH] = "switch",       [RC_ROLE_LIGHT] = "light",
};

const char *settings_role_str(rc_role_t r)
{
    return (r <= RC_ROLE_LIGHT) ? ROLE_NAMES[r] : "unused";
}

static bool role_from_str(const char *s, rc_role_t *out)
{
    for (int i = 0; i <= RC_ROLE_LIGHT; i++) {
        if (s && strcmp(s, ROLE_NAMES[i]) == 0) {
            *out = (rc_role_t)i;
            return true;
        }
    }
    return false;
}

static void defaults(rc_settings_t *c)
{
    const rc_identity_t *id = identity_get();
    memset(c, 0, sizeof(*c));
    for (int i = 0; i < RC_CHANNELS; i++) {
        c->relays.ch[i].role = RC_ROLE_UNUSED;
        c->relays.ch[i].pulse_ms = 500;
    }
    c->relays.ch[CONFIG_RC_DOOR_OPEN_CHANNEL - 1].role = RC_ROLE_DOOR_OPEN;
    c->relays.ch[CONFIG_RC_DOOR_CLOSE_CHANNEL - 1].role = RC_ROLE_DOOR_CLOSE;
    c->relays.door.pulse_ms = CONFIG_RC_DOOR_PULSE_MS;
    c->relays.door.open_travel_s = CONFIG_RC_DOOR_TRAVEL_MS / 1000;
    c->relays.door.close_travel_s = CONFIG_RC_DOOR_TRAVEL_MS / 1000;
    c->relays.door.stop_mode = DOOR_STOP_SAME_INPUT;
    c->relays.door.closed_sensor_gpio = RC_NO_GPIO;
    c->relays.door.open_sensor_gpio = RC_NO_GPIO;
    c->relays.door.sensor_debounce_ms = RC_DEBOUNCE_DEFAULT_MS;
    snprintf(c->name, sizeof(c->name), "Garage Door %s", id->suffix);
    snprintf(c->hostname, sizeof(c->hostname), "relaycontrol-%s", id->suffix);
    for (char *p = c->hostname; *p; p++) {
        *p = (char)tolower((unsigned char)*p);
    }
    c->matter_allow_open = true;
    c->matter_type = RC_MATTER_WINDOW;
}

/* ---------- helpers ---------- */

bool settings_door_enabled(const rc_relays_t *r)
{
    return settings_door_channel(r, RC_ROLE_DOOR_OPEN) >= 0;
}

int settings_door_channel(const rc_relays_t *r, rc_role_t which)
{
    for (int i = 0; i < RC_CHANNELS; i++) {
        if (r->ch[i].role == which) {
            return i;
        }
    }
    return -1;
}

void settings_exposed_signature(const rc_relays_t *r, char *out, size_t len)
{
    size_t n = 0;
    out[0] = '\0';
    for (int i = 0; i < RC_CHANNELS && n < len; i++) {
        rc_role_t role = r->ch[i].role;
        if (role == RC_ROLE_UNUSED || role == RC_ROLE_DOOR_CLOSE) {
            continue;
        }
        if (role == RC_ROLE_DOOR_OPEN) {
            n += snprintf(out + n, len - n, "door,");
        } else {
            n += snprintf(out + n, len - n, "%d:%s,", i + 1, ROLE_NAMES[role]);
        }
    }
}

void settings_exposed_names(const rc_settings_t *s, char *out, size_t len)
{
    settings_exposed_signature(&s->relays, out, len);
    size_t n = strlen(out);
    if (n < len) {
        n += snprintf(out + n, len - n, "|%s", s->name);
    }
    for (int i = 0; i < RC_CHANNELS && n < len; i++) {
        rc_role_t role = s->relays.ch[i].role;
        if (role == RC_ROLE_MOMENTARY || role == RC_ROLE_SWITCH || role == RC_ROLE_LIGHT) {
            n += snprintf(out + n, len - n, "|%d=%s", i + 1, s->relays.ch[i].name);
        }
    }
}

bool settings_valid_hostname(const char *h)
{
    size_t n = h ? strlen(h) : 0;
    if (n < 1 || n > RC_HOSTNAME_MAX || h[0] == '-' || h[n - 1] == '-') {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        char c = h[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) {
            return false;
        }
    }
    return true;
}

static void hex_encode(const uint8_t *in, size_t n, char *out)
{
    for (size_t i = 0; i < n; i++) {
        sprintf(out + 2 * i, "%02x", in[i]);
    }
}

static bool hex_decode(const char *s, uint8_t *out, size_t n)
{
    if (!s || strlen(s) != 2 * n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        if (sscanf(s + 2 * i, "%2x", &v) != 1) {
            return false;
        }
        out[i] = (uint8_t)v;
    }
    return true;
}

/* ---------- relays JSON (docs/API.md) ---------- */

void settings_door_travel_to_json(cJSON *door, const rc_door_cfg_t *cfg)
{
    uint32_t longer = cfg->open_travel_s > cfg->close_travel_s ? cfg->open_travel_s : cfg->close_travel_s;
    cJSON_AddNumberToObject(door, "travel_s", longer);
    cJSON_AddNumberToObject(door, "open_travel_s", cfg->open_travel_s);
    cJSON_AddNumberToObject(door, "close_travel_s", cfg->close_travel_s);
}

cJSON *settings_relays_to_json(const rc_relays_t *r)
{
    cJSON *j = cJSON_CreateObject();
    cJSON *chs = cJSON_AddArrayToObject(j, "channels");
    for (int i = 0; i < RC_CHANNELS; i++) {
        cJSON *c = cJSON_CreateObject();
        cJSON_AddNumberToObject(c, "ch", i + 1);
        cJSON_AddStringToObject(c, "role", settings_role_str(r->ch[i].role));
        cJSON_AddStringToObject(c, "name", r->ch[i].name);
        cJSON_AddNumberToObject(c, "pulse_ms", r->ch[i].pulse_ms);
        cJSON_AddItemToArray(chs, c);
    }
    cJSON *d = cJSON_AddObjectToObject(j, "door");
    cJSON_AddNumberToObject(d, "pulse_ms", r->door.pulse_ms);
    settings_door_travel_to_json(d, &r->door);
    cJSON_AddStringToObject(d, "stop_mode", r->door.stop_mode == DOOR_STOP_OPPOSITE_INPUT ? "opposite" : "same");
    if (r->door.closed_sensor_gpio == RC_NO_GPIO) {
        cJSON_AddNullToObject(d, "closed_sensor_gpio");
    } else {
        cJSON_AddNumberToObject(d, "closed_sensor_gpio", r->door.closed_sensor_gpio);
    }
    if (r->door.open_sensor_gpio == RC_NO_GPIO) {
        cJSON_AddNullToObject(d, "open_sensor_gpio");
    } else {
        cJSON_AddNumberToObject(d, "open_sensor_gpio", r->door.open_sensor_gpio);
    }
    cJSON_AddStringToObject(d, "closed_sensor_active", r->door.closed_sensor_absent ? "absent" : "present");
    cJSON_AddStringToObject(d, "open_sensor_active", r->door.open_sensor_absent ? "absent" : "present");
    cJSON_AddStringToObject(d, "closed_sensor_travel", r->door.closed_sensor_passes ? "passes" : "stops");
    cJSON_AddStringToObject(d, "open_sensor_travel", r->door.open_sensor_passes ? "passes" : "stops");
    cJSON_AddNumberToObject(d, "sensor_debounce_ms", r->door.sensor_debounce_ms);
    return j;
}

#define FAIL(...)                                  \
    do {                                           \
        snprintf(err, err_len, __VA_ARGS__);       \
        return false;                              \
    } while (0)

static bool get_int(const cJSON *o, const char *key, long lo, long hi, long *out)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsNumber(v)) {
        return false;
    }
    double d = v->valuedouble;
    if (d != (double)(long)d || d < lo || d > hi) {
        return false;
    }
    *out = (long)d;
    return true;
}

/* One direction's travel time. Missing (settings saved before 0.1.7): the single travel_s. */
static bool get_travel(const cJSON *door, const char *key, uint32_t *out)
{
    long v;
    if (!get_int(door, cJSON_GetObjectItemCaseSensitive(door, key) ? key : "travel_s", 3, 120, &v)) {
        return false;
    }
    *out = (uint32_t)v;
    return true;
}

static bool get_gpio(const cJSON *o, const char *key, int *out)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (v == NULL || cJSON_IsNull(v)) {
        *out = RC_NO_GPIO;
        return true;
    }
    if (!cJSON_IsNumber(v)) {
        return false;
    }
    for (size_t i = 0; i < RC_SENSOR_GPIO_OPTION_COUNT; i++) {
        if (v->valuedouble == RC_SENSOR_GPIO_OPTIONS[i]) {
            *out = RC_SENSOR_GPIO_OPTIONS[i];
            return true;
        }
    }
    return false;
}

/* "present" or "absent"; missing (settings saved before 0.1.4) means present. */
static bool get_choice(const cJSON *o, const char *key, const char *no, const char *yes, bool *out)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);
    if (v == NULL) {
        *out = false;
        return true;
    }
    if (!cJSON_IsString(v)) {
        return false;
    }
    *out = strcmp(v->valuestring, yes) == 0;
    return *out || strcmp(v->valuestring, no) == 0;
}

static void trim_copy(char *dst, size_t dst_len, const char *src)
{
    while (*src == ' ' || *src == '\t') {
        src++;
    }
    size_t n = strlen(src);
    while (n > 0 && (src[n - 1] == ' ' || src[n - 1] == '\t')) {
        n--;
    }
    if (n >= dst_len) {
        n = dst_len - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

bool settings_relays_from_json(const cJSON *j, rc_relays_t *out, char *err, size_t err_len)
{
    const cJSON *chs = cJSON_GetObjectItemCaseSensitive(j, "channels");
    const cJSON *door = cJSON_GetObjectItemCaseSensitive(j, "door");
    if (!cJSON_IsArray(chs) || cJSON_GetArraySize(chs) != RC_CHANNELS || !cJSON_IsObject(door)) {
        FAIL("Expected %d channels and a door section", RC_CHANNELS);
    }
    rc_relays_t r;
    memset(&r, 0, sizeof(r));
    int opens = 0, closes = 0;
    for (int i = 0; i < RC_CHANNELS; i++) {
        const cJSON *c = cJSON_GetArrayItem(chs, i);
        long ch;
        if (!cJSON_IsObject(c) || !get_int(c, "ch", 1, RC_CHANNELS, &ch) || ch != i + 1) {
            FAIL("Channels must be listed 1 to %d in order", RC_CHANNELS);
        }
        const cJSON *role = cJSON_GetObjectItemCaseSensitive(c, "role");
        if (!cJSON_IsString(role) || !role_from_str(role->valuestring, &r.ch[i].role)) {
            FAIL("Relay %d: unknown role", i + 1);
        }
        const cJSON *name = cJSON_GetObjectItemCaseSensitive(c, "name");
        char buf[RC_NAME_MAX * 4 + 1] = "";
        if (cJSON_IsString(name)) {
            trim_copy(buf, sizeof(buf), name->valuestring);
        }
        if (strlen(buf) > RC_NAME_MAX) {
            FAIL("Relay %d: name is longer than %d characters", i + 1, RC_NAME_MAX);
        }
        rc_role_t ro = r.ch[i].role;
        bool named = ro == RC_ROLE_MOMENTARY || ro == RC_ROLE_SWITCH || ro == RC_ROLE_LIGHT;
        if (named && buf[0] == '\0') {
            FAIL("Relay %d: give it a name, shown in Apple Home and Alexa", i + 1);
        }
        if (named) {
            strcpy(r.ch[i].name, buf);
        }
        r.ch[i].pulse_ms = 500;
        if (ro == RC_ROLE_MOMENTARY) {
            long ms;
            if (!get_int(c, "pulse_ms", 100, 10000, &ms)) {
                FAIL("Relay %d pulse must be a whole number from 100 to 10000", i + 1);
            }
            r.ch[i].pulse_ms = (uint32_t)ms;
        }
        opens += ro == RC_ROLE_DOOR_OPEN;
        closes += ro == RC_ROLE_DOOR_CLOSE;
    }
    if (opens > 1 || closes > 1) {
        FAIL("Only one relay can be the door's open relay, and one its close relay");
    }
    if (opens != closes) {
        FAIL("The garage door needs both an open relay and a close relay");
    }
    long v;
    if (!get_int(door, "pulse_ms", 100, 2000, &v)) {
        FAIL("Door pulse length must be a whole number from 100 to 2000");
    }
    r.door.pulse_ms = (uint32_t)v;
    if (!get_travel(door, "open_travel_s", &r.door.open_travel_s)) {
        FAIL("Time to open must be a whole number from 3 to 120");
    }
    if (!get_travel(door, "close_travel_s", &r.door.close_travel_s)) {
        FAIL("Time to close must be a whole number from 3 to 120");
    }
    const cJSON *sm = cJSON_GetObjectItemCaseSensitive(door, "stop_mode");
    if (cJSON_IsString(sm) && strcmp(sm->valuestring, "same") == 0) {
        r.door.stop_mode = DOOR_STOP_SAME_INPUT;
    } else if (cJSON_IsString(sm) && strcmp(sm->valuestring, "opposite") == 0) {
        r.door.stop_mode = DOOR_STOP_OPPOSITE_INPUT;
    } else {
        FAIL("Unknown stop mode");
    }
    if (!get_gpio(door, "closed_sensor_gpio", &r.door.closed_sensor_gpio)) {
        FAIL("Closed sensor: that GPIO isn't available");
    }
    if (!get_gpio(door, "open_sensor_gpio", &r.door.open_sensor_gpio)) {
        FAIL("Open sensor: that GPIO isn't available");
    }
    if (r.door.closed_sensor_gpio != RC_NO_GPIO && r.door.closed_sensor_gpio == r.door.open_sensor_gpio) {
        FAIL("The two sensors need different GPIOs");
    }
    if (!get_choice(door, "closed_sensor_active", "present", "absent", &r.door.closed_sensor_absent)) {
        FAIL("Closed sensor: active when the magnet is present or absent");
    }
    if (!get_choice(door, "open_sensor_active", "present", "absent", &r.door.open_sensor_absent)) {
        FAIL("Open sensor: active when the magnet is present or absent");
    }
    if (!get_choice(door, "closed_sensor_travel", "stops", "passes", &r.door.closed_sensor_passes)) {
        FAIL("Closed sensor: the door stops at the switch or passes it");
    }
    if (!get_choice(door, "open_sensor_travel", "stops", "passes", &r.door.open_sensor_passes)) {
        FAIL("Open sensor: the door stops at the switch or passes it");
    }
    if (cJSON_GetObjectItemCaseSensitive(door, "sensor_debounce_ms") == NULL) {
        r.door.sensor_debounce_ms = RC_DEBOUNCE_DEFAULT_MS;
    } else if (!get_int(door, "sensor_debounce_ms", RC_DEBOUNCE_MIN_MS, RC_DEBOUNCE_MAX_MS, &v)) {
        FAIL("Sensor debounce must be a whole number from %d to %d", RC_DEBOUNCE_MIN_MS, RC_DEBOUNCE_MAX_MS);
    } else {
        r.door.sensor_debounce_ms = (uint32_t)v;
    }
    *out = r;
    return true;
}

/* ---------- persistence ---------- */

static char *to_json(const rc_settings_t *c)
{
    cJSON *j = cJSON_CreateObject();
    if (c->admin.set) {
        char salt[33], hash[65];
        hex_encode(c->admin.salt, sizeof(c->admin.salt), salt);
        hex_encode(c->admin.hash, sizeof(c->admin.hash), hash);
        cJSON *a = cJSON_AddObjectToObject(j, "admin");
        cJSON_AddStringToObject(a, "salt", salt);
        cJSON_AddNumberToObject(a, "iterations", c->admin.iterations);
        cJSON_AddStringToObject(a, "hash", hash);
    } else {
        cJSON_AddNullToObject(j, "admin");
    }
    cJSON_AddItemToObject(j, "relays", settings_relays_to_json(&c->relays));
    cJSON_AddStringToObject(j, "name", c->name);
    cJSON_AddStringToObject(j, "hostname", c->hostname);
    cJSON *m = cJSON_AddObjectToObject(j, "matter");
    cJSON_AddBoolToObject(m, "allow_open", c->matter_allow_open);
    cJSON_AddStringToObject(m, "type", c->matter_type == RC_MATTER_CLOSURE ? "closure" : "window");
    char *s = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    return s;
}

/* Fills c from saved JSON over the defaults already in c; a bad or missing part keeps
 * its default rather than losing the rest. */
static void from_json(const char *s, rc_settings_t *c)
{
    cJSON *j = cJSON_Parse(s);
    if (!j) {
        ESP_LOGE(TAG, "saved settings don't parse; using defaults");
        return;
    }
    const cJSON *a = cJSON_GetObjectItemCaseSensitive(j, "admin");
    if (cJSON_IsObject(a)) {
        const cJSON *it = cJSON_GetObjectItemCaseSensitive(a, "iterations");
        if (hex_decode(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(a, "salt")), c->admin.salt, 16) &&
            hex_decode(cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(a, "hash")), c->admin.hash, 32) &&
            cJSON_IsNumber(it) && it->valuedouble >= 1) {
            c->admin.iterations = (uint32_t)it->valuedouble;
            c->admin.set = true;
        }
    }
    char err[96];
    rc_relays_t r;
    if (settings_relays_from_json(cJSON_GetObjectItemCaseSensitive(j, "relays"), &r, err, sizeof(err))) {
        c->relays = r;
    } else {
        ESP_LOGW(TAG, "saved relay roles invalid (%s); using defaults", err);
    }
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "name"));
    if (name && name[0] && strlen(name) <= RC_NAME_MAX) {
        strcpy(c->name, name);
    }
    const char *host = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j, "hostname"));
    if (settings_valid_hostname(host)) {
        strcpy(c->hostname, host);
    }
    const cJSON *m = cJSON_GetObjectItemCaseSensitive(j, "matter");
    const cJSON *ao = cJSON_GetObjectItemCaseSensitive(m, "allow_open");
    if (cJSON_IsBool(ao)) {
        c->matter_allow_open = cJSON_IsTrue(ao);
    }
    const char *type = cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(m, "type"));
    if (type) {
        c->matter_type = strcmp(type, "closure") == 0 ? RC_MATTER_CLOSURE : RC_MATTER_WINDOW;
    }
    cJSON_Delete(j);
}

static esp_err_t save_locked(void)
{
    char *s = to_json(&s_cfg);
    if (!s) {
        return ESP_ERR_NO_MEM;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (!err) {
        err = nvs_set_str(h, "cfg", s);
        if (!err) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    cJSON_free(s);
    if (err) {
        ESP_LOGE(TAG, "saving settings failed: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t settings_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) {
        return ESP_ERR_NO_MEM;
    }
    defaults(&s_cfg);
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        size_t len = 0;
        if (nvs_get_str(h, "cfg", NULL, &len) == ESP_OK && len > 0) {
            char *s = malloc(len);
            if (s && nvs_get_str(h, "cfg", s, &len) == ESP_OK) {
                from_json(s, &s_cfg);
            }
            free(s);
        }
        nvs_close(h);
    }
    ESP_LOGI(TAG, "name \"%s\", host %s.local, admin password %s", s_cfg.name, s_cfg.hostname,
             s_cfg.admin.set ? "set" : "not set (setup)");
    return ESP_OK;
}

void settings_get(rc_settings_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_cfg;
    xSemaphoreGive(s_lock);
}

esp_err_t settings_set(const rc_settings_t *in)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_cfg = *in;
    esp_err_t err = save_locked();
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t settings_reset(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    defaults(&s_cfg);
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

door_state_t settings_load_door_state(void)
{
    uint8_t v = DOOR_CLOSED;
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        nvs_get_u8(h, "door", &v);
        nvs_close(h);
    }
    /* Only rest states are saved; anything else means it was moving: assume closed. */
    return v == DOOR_OPEN ? DOOR_OPEN : DOOR_CLOSED;
}

void settings_save_door_state(door_state_t s)
{
    if (s != DOOR_OPEN && s != DOOR_CLOSED) {
        return;
    }
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) {
        uint8_t cur = 0xFF;
        if (nvs_get_u8(h, "door", &cur) != ESP_OK || cur != (uint8_t)s) {
            nvs_set_u8(h, "door", (uint8_t)s);
            nvs_commit(h);
        }
        nvs_close(h);
    }
}

esp_err_t settings_erase_all(void)
{
    ESP_LOGW(TAG, "factory reset: erasing settings, Wi-Fi and pairings");
    return nvs_flash_erase();
}
