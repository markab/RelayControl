/* docs/API.md, everything behind a login. Same replies and messages as sim/src/web.js. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "control.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "homekit_bridge.h"
#include "identity.h"
#include "indicators.h"
#include "matter_bridge.h"
#include "net.h"
#include "updater.h"
#include "web_internal.h"

static const char *TAG = "web";

#define CHUNK 4096

static const char *str_item(const cJSON *o, const char *k)
{
    return cJSON_GetStringValue(cJSON_GetObjectItem(o, k));
}

/* ---------- status and control ---------- */

/* One reed switch in the door status: null when it isn't fitted. */
static void add_sensor(cJSON *door, const char *key, bool fitted, bool contact)
{
    if (fitted) {
        cJSON_AddBoolToObject(door, key, contact);
    } else {
        cJSON_AddNullToObject(door, key);
    }
}

cJSON *api_status(web_req_t *r)
{
    rc_settings_t *s = malloc(sizeof(*s));
    if (!s) {
        return web_fail(r, 500, "Out of memory");
    }
    settings_get(s);
    net_status_t n;
    net_get_status(&n);
    control_status_t c;
    control_get_status(&c);
    homekit_info_t hk;
    homekit_bridge_info(&hk);
    matter_info_t *mt = malloc(sizeof(*mt));
    if (mt) {
        matter_bridge_info(mt);
    }

    cJSON *o = cJSON_CreateObject();
    cJSON *d = cJSON_AddObjectToObject(o, "device");
    cJSON_AddStringToObject(d, "name", s->name);
    cJSON_AddStringToObject(d, "hostname", s->hostname);
    cJSON_AddStringToObject(d, "ip", n.connected ? n.ip : n.ap_active ? "192.168.4.1" : "");
    cJSON_AddStringToObject(d, "mac", identity_get()->mac_str);
    cJSON_AddStringToObject(d, "version", esp_app_get_description()->version);
    cJSON_AddNumberToObject(d, "uptime_s", (double)(esp_timer_get_time() / 1000000));
    if (n.connected) {
        cJSON_AddNumberToObject(d, "rssi", n.rssi);
    } else {
        cJSON_AddNullToObject(d, "rssi");
    }
    cJSON_AddNumberToObject(d, "free_heap", esp_get_free_heap_size());
    cJSON_AddBoolToObject(d, "simulated", false);

    cJSON *door = cJSON_AddObjectToObject(o, "door");
    cJSON_AddBoolToObject(door, "enabled", c.door_enabled);
    cJSON_AddStringToObject(door, "state", door_state_str(c.door_state));
    cJSON_AddStringToObject(door, "target", door_state_str(c.door_target));
    cJSON_AddNumberToObject(door, "position", c.door_position);
    cJSON_AddBoolToObject(door, "obstruction", c.door_obstruction);
    cJSON_AddBoolToObject(door, "sensors", c.door_sensors);
    add_sensor(door, "closed_sensor_contact", c.door_closed_sensor_fitted, c.door_closed_sensor_contact);
    add_sensor(door, "open_sensor_contact", c.door_open_sensor_fitted, c.door_open_sensor_contact);
    settings_door_travel_to_json(door, &s->relays.door);

    cJSON *rl = cJSON_AddArrayToObject(o, "relays");
    for (int i = 0; i < RC_CHANNELS && i < c.relay_count; i++) {
        cJSON *x = cJSON_CreateObject();
        cJSON_AddNumberToObject(x, "ch", i + 1);
        cJSON_AddStringToObject(x, "role", settings_role_str(s->relays.ch[i].role));
        cJSON_AddStringToObject(x, "name", s->relays.ch[i].name);
        cJSON_AddBoolToObject(x, "on", c.relay_on[i]);
        cJSON_AddItemToArray(rl, x);
    }
    cJSON_AddBoolToObject(cJSON_AddObjectToObject(o, "homekit"), "paired", hk.paired);
    cJSON_AddBoolToObject(cJSON_AddObjectToObject(o, "matter"), "commissioned", mt && mt->commissioned);
    free(mt);
    free(s);
    return o;
}

/* What a remote may see: the door, and enough to label and check it. */
cJSON *api_remote_status(web_req_t *r)
{
    rc_settings_t *s = malloc(sizeof(*s));
    if (!s) {
        return web_fail(r, 500, "Out of memory");
    }
    settings_get(s);
    control_status_t c;
    control_get_status(&c);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", s->name);
    cJSON_AddStringToObject(o, "version", esp_app_get_description()->version);
    cJSON *door = cJSON_AddObjectToObject(o, "door");
    cJSON_AddBoolToObject(door, "enabled", c.door_enabled);
    cJSON_AddStringToObject(door, "state", door_state_str(c.door_state));
    cJSON_AddStringToObject(door, "target", door_state_str(c.door_target));
    cJSON_AddNumberToObject(door, "position", c.door_position);
    cJSON_AddBoolToObject(door, "obstruction", c.door_obstruction);
    cJSON_AddBoolToObject(door, "sensors", c.door_sensors);
    add_sensor(door, "closed_sensor_contact", c.door_closed_sensor_fitted, c.door_closed_sensor_contact);
    add_sensor(door, "open_sensor_contact", c.door_open_sensor_fitted, c.door_open_sensor_contact);
    settings_door_travel_to_json(door, &s->relays.door);
    free(s);
    return o;
}

static cJSON *door_command(web_req_t *r, const char *from);

cJSON *api_remote_door(web_req_t *r)
{
    char from[16 + WEB_REMOTE_NAME_MAX];
    snprintf(from, sizeof(from), "remote \"%s\"", web_remote_name(r->remote));
    return door_command(r, from);
}

cJSON *api_door(web_req_t *r)
{
    return door_command(r, "the web page");
}

static cJSON *door_command(web_req_t *r, const char *from)
{
    control_status_t c;
    control_get_status(&c);
    if (!c.door_enabled) {
        return web_fail(r, 409, "No relays are assigned to a garage door");
    }
    const char *cmd = str_item(r->body, "cmd");
    door_cmd_t dc;
    if (cmd && strcmp(cmd, "open") == 0) {
        dc = DOOR_CMD_OPEN;
    } else if (cmd && strcmp(cmd, "close") == 0) {
        dc = DOOR_CMD_CLOSE;
    } else if (cmd && strcmp(cmd, "stop") == 0) {
        dc = DOOR_CMD_STOP;
    } else {
        return web_fail(r, 400, "cmd must be open, close or stop");
    }
    ESP_LOGI(TAG, "door %s from %s", cmd, from);
    switch (control_door(dc)) {
    case DOOR_OK:
        return cJSON_CreateObject();
    case DOOR_ERR_PULSE:
        return web_fail(r, 409, "The relay refused (interlock or dead time). Try again in a moment.");
    default:
        return web_fail(r, 409, "Not possible right now");
    }
}

cJSON *api_relay(web_req_t *r)
{
    const cJSON *ch = cJSON_GetObjectItem(r->body, "ch");
    const cJSON *ms = cJSON_GetObjectItem(r->body, "ms");
    const char *action = str_item(r->body, "action");
    int n = cJSON_IsNumber(ch) ? ch->valueint : 0;
    int len = cJSON_IsNumber(ms) ? ms->valueint : -1;
    char err[WEB_ERR_LEN];
    esp_err_t e = control_relay_test(n, action ? action : "", len, err, sizeof(err));
    if (e == ESP_OK) {
        return cJSON_CreateObject();
    }
    return web_fail(r, e == ESP_ERR_INVALID_ARG ? 400 : 409, "%s", err);
}

cJSON *api_identify(web_req_t *r)
{
    ESP_LOGI(TAG, "identify from the web page");
    indicators_identify();
    return cJSON_CreateObject();
}

/* ---------- relay roles ---------- */

cJSON *api_relays_get(web_req_t *r)
{
    rc_settings_t *s = malloc(sizeof(*s));
    if (!s) {
        return web_fail(r, 500, "Out of memory");
    }
    settings_get(s);
    cJSON *o = settings_relays_to_json(&s->relays);
    free(s);
    cJSON *opts = cJSON_AddArrayToObject(o, "sensor_gpio_options");
    for (size_t i = 0; i < RC_SENSOR_GPIO_OPTION_COUNT; i++) {
        cJSON_AddItemToArray(opts, cJSON_CreateNumber(RC_SENSOR_GPIO_OPTIONS[i]));
    }
    return o;
}

cJSON *api_relays_set(web_req_t *r)
{
    rc_settings_t *s = malloc(sizeof(*s));
    if (!s) {
        return web_fail(r, 500, "Out of memory");
    }
    settings_get(s);
    rc_relays_t next;
    char err[WEB_ERR_LEN];
    cJSON *res = NULL;
    if (!settings_relays_from_json(r->body, &next, err, sizeof(err))) {
        web_fail(r, 400, "%s", err);
    } else {
        char before[64], after[64];
        settings_exposed_signature(&s->relays, before, sizeof(before));
        settings_exposed_signature(&next, after, sizeof(after));
        bool repair = strcmp(before, after) != 0;
        char *names = malloc(2 * RC_EXPOSED_NAMES_LEN);
        bool renamed = false;
        if (names) {
            settings_exposed_names(s, names, RC_EXPOSED_NAMES_LEN);
            s->relays = next;
            settings_exposed_names(s, names + RC_EXPOSED_NAMES_LEN, RC_EXPOSED_NAMES_LEN);
            renamed = strcmp(names, names + RC_EXPOSED_NAMES_LEN) != 0;
            free(names);
        }
        s->relays = next;
        if (settings_set(s) != ESP_OK) {
            web_fail(r, 500, "Couldn't save");
        } else {
            control_status_t c;
            control_get_status(&c);
            control_apply(&s->relays, c.door_state);
            ESP_LOGI(TAG, "relay roles saved");
            res = cJSON_CreateObject();
            cJSON_AddBoolToObject(res, "repair_hint", repair);
            if (repair || renamed) {
                /* Apple Home and Matter are built from the roles and names at start-up. */
                ESP_LOGW(TAG, "the exposed devices %s: restarting", repair ? "changed" : "were renamed");
                cJSON_AddBoolToObject(res, "reboot", true);
                r->restart = true;
            }
        }
    }
    free(s);
    return res;
}

/* ---------- Wi-Fi and device ---------- */

cJSON *api_wifi_get(web_req_t *r)
{
    rc_settings_t s;
    settings_get(&s);
    net_status_t n;
    net_get_status(&n);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "ssid", n.ssid);
    cJSON_AddBoolToObject(o, "connected", n.connected);
    cJSON_AddStringToObject(o, "ip", n.ip);
    if (n.connected) {
        cJSON_AddNumberToObject(o, "rssi", n.rssi);
    } else {
        cJSON_AddNullToObject(o, "rssi");
    }
    if (n.error[0]) {
        cJSON_AddStringToObject(o, "error", n.error);
    } else {
        cJSON_AddNullToObject(o, "error");
    }
    cJSON_AddStringToObject(o, "hostname", s.hostname);
    cJSON_AddStringToObject(o, "name", s.name);
    return o;
}

cJSON *api_wifi_scan(web_req_t *r)
{
    net_ap_t *aps = calloc(20, sizeof(*aps));
    if (!aps) {
        return web_fail(r, 500, "Out of memory");
    }
    int n = net_scan(aps, 20);
    if (n < 0) {
        free(aps);
        return web_fail(r, 409, "The Wi\u2011Fi radio is busy. Try again in a moment.");
    }
    cJSON *o = cJSON_CreateObject();
    cJSON *list = cJSON_AddArrayToObject(o, "networks");
    for (int i = 0; i < n; i++) {
        cJSON *x = cJSON_CreateObject();
        cJSON_AddStringToObject(x, "ssid", aps[i].ssid);
        cJSON_AddNumberToObject(x, "rssi", aps[i].rssi);
        cJSON_AddBoolToObject(x, "secure", aps[i].secure);
        cJSON_AddItemToArray(list, x);
    }
    free(aps);
    return o;
}

static char s_new_ssid[33], s_new_pass[64];
static bool s_new_has_pass;

static void apply_wifi_task(void *arg)
{
    (void)arg;
    net_set_wifi(s_new_ssid, s_new_has_pass ? s_new_pass : NULL);
    memset(s_new_pass, 0, sizeof(s_new_pass));
    vTaskDelete(NULL);
}

/* Runs on the esp_timer task, which also ends relay pulses: hand the save, which can
 * wait seconds for the radio, to a task of its own. */
static void apply_wifi(void)
{
    if (xTaskCreate(apply_wifi_task, "wifi_set", 4096, NULL, 5, NULL) != pdPASS) {
        memset(s_new_pass, 0, sizeof(s_new_pass));
    }
}

static void trim(char *s)
{
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) {
        s[--n] = '\0';
    }
    size_t i = 0;
    while (s[i] && isspace((unsigned char)s[i])) {
        i++;
    }
    memmove(s, s + i, n - i + 1);
}

cJSON *api_wifi_set(web_req_t *r)
{
    const char *ssid = str_item(r->body, "ssid");
    const cJSON *pw = cJSON_GetObjectItem(r->body, "password");
    /* Not trimmed: a network's name can start or end with a space, and joining needs
     * every byte. */
    char buf[40] = "";
    if (ssid && strlen(ssid) < sizeof(buf)) {
        strlcpy(buf, ssid, sizeof(buf));
    }
    if (!buf[0] || strlen(buf) > 32) {
        return web_fail(r, 400, "Network name must be 1 to 32 bytes");
    }
    if (pw && (!cJSON_IsString(pw) || strlen(pw->valuestring) < 8 || strlen(pw->valuestring) > 63)) {
        return web_fail(r, 400, "Wi‑Fi passwords are 8 to 63 characters");
    }
    strlcpy(s_new_ssid, buf, sizeof(s_new_ssid));
    s_new_has_pass = pw != NULL;
    strlcpy(s_new_pass, pw ? pw->valuestring : "", sizeof(s_new_pass));
    r->after = apply_wifi; /* after the reply: this page may be on the network being left */
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "reconnecting", true);
    return o;
}

cJSON *api_device(web_req_t *r)
{
    rc_settings_t *s = malloc(sizeof(*s));
    if (!s) {
        return web_fail(r, 500, "Out of memory");
    }
    settings_get(s);
    const cJSON *name = cJSON_GetObjectItem(r->body, "name");
    const cJSON *host = cJSON_GetObjectItem(r->body, "hostname");
    cJSON *res = NULL;
    char nbuf[64] = "";
    if (cJSON_IsString(name) && strlen(name->valuestring) < sizeof(nbuf)) {
        strlcpy(nbuf, name->valuestring, sizeof(nbuf));
        trim(nbuf);
    }
    if (name && (!nbuf[0] || strlen(nbuf) > RC_NAME_MAX)) {
        web_fail(r, 400, "Name must be 1 to 32 characters");
    } else if (host && (!cJSON_IsString(host) || !settings_valid_hostname(host->valuestring))) {
        web_fail(r, 400, "Hostname: 1 to 32 of a-z, 0-9 and -, not starting or ending with -");
    } else {
        if (name) {
            strlcpy(s->name, nbuf, sizeof(s->name));
        }
        if (host) {
            strlcpy(s->hostname, host->valuestring, sizeof(s->hostname));
        }
        if (settings_set(s) != ESP_OK) {
            web_fail(r, 500, "Couldn't save");
        } else {
            if (name || host) {
                net_set_hostname(s->hostname, s->name);
                ESP_LOGI(TAG, "device name \"%s\", hostname %s.local", s->name, s->hostname);
            }
            res = cJSON_CreateObject();
        }
    }
    free(s);
    return res;
}

/* ---------- Apple Home and Matter ---------- */

cJSON *api_pairing(web_req_t *r)
{
    rc_settings_t s;
    settings_get(&s);
    cJSON *o = cJSON_CreateObject();

    /* Showing the Apple Home tab reopens HomeKit pairing if its 10 minutes ran out. */
    homekit_bridge_open_pairing();
    homekit_info_t hk;
    homekit_bridge_info(&hk);
    if (hk.running) {
        cJSON *h = cJSON_AddObjectToObject(o, "homekit");
        cJSON_AddStringToObject(h, "setup_code", hk.setup_code);
        cJSON_AddStringToObject(h, "setup_uri", hk.setup_uri);
        cJSON *qr = web_qr_matrix(hk.setup_uri);
        cJSON_AddItemToObject(h, "qr", qr ? qr : cJSON_CreateNull());
        cJSON_AddBoolToObject(h, "paired", hk.paired);
        cJSON_AddNumberToObject(h, "controllers", hk.controllers);
    } else {
        cJSON_AddNullToObject(o, "homekit");
    }

    matter_info_t *mt = malloc(sizeof(*mt));
    if (mt) {
        matter_bridge_info(mt);
    }
    if (mt && mt->running) {
        cJSON *m = cJSON_AddObjectToObject(o, "matter");
        cJSON_AddStringToObject(m, "manual_code", mt->manual_code);
        cJSON_AddStringToObject(m, "qr_payload", mt->qr_payload);
        cJSON *qr = web_qr_matrix(mt->qr_payload);
        cJSON_AddItemToObject(m, "qr", qr ? qr : cJSON_CreateNull());
        cJSON_AddBoolToObject(m, "commissioned", mt->commissioned);
        cJSON_AddBoolToObject(m, "window_open", mt->window_open);
        cJSON *fl = cJSON_AddArrayToObject(m, "fabrics");
        for (int i = 0; i < mt->fabric_count; i++) {
            cJSON *f = cJSON_CreateObject();
            cJSON_AddNumberToObject(f, "index", mt->fabrics[i].index);
            cJSON_AddStringToObject(f, "label", mt->fabrics[i].label);
            cJSON_AddNumberToObject(f, "vendor_id", mt->fabrics[i].vendor_id);
            cJSON_AddItemToArray(fl, f);
        }
        cJSON_AddBoolToObject(m, "allow_open", s.matter_allow_open);
        cJSON_AddStringToObject(m, "type", s.matter_type == RC_MATTER_CLOSURE ? "closure" : "window");
    } else {
        cJSON_AddNullToObject(o, "matter");
    }
    free(mt);
    return o;
}

cJSON *api_homekit_reset(web_req_t *r)
{
    homekit_info_t hk;
    homekit_bridge_info(&hk);
    if (!hk.running) {
        return web_fail(r, 409, "HomeKit isn't running on this controller");
    }
    ESP_LOGW(TAG, "HomeKit pairing reset from the web page");
    homekit_bridge_reset_pairings(); /* HAP restarts the controller a second later */
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "reboot", true);
    return o;
}

cJSON *api_matter_set(web_req_t *r)
{
    rc_settings_t *s = malloc(sizeof(*s));
    if (!s) {
        return web_fail(r, 500, "Out of memory");
    }
    settings_get(s);
    const cJSON *allow = cJSON_GetObjectItem(r->body, "allow_open");
    const cJSON *type = cJSON_GetObjectItem(r->body, "type");
    cJSON *res = NULL;
    rc_matter_type_t t = s->matter_type;
    if (type) {
        const char *ts = cJSON_GetStringValue(type);
        t = ts && strcmp(ts, "window") == 0 ? RC_MATTER_WINDOW
          : ts && strcmp(ts, "closure") == 0 ? RC_MATTER_CLOSURE
          : (rc_matter_type_t)-1;
    }
    if (allow && !cJSON_IsBool(allow)) {
        web_fail(r, 400, "allow_open must be true or false");
    } else if ((int)t < 0) {
        web_fail(r, 400, "type must be window or closure");
    } else {
        bool restart_required = t != s->matter_type;
        if (allow) {
            s->matter_allow_open = cJSON_IsTrue(allow);
        }
        s->matter_type = t;
        if (settings_set(s) != ESP_OK) {
            web_fail(r, 500, "Couldn't save");
        } else {
            matter_bridge_set_allow_open(s->matter_allow_open);
            ESP_LOGI(TAG, "Matter allow open=%d type=%s", s->matter_allow_open,
                     t == RC_MATTER_CLOSURE ? "closure" : "window");
            res = cJSON_CreateObject();
            cJSON_AddBoolToObject(res, "restart_required", restart_required);
        }
    }
    free(s);
    return res;
}

cJSON *api_matter_window(web_req_t *r)
{
    esp_err_t e = matter_bridge_open_window();
    if (e != ESP_OK) {
        return web_fail(r, 409, "Couldn't open a pairing window (%s)", esp_err_to_name(e));
    }
    ESP_LOGI(TAG, "Matter pairing window opened for 15 minutes");
    return cJSON_CreateObject();
}

cJSON *api_matter_remove(web_req_t *r)
{
    const cJSON *idx = cJSON_GetObjectItem(r->body, "fabric_index");
    if (!cJSON_IsNumber(idx)) {
        return web_fail(r, 404, "No such paired app");
    }
    bool restarting;
    esp_err_t e = matter_bridge_remove_fabric(idx->valueint, &restarting);
    if (e == ESP_ERR_NOT_FOUND) {
        return web_fail(r, 404, "No such paired app");
    }
    if (e != ESP_OK) {
        return web_fail(r, 409, "Couldn't remove it (%s)", esp_err_to_name(e));
    }
    ESP_LOGI(TAG, "removed Matter fabric %d", idx->valueint);
    cJSON *res = cJSON_CreateObject();
    cJSON_AddBoolToObject(res, "reboot", restarting);
    return res;
}

/* ---------- firmware ---------- */

cJSON *api_firmware_get(web_req_t *r)
{
    const esp_app_desc_t *d = esp_app_get_description();
    const esp_partition_t *p = esp_ota_get_running_partition();
    char date[40];
    snprintf(date, sizeof(date), "%s %s", d->date, d->time);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "version", d->version);
    cJSON_AddStringToObject(o, "project", d->project_name);
    cJSON_AddStringToObject(o, "build_date", date);
    cJSON_AddStringToObject(o, "idf", d->idf_ver);
    cJSON_AddStringToObject(o, "partition", p ? p->label : "?");
    cJSON_AddNumberToObject(o, "max_size", updater_max_size());
    return o;
}

static bool is_octet_stream(httpd_req_t *req)
{
    char v[64] = "";
    httpd_req_get_hdr_value_str(req, "Content-Type", v, sizeof(v));
    return strncasecmp(v, "application/octet-stream", 24) == 0 && (v[24] == '\0' || v[24] == ';');
}

cJSON *api_firmware_upload(web_req_t *r)
{
    httpd_req_t *req = r->req;
    if (!is_octet_stream(req)) {
        return web_fail(r, 400, "Send the image as application/octet-stream");
    }
    char err[UPDATER_ERR_LEN];
    updater_t *u = NULL;
    int st = updater_begin(&u, req->content_len, err);
    if (st != 200) {
        return web_fail(r, st, "%s", err);
    }
    char *buf = malloc(CHUNK);
    if (!buf) {
        updater_abort(u);
        return web_fail(r, 500, "Out of memory");
    }
    size_t left = req->content_len;
    int timeouts = 0;
    while (left > 0 && st == 200) {
        int n = httpd_req_recv(req, buf, left < CHUNK ? left : CHUNK);
        if (n == HTTPD_SOCK_ERR_TIMEOUT && ++timeouts < 3) {
            continue;
        }
        if (n <= 0) {
            st = 400;
            snprintf(err, sizeof(err), "The upload was cut off. Nothing was installed.");
            break;
        }
        timeouts = 0;
        left -= n;
        st = updater_write(u, buf, n, err);
    }
    free(buf);
    if (st != 200) {
        updater_abort(u);
        return web_fail(r, st, "%s", err);
    }
    char version[32];
    st = updater_finish(u, version, sizeof(version), err);
    if (st != 200) {
        return web_fail(r, st, "%s", err);
    }
    r->restart = true;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "version", version);
    cJSON_AddBoolToObject(o, "reboot", true);
    return o;
}

cJSON *api_update_check(web_req_t *r)
{
    updater_check_t *c = malloc(sizeof(*c));
    if (!c) {
        return web_fail(r, 500, "Out of memory");
    }
    char err[UPDATER_ERR_LEN];
    int st = updater_check(c, err);
    cJSON *o = NULL;
    if (st != 200) {
        web_fail(r, st, "%s", err);
    } else {
        o = cJSON_CreateObject();
        cJSON_AddBoolToObject(o, "configured", c->configured);
        if (c->configured) {
            cJSON_AddStringToObject(o, "current", c->current);
            cJSON_AddStringToObject(o, "latest", c->latest);
            cJSON_AddBoolToObject(o, "available", c->available);
            cJSON_AddNumberToObject(o, "size", c->size);
            if (c->notes_url[0]) {
                cJSON_AddStringToObject(o, "notes_url", c->notes_url);
            } else {
                cJSON_AddNullToObject(o, "notes_url");
            }
        }
    }
    free(c);
    return o;
}

/* After the new image is set to boot: time for the page to see "installed" first. */
static void update_installed(void)
{
    web_restart_soon(false, 3000);
}

cJSON *api_update_install(web_req_t *r)
{
    const char *v = str_item(r->body, "version");
    if (!v) {
        return web_fail(r, 400, "Say which version to install");
    }
    char err[UPDATER_ERR_LEN];
    ESP_LOGI(TAG, "installing update %s from the web page", v);
    int st = updater_install_start(v, update_installed, err);
    if (st != 202) {
        return web_fail(r, st, "%s", err);
    }
    r->status = 202;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "installing", true);
    cJSON_AddStringToObject(o, "version", v);
    return o;
}

cJSON *api_update_status(web_req_t *r)
{
    static const char *const STATES[] = {"idle", "installing", "installed", "failed"};
    updater_progress_t *p = malloc(sizeof(*p));
    if (!p) {
        return web_fail(r, 500, "Out of memory");
    }
    updater_install_progress(p);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "state", STATES[p->state]);
    if (p->state != UPDATER_IDLE) {
        cJSON_AddStringToObject(o, "version", p->version);
        cJSON_AddNumberToObject(o, "received", p->received);
        cJSON_AddNumberToObject(o, "total", p->total);
    }
    if (p->state == UPDATER_INSTALLED) {
        cJSON_AddBoolToObject(o, "reboot", true);
    }
    if (p->state == UPDATER_FAILED) {
        cJSON_AddNumberToObject(o, "status", p->status);
        cJSON_AddStringToObject(o, "error", p->err);
    }
    free(p);
    return o;
}

cJSON *api_reboot(web_req_t *r)
{
    ESP_LOGI(TAG, "restart from the web page");
    r->restart = true;
    return cJSON_CreateObject();
}

cJSON *api_factory_reset(web_req_t *r)
{
    const char *c = str_item(r->body, "confirm");
    if (!c || strcmp(c, "factory reset") != 0) {
        return web_fail(r, 400, "Confirm with “factory reset”");
    }
    ESP_LOGW(TAG, "FACTORY RESET from the web page");
    r->restart = true;
    r->factory_reset = true;
    return cJSON_CreateObject();
}
