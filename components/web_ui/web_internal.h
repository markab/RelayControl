#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_http_server.h"
#include "settings.h"

#define WEB_ERR_LEN 160
#define WEB_REMOTE_MAX 4
#define WEB_REMOTE_NAME_MAX 24

typedef struct {
    httpd_req_t *req;
    cJSON *body;      /* POST: the JSON object (empty if none) */
    int session;      /* slot, or -1 */
    int remote;       /* remote key slot for /api/remote/ routes, or -1 */
    int status;       /* set by web_fail */
    char err[WEB_ERR_LEN];
    int retry_after;  /* with 429 */
    char cookie[112]; /* Set-Cookie, if any */
    bool restart;     /* restart once the reply is sent */
    bool factory_reset;
    void (*after)(void); /* runs half a second after the reply is sent */
} web_req_t;

typedef cJSON *(*web_route_fn)(web_req_t *r);

/* Sets the error reply and returns NULL. */
cJSON *web_fail(web_req_t *r, int status, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
void web_peer(httpd_req_t *req, char *out, size_t len);
/* Relays off, then a restart after delay_ms (erasing all settings first if asked). */
void web_restart_soon(bool factory_reset, uint32_t delay_ms);
/* The client's IPv4 address in network order, or 0 if it has none. */
uint32_t web_peer_ipv4(httpd_req_t *req);

/* web_auth.c */
void web_auth_init(void);
bool web_password_valid(const char *pw);
bool web_hash_password(const char *pw, rc_admin_t *out);
bool web_check_password(const char *pw, const rc_admin_t *a);
int web_session_create(char token[33], char csrf[33]);
int web_session_find(const char *token);
const char *web_session_csrf(int slot);
void web_session_drop(int slot);
void web_session_drop_all_except(int slot);
/* Login throttling per client: addr is the IPv4 address in network order (web_peer_ipv4). */
int web_login_retry_after(uint32_t addr);
void web_login_failed(uint32_t addr);
void web_login_succeeded(uint32_t addr);
bool web_csrf_ok(int slot, const char *header);

/* web_remote.c: remote access keys (docs/API.md "Remotes"). */
void web_remote_init(void);
/* The key slot whose signature covers this request, or -1. path is "/api/..." without a
 * query; body is the raw POST body (NULL for GET). */
int web_remote_verify(httpd_req_t *req, const char *path, const char *body, size_t body_len);
const char *web_remote_name(int slot);
cJSON *api_remote_hello(web_req_t *r);
cJSON *api_remotes_get(web_req_t *r);
cJSON *api_remotes_add(web_req_t *r);
cJSON *api_remotes_remove(web_req_t *r);

/* web_qr.c: {"size", "rows"} for the page's QR drawing, or NULL. */
cJSON *web_qr_matrix(const char *text);

/* web_api.c */
cJSON *api_status(web_req_t *r);
cJSON *api_door(web_req_t *r);
cJSON *api_relay(web_req_t *r);
cJSON *api_remote_status(web_req_t *r);
cJSON *api_remote_door(web_req_t *r);
cJSON *api_identify(web_req_t *r);
cJSON *api_relays_get(web_req_t *r);
cJSON *api_relays_set(web_req_t *r);
cJSON *api_wifi_get(web_req_t *r);
cJSON *api_wifi_scan(web_req_t *r);
cJSON *api_wifi_set(web_req_t *r);
cJSON *api_device(web_req_t *r);
cJSON *api_pairing(web_req_t *r);
cJSON *api_homekit_reset(web_req_t *r);
cJSON *api_matter_set(web_req_t *r);
cJSON *api_matter_window(web_req_t *r);
cJSON *api_matter_remove(web_req_t *r);
cJSON *api_firmware_get(web_req_t *r);
cJSON *api_firmware_upload(web_req_t *r);
cJSON *api_update_check(web_req_t *r);
cJSON *api_update_install(web_req_t *r);
cJSON *api_update_status(web_req_t *r);
cJSON *api_reboot(web_req_t *r);
cJSON *api_factory_reset(web_req_t *r);
