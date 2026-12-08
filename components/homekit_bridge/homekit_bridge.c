/*
 * One HomeKit accessory: a Garage Door Opener service for the door (primary), plus a
 * Switch for each momentary or switch relay and a Lightbulb for each light relay.
 * Apple Home groups them in one accessory, which can be shown as separate tiles.
 *
 * The services are built from the relay roles at start-up; a role change restarts the
 * controller (web_api.c), and the configuration number is bumped here when the set
 * changed, so Apple Home reloads it. Renames restart too (the SDK has no lock to change a
 * name while it runs), and count as a change here. Apple Home keeps names set in the Home
 * app itself.
 */
#include "homekit_bridge.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "control.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_system.h"
#include "hap.h"
#include "hap_apple_chars.h"
#include "hap_apple_servs.h"
#include "identity.h"
#include "indicators.h"
#include "nvs.h"
#include "settings.h"

static const char *TAG = "homekit";

/* HomeKit Current Door State / Target Door State values */
enum { HK_OPEN = 0, HK_CLOSED = 1, HK_OPENING = 2, HK_CLOSING = 3, HK_STOPPED = 4 };

static bool s_running;
static volatile bool s_pairing_closed; /* the 10-minute pairing window ran out */
static char s_setup_uri[32];
static hap_char_t *s_door_current, *s_door_target, *s_door_obstruction;
static hap_char_t *s_on[RC_CHANNELS];
static int s_last_current = -1, s_last_target = -1, s_last_obstruction = -1;
static int8_t s_last_on[RC_CHANNELS];

static int door_current(door_state_t s)
{
    switch (s) {
    case DOOR_OPEN: return HK_OPEN;
    case DOOR_OPENING: return HK_OPENING;
    case DOOR_CLOSING: return HK_CLOSING;
    case DOOR_STOPPED: return HK_STOPPED;
    default: return HK_CLOSED;
    }
}

static void update_int(hap_char_t *hc, int v, int *last)
{
    if (hc && v != *last) {
        *last = v;
        hap_val_t val = {.u = (uint32_t)v};
        hap_char_update_val(hc, &val);
    }
}

/* control listener: door and relay changes to Apple Home */
static void on_change(void)
{
    if (!s_running) {
        return;
    }
    control_status_t c;
    control_get_status(&c);
    if (s_door_current) {
        update_int(s_door_current, door_current(c.door_state), &s_last_current);
        update_int(s_door_target, c.door_target == DOOR_OPEN ? HK_OPEN : HK_CLOSED, &s_last_target);
        int obstruction = c.door_obstruction;
        if (obstruction != s_last_obstruction) {
            s_last_obstruction = obstruction;
            hap_val_t val = {.b = c.door_obstruction};
            hap_char_update_val(s_door_obstruction, &val);
        }
    }
    for (int i = 0; i < RC_CHANNELS && i < c.relay_count; i++) {
        if (s_on[i] && s_last_on[i] != (int8_t)c.relay_on[i]) {
            s_last_on[i] = c.relay_on[i];
            hap_val_t val = {.b = c.relay_on[i]};
            hap_char_update_val(s_on[i], &val);
        }
    }
}

static int door_write(hap_write_data_t w[], int count, void *serv_priv, void *write_priv)
{
    int ret = HAP_SUCCESS;
    for (int i = 0; i < count; i++) {
        if (strcmp(hap_char_get_type_uuid(w[i].hc), HAP_CHAR_UUID_TARGET_DOOR_STATE) != 0) {
            *w[i].status = HAP_STATUS_RES_ABSENT;
            ret = HAP_FAIL;
            continue;
        }
        bool open = w[i].val.u == HK_OPEN;
        ESP_LOGI(TAG, "door %s from Apple Home%s", open ? "open" : "close", w[i].remote ? " (remote)" : "");
        if (control_door(open ? DOOR_CMD_OPEN : DOOR_CMD_CLOSE) == DOOR_OK) {
            hap_char_update_val(w[i].hc, &w[i].val);
            s_last_target = (int)w[i].val.u;
            *w[i].status = HAP_STATUS_SUCCESS;
        } else {
            *w[i].status = HAP_STATUS_COMM_ERR;
            ret = HAP_FAIL;
        }
    }
    on_change();
    return ret;
}

static int output_write(hap_write_data_t w[], int count, void *serv_priv, void *write_priv)
{
    int ch = (int)(intptr_t)serv_priv;
    rc_settings_t s;
    settings_get(&s);
    int ret = HAP_SUCCESS;
    for (int i = 0; i < count; i++) {
        if (strcmp(hap_char_get_type_uuid(w[i].hc), HAP_CHAR_UUID_ON) != 0) {
            *w[i].status = HAP_STATUS_RES_ABSENT;
            ret = HAP_FAIL;
            continue;
        }
        bool on = w[i].val.b;
        esp_err_t e;
        if (s.relays.ch[ch].role == RC_ROLE_MOMENTARY) {
            e = on ? control_output_pulse(ch) : ESP_OK; /* turns itself off */
        } else {
            e = control_output_set(ch, on);
        }
        ESP_LOGI(TAG, "CH%d %s from Apple Home: %s", ch + 1, on ? "on" : "off", e == ESP_OK ? "ok" : "refused");
        if (e == ESP_OK) {
            hap_char_update_val(w[i].hc, &w[i].val);
            s_last_on[ch] = on;
            *w[i].status = HAP_STATUS_SUCCESS;
        } else {
            *w[i].status = HAP_STATUS_COMM_ERR;
            ret = HAP_FAIL;
        }
    }
    on_change();
    return ret;
}

static int identify(hap_acc_t *ha)
{
    ESP_LOGI(TAG, "identify from Apple Home");
    indicators_identify();
    return HAP_SUCCESS;
}

/* Bump the configuration number when the services or their names differ from last start. */
static void hap_event(hap_event_t event, void *data)
{
    if (event == HAP_EVENT_PAIRING_MODE_TIMED_OUT) {
        s_pairing_closed = true;
        ESP_LOGI(TAG, "pairing closed after 10 minutes; the web page's Apple Home tab reopens it");
    } else if (event == HAP_EVENT_CTRL_CONNECTED || event == HAP_EVENT_CTRL_DISCONNECTED) {
        /* Each Apple device (a home hub, a phone) holds its own encrypted session. */
        ESP_LOGI(TAG, "Apple Home controller %s %s (free memory %u KB)", data ? (const char *)data : "?",
                 event == HAP_EVENT_CTRL_CONNECTED ? "connected" : "disconnecting",
                 (unsigned)(esp_get_free_heap_size() / 1024));
    } else if (event == HAP_EVENT_PAIRING_STARTED) {
        ESP_LOGI(TAG, "Apple Home pairing started");
    }
}

static bool services_changed(const rc_settings_t *s)
{
    char sig[RC_EXPOSED_NAMES_LEN], old[RC_EXPOSED_NAMES_LEN] = "";
    settings_exposed_names(s, sig, sizeof(sig));
    nvs_handle_t h;
    if (nvs_open("rc_hk", NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    size_t len = sizeof(old);
    bool had = nvs_get_str(h, "sig", old, &len) == ESP_OK;
    bool changed = had && strcmp(old, sig) != 0;
    if (!had || changed) {
        nvs_set_str(h, "sig", sig);
        nvs_commit(h);
    }
    nvs_close(h);
    return changed;
}

esp_err_t homekit_bridge_start(void)
{
    rc_settings_t *s = malloc(sizeof(*s));
    if (!s) {
        return ESP_ERR_NO_MEM;
    }
    settings_get(s);
    const rc_identity_t *id = identity_get();
    bool door = settings_door_enabled(&s->relays);
    int outputs = 0;
    for (int i = 0; i < RC_CHANNELS; i++) {
        rc_role_t r = s->relays.ch[i].role;
        outputs += r == RC_ROLE_MOMENTARY || r == RC_ROLE_SWITCH || r == RC_ROLE_LIGHT;
    }
    if (!door && !outputs) {
        ESP_LOGW(TAG, "no door or outputs to show: HomeKit off");
        free(s);
        return ESP_ERR_NOT_SUPPORTED;
    }

    hap_cfg_t hc;
    hap_get_config(&hc);
    hc.unique_param = UNIQUE_NONE; /* the name already carries the MAC suffix by default */
    hap_set_config(&hc);
    if (hap_init(HAP_TRANSPORT_WIFI) != HAP_SUCCESS) {
        free(s);
        return ESP_FAIL;
    }

    static char name[RC_NAME_MAX + 1], serial[18], fw[32];
    strlcpy(name, s->name, sizeof(name));
    strlcpy(serial, id->mac_str, sizeof(serial));
    strlcpy(fw, esp_app_get_description()->version, sizeof(fw));
    char *dash = strchr(fw, '-'); /* HomeKit wants x.y.z */
    if (dash) {
        *dash = '\0';
    }
    hap_cid_t cid = door ? HAP_CID_GARAGE_DOOR_OPENER : HAP_CID_SWITCH;
    hap_acc_cfg_t cfg = {
        .name = name,
        .manufacturer = "RelayControl",
        .model = "ESP32-S3-Relay-6CH",
        .serial_num = serial,
        .fw_rev = fw,
        .hw_rev = NULL,
        .pv = "1.1.0",
        .identify_routine = identify,
        .cid = cid,
    };
    hap_acc_t *acc = hap_acc_create(&cfg);
    static uint8_t product_data[] = {'R', 'L', 'Y', 'C', 'T', 'R', 'L', '1'};
    hap_acc_add_product_data(acc, product_data, sizeof(product_data));
    hap_acc_add_wifi_transport_service(acc, 0);

    control_status_t c;
    control_get_status(&c);
    if (door) {
        hap_serv_t *sv = hap_serv_garage_door_opener_create(door_current(c.door_state),
                                                            c.door_target == DOOR_OPEN ? HK_OPEN : HK_CLOSED,
                                                            c.door_obstruction);
        hap_serv_add_char(sv, hap_char_name_create(name));
        hap_serv_mark_primary(sv);
        hap_serv_set_write_cb(sv, door_write);
        s_door_current = hap_serv_get_char_by_uuid(sv, HAP_CHAR_UUID_CURRENT_DOOR_STATE);
        s_door_target = hap_serv_get_char_by_uuid(sv, HAP_CHAR_UUID_TARGET_DOOR_STATE);
        s_door_obstruction = hap_serv_get_char_by_uuid(sv, HAP_CHAR_UUID_OBSTRUCTION_DETECTED);
        hap_acc_add_serv(acc, sv);
    }
    for (int i = 0; i < RC_CHANNELS; i++) {
        rc_role_t r = s->relays.ch[i].role;
        s_last_on[i] = -1;
        if (r != RC_ROLE_MOMENTARY && r != RC_ROLE_SWITCH && r != RC_ROLE_LIGHT) {
            continue;
        }
        bool on = i < c.relay_count && c.relay_on[i];
        hap_serv_t *sv = r == RC_ROLE_LIGHT ? hap_serv_lightbulb_create(on) : hap_serv_switch_create(on);
        /* the SDK copies the string */
        hap_serv_add_char(sv, hap_char_name_create(s->relays.ch[i].name[0] ? s->relays.ch[i].name : "Relay"));
        hap_serv_set_priv(sv, (void *)(intptr_t)i);
        hap_serv_set_write_cb(sv, output_write);
        if (!door && i == 0) {
            hap_serv_mark_primary(sv);
        }
        s_on[i] = hap_serv_get_char_by_uuid(sv, HAP_CHAR_UUID_ON);
        hap_acc_add_serv(acc, sv);
    }
    hap_add_accessory(acc);

    /* Per-device code from identity.h, never the SDK's default. */
    hap_set_setup_code((char *)id->hap_setup_code);
    hap_set_setup_id((char *)id->hap_setup_id);
    char *uri = esp_hap_get_setup_payload((char *)id->hap_setup_code, (char *)id->hap_setup_id, false, cid);
    if (uri) {
        strlcpy(s_setup_uri, uri, sizeof(s_setup_uri));
        free(uri);
    }

    bool changed = services_changed(s);
    free(s);
    hap_register_event_handler(hap_event);
    if (hap_start() != HAP_SUCCESS) {
        ESP_LOGE(TAG, "HAP didn't start");
        return ESP_FAIL;
    }
    if (changed) {
        ESP_LOGI(TAG, "services changed: new configuration number");
        hap_update_config_number();
    }
    s_running = true;
    control_add_listener(on_change);
    on_change();
    ESP_LOGI(TAG, "HomeKit running: %d paired controller(s), setup code %s", hap_get_paired_controller_count(),
             id->hap_setup_code);
    return ESP_OK;
}

void homekit_bridge_info(homekit_info_t *out)
{
    memset(out, 0, sizeof(*out));
    out->running = s_running;
    if (!s_running) {
        return;
    }
    out->controllers = hap_get_paired_controller_count();
    out->paired = out->controllers > 0;
    strlcpy(out->setup_code, identity_get()->hap_setup_code, sizeof(out->setup_code));
    strlcpy(out->setup_uri, s_setup_uri, sizeof(out->setup_uri));
}

void homekit_bridge_open_pairing(void)
{
    /* Unpaired, HAP has nothing else to announce, so re-announcing from the web
     * server's task doesn't race the HAP task. */
    if (s_running && s_pairing_closed && hap_get_paired_controller_count() == 0) {
        s_pairing_closed = false;
        hap_pair_setup_re_enable();
        ESP_LOGI(TAG, "pairing reopened for 10 minutes");
    }
}

void homekit_bridge_reset_pairings(void)
{
    if (s_running) {
        hap_reset_pairings();
    }
}
