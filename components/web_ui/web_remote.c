/* Remote access keys: docs/API.md "Remotes", the same rules as the simulator's
 * sim/src/remotes.js.
 *
 * A remote (a wall panel, say) must not hold the admin password. An admin creates a key
 * for it on the Security tab; the key reaches only /api/remote/status and
 * /api/remote/door, and can be removed on its own.
 *
 * The page isn't served over HTTPS, so the key's secret never crosses the network:
 * each request carries an HMAC-SHA256 over a nonce, a sequence number, the method, the
 * path and the body. The nonce is new at every start-up and the sequence number must
 * rise, so a captured request can't be sent again, before or after a restart.
 *
 * The secrets are kept as they are (an HMAC needs them), in NVS with the settings. A
 * factory reset removes them. Only the web server task calls these, so no lock. */
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "nvs.h"
#include "psa/crypto.h"
#include "web_internal.h"

static const char *TAG = "web";

#define NVS_NS "rc" /* the settings' namespace: erased with them */
#define NVS_KEY "remotes"
#define STORE_VERSION 1
#define SECRET_LEN 32

typedef struct {
    char id[9]; /* 8 hex characters; empty: unused */
    char name[WEB_REMOTE_NAME_MAX + 1];
    uint8_t secret[SECRET_LEN];
} remote_key_t;

typedef struct {
    uint8_t version;
    remote_key_t keys[WEB_REMOTE_MAX];
} store_t;

static store_t s_store;
static uint32_t s_seq[WEB_REMOTE_MAX]; /* the last sequence number accepted, since start-up */
static char s_nonce[33];               /* new at every start-up */

static void hex(const uint8_t *in, size_t n, char *out)
{
    for (size_t i = 0; i < n; i++) {
        sprintf(out + 2 * i, "%02x", in[i]);
    }
}

static bool unhex(const char *in, uint8_t *out, size_t n)
{
    if (strlen(in) != 2 * n) {
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        unsigned v;
        char b[3] = {in[2 * i], in[2 * i + 1], '\0'};
        if (strspn(b, "0123456789abcdefABCDEF") != 2 || sscanf(b, "%2x", &v) != 1) {
            return false;
        }
        out[i] = (uint8_t)v;
    }
    return true;
}

static esp_err_t save(void)
{
    nvs_handle_t h;
    esp_err_t e = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (e != ESP_OK) {
        return e;
    }
    e = nvs_set_blob(h, NVS_KEY, &s_store, sizeof(s_store));
    if (e == ESP_OK) {
        e = nvs_commit(h);
    }
    nvs_close(h);
    return e;
}

void web_remote_init(void)
{
    uint8_t n[16];
    esp_fill_random(n, sizeof(n));
    hex(n, sizeof(n), s_nonce);

    memset(&s_store, 0, sizeof(s_store));
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(s_store);
        if (nvs_get_blob(h, NVS_KEY, &s_store, &len) != ESP_OK || len != sizeof(s_store) ||
            s_store.version != STORE_VERSION) {
            memset(&s_store, 0, sizeof(s_store));
        }
        nvs_close(h);
    }
    s_store.version = STORE_VERSION;
    for (int i = 0; i < WEB_REMOTE_MAX; i++) { /* stored strings: make sure they end */
        s_store.keys[i].id[sizeof(s_store.keys[i].id) - 1] = '\0';
        s_store.keys[i].name[WEB_REMOTE_NAME_MAX] = '\0';
    }
}

static int find(const char *id)
{
    if (!id || strlen(id) != 8) {
        return -1;
    }
    for (int i = 0; i < WEB_REMOTE_MAX; i++) {
        if (s_store.keys[i].id[0] && strcmp(s_store.keys[i].id, id) == 0) {
            return i;
        }
    }
    return -1;
}

const char *web_remote_name(int slot)
{
    return slot >= 0 && slot < WEB_REMOTE_MAX ? s_store.keys[slot].name : "";
}

/* ---------- signed requests ---------- */

/* HMAC-SHA256(secret, nonce \n seq \n METHOD \n path \n body), compared in constant time. */
static bool signature_ok(const remote_key_t *k, const char *seq, const char *method, const char *path,
                         const char *body, size_t body_len, const uint8_t sig[32])
{
    psa_key_attributes_t attr = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&attr, PSA_KEY_TYPE_HMAC);
    psa_set_key_algorithm(&attr, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    psa_set_key_usage_flags(&attr, PSA_KEY_USAGE_VERIFY_MESSAGE);
    psa_key_id_t key = 0;
    if (psa_import_key(&attr, k->secret, SECRET_LEN, &key) != PSA_SUCCESS) {
        ESP_LOGE(TAG, "remote key: HMAC isn't available");
        return false;
    }
    psa_mac_operation_t op = PSA_MAC_OPERATION_INIT;
    const struct {
        const char *p;
        size_t n;
    } parts[] = {{s_nonce, 32}, {"\n", 1}, {seq, strlen(seq)}, {"\n", 1}, {method, strlen(method)},
                 {"\n", 1},     {path, strlen(path)}, {"\n", 1}, {body, body_len}};
    psa_status_t st = psa_mac_verify_setup(&op, key, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    for (size_t i = 0; st == PSA_SUCCESS && i < sizeof(parts) / sizeof(parts[0]); i++) {
        if (parts[i].n) {
            st = psa_mac_update(&op, (const uint8_t *)parts[i].p, parts[i].n);
        }
    }
    if (st == PSA_SUCCESS) {
        st = psa_mac_verify_finish(&op, sig, 32);
    } else {
        psa_mac_abort(&op);
    }
    psa_destroy_key(key);
    return st == PSA_SUCCESS;
}

int web_remote_verify(httpd_req_t *req, const char *path, const char *body, size_t body_len)
{
    char id[12] = "", seq_s[12] = "", sig_s[68] = "";
    uint8_t sig[32];
    if (httpd_req_get_hdr_value_str(req, "X-RC-Key", id, sizeof(id)) != ESP_OK ||
        httpd_req_get_hdr_value_str(req, "X-RC-Seq", seq_s, sizeof(seq_s)) != ESP_OK ||
        httpd_req_get_hdr_value_str(req, "X-RC-Sig", sig_s, sizeof(sig_s)) != ESP_OK) {
        return -1;
    }
    int slot = find(id);
    /* Digits only, no sign or leading zero: the signed text is exactly what was sent. */
    size_t digits = strspn(seq_s, "0123456789");
    if (slot < 0 || digits == 0 || digits > 10 || seq_s[digits] != '\0' || seq_s[0] == '0' ||
        !unhex(sig_s, sig, sizeof(sig))) {
        return -1;
    }
    unsigned long long seq = strtoull(seq_s, NULL, 10);
    if (seq > UINT32_MAX || seq <= s_seq[slot]) {
        return -1; /* seen already, or older: a repeat */
    }
    const char *method = req->method == HTTP_POST ? "POST" : "GET";
    if (!signature_ok(&s_store.keys[slot], seq_s, method, path, body ? body : "", body_len, sig)) {
        return -1;
    }
    s_seq[slot] = (uint32_t)seq; /* only once the signature is good, so a forgery can't use numbers up */
    return slot;
}

/* ---------- for remotes ---------- */

/* Open: tells a remote where to start signing from. Neither value is a secret. */
cJSON *api_remote_hello(web_req_t *r)
{
    int slot = find(cJSON_GetStringValue(cJSON_GetObjectItem(r->body, "key")));
    if (slot < 0) {
        return web_fail(r, 401, "Unknown remote key");
    }
    rc_settings_t *s = malloc(sizeof(*s));
    if (!s) {
        return web_fail(r, 500, "Out of memory");
    }
    settings_get(s);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "nonce", s_nonce);
    cJSON_AddNumberToObject(o, "seq", s_seq[slot]);
    cJSON_AddStringToObject(o, "name", s->name);
    free(s);
    return o;
}

/* ---------- for the admin (Security tab) ---------- */

cJSON *api_remotes_get(web_req_t *r)
{
    cJSON *o = cJSON_CreateObject();
    cJSON *a = cJSON_AddArrayToObject(o, "remotes");
    for (int i = 0; i < WEB_REMOTE_MAX; i++) {
        if (s_store.keys[i].id[0]) {
            cJSON *x = cJSON_CreateObject();
            cJSON_AddStringToObject(x, "id", s_store.keys[i].id);
            cJSON_AddStringToObject(x, "name", s_store.keys[i].name);
            cJSON_AddItemToArray(a, x);
        }
    }
    cJSON_AddNumberToObject(o, "max", WEB_REMOTE_MAX);
    return o;
}

cJSON *api_remotes_add(web_req_t *r)
{
    const char *name = cJSON_GetStringValue(cJSON_GetObjectItem(r->body, "name"));
    size_t n = name ? strlen(name) : 0;
    if (n < 1 || n > WEB_REMOTE_NAME_MAX) {
        return web_fail(r, 400, "Give the remote a name of 1 to %d characters", WEB_REMOTE_NAME_MAX);
    }
    for (size_t i = 0; i < n; i++) {
        if ((unsigned char)name[i] < 0x20) {
            return web_fail(r, 400, "The name can't contain control characters");
        }
    }
    int slot = -1;
    for (int i = 0; i < WEB_REMOTE_MAX && slot < 0; i++) {
        if (!s_store.keys[i].id[0]) {
            slot = i;
        }
    }
    if (slot < 0) {
        return web_fail(r, 409, "There are already %d remotes. Remove one first.", WEB_REMOTE_MAX);
    }
    remote_key_t *k = &s_store.keys[slot];
    memset(k, 0, sizeof(*k));
    uint8_t idb[4];
    do {
        esp_fill_random(idb, sizeof(idb));
        hex(idb, sizeof(idb), k->id);
    } while (find(k->id) != slot);
    strlcpy(k->name, name, sizeof(k->name));
    esp_fill_random(k->secret, SECRET_LEN);
    s_seq[slot] = 0;
    if (save() != ESP_OK) {
        memset(k, 0, sizeof(*k));
        return web_fail(r, 500, "Couldn't save the key");
    }
    ESP_LOGI(TAG, "remote key %s created for \"%s\"", k->id, k->name);

    /* The only time the secret is sent: to the admin who asked for it. */
    char secret[2 * SECRET_LEN + 1], code[4 + 8 + 1 + 2 * SECRET_LEN + 1];
    hex(k->secret, SECRET_LEN, secret);
    snprintf(code, sizeof(code), "rc1-%s-%s", k->id, secret);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "id", k->id);
    cJSON_AddStringToObject(o, "name", k->name);
    cJSON_AddStringToObject(o, "code", code);
    return o;
}

cJSON *api_remotes_remove(web_req_t *r)
{
    int slot = find(cJSON_GetStringValue(cJSON_GetObjectItem(r->body, "id")));
    if (slot < 0) {
        return web_fail(r, 404, "No such remote");
    }
    remote_key_t old = s_store.keys[slot];
    memset(&s_store.keys[slot], 0, sizeof(s_store.keys[slot]));
    if (save() != ESP_OK) {
        s_store.keys[slot] = old;
        return web_fail(r, 500, "Couldn't remove the key");
    }
    s_seq[slot] = 0;
    ESP_LOGI(TAG, "remote key %s (\"%s\") removed", old.id, old.name);
    return cJSON_CreateObject();
}
