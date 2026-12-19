/* The web server: the page, request checks and dispatch for docs/API.md. Mirrors
 * sim/src/web.js, which the page is developed against. */
#include "web_ui.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "control.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "lwip/sockets.h"
#include "net.h"
#include "identity.h"
#include "web_internal.h"

static const char *TAG = "web";

#define JSON_LIMIT 8192
#define COOKIE "rc_session"

static httpd_handle_t s_server;

/* ---------- static files ---------- */

extern const uint8_t index_html_gz_start[] asm("_binary_index_html_gz_start");
extern const uint8_t index_html_gz_end[] asm("_binary_index_html_gz_end");
extern const uint8_t app_js_gz_start[] asm("_binary_app_js_gz_start");
extern const uint8_t app_js_gz_end[] asm("_binary_app_js_gz_end");
extern const uint8_t app_css_gz_start[] asm("_binary_app_css_gz_start");
extern const uint8_t app_css_gz_end[] asm("_binary_app_css_gz_end");

static void common_headers(httpd_req_t *req)
{
    httpd_resp_set_hdr(req, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(req, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(req, "Content-Security-Policy",
                       "default-src 'self'; img-src 'self' data:; frame-ancestors 'none'; form-action 'self'");
}

static esp_err_t static_handler(httpd_req_t *req)
{
    /* Page loads only (the API is polled): a phone's captive-portal check shows here too. */
    ESP_LOGI(TAG, "page %.48s (free memory %u KB)", req->uri, (unsigned)(esp_get_free_heap_size() / 1024));
    common_headers(req);
    const uint8_t *start = NULL, *end = NULL;
    const char *type = NULL;
    char path[32];
    strlcpy(path, req->uri, sizeof(path));
    char *q = strchr(path, '?');
    if (q) {
        *q = '\0';
    }
    if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0) {
        start = index_html_gz_start, end = index_html_gz_end, type = "text/html; charset=utf-8";
    } else if (strcmp(path, "/app.js") == 0) {
        start = app_js_gz_start, end = app_js_gz_end, type = "text/javascript; charset=utf-8";
    } else if (strcmp(path, "/app.css") == 0) {
        start = app_css_gz_start, end = app_css_gz_end, type = "text/css; charset=utf-8";
    }
    if (!start) {
        httpd_resp_set_status(req, "404 Not Found");
        httpd_resp_set_type(req, "text/plain");
        return httpd_resp_sendstr(req, "Not found");
    }
    httpd_resp_set_type(req, type);
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    return httpd_resp_send(req, (const char *)start, end - start);
}

/* ---------- helpers ---------- */

cJSON *web_fail(web_req_t *r, int status, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->err, sizeof(r->err), fmt, ap);
    va_end(ap);
    r->status = status;
    return NULL;
}

void web_peer(httpd_req_t *req, char *out, size_t len)
{
    struct sockaddr_storage a;
    socklen_t al = sizeof(a);
    strlcpy(out, "?", len);
    if (getpeername(httpd_req_to_sockfd(req), (struct sockaddr *)&a, &al) != 0) {
        return;
    }
    if (a.ss_family == AF_INET) {
        inet_ntop(AF_INET, &((struct sockaddr_in *)&a)->sin_addr, out, len);
    }
#if CONFIG_LWIP_IPV6
    else if (a.ss_family == AF_INET6) {
        struct sockaddr_in6 *a6 = (struct sockaddr_in6 *)&a;
        if (IN6_IS_ADDR_V4MAPPED(&a6->sin6_addr)) {
            inet_ntop(AF_INET, &a6->sin6_addr.un.u32_addr[3], out, len);
        } else {
            inet_ntop(AF_INET6, &a6->sin6_addr, out, len);
        }
    }
#endif
}

uint32_t web_peer_ipv4(httpd_req_t *req)
{
    struct sockaddr_storage a;
    socklen_t al = sizeof(a);
    if (getpeername(httpd_req_to_sockfd(req), (struct sockaddr *)&a, &al) != 0) {
        return 0;
    }
    if (a.ss_family == AF_INET) {
        return ((struct sockaddr_in *)&a)->sin_addr.s_addr;
    }
#if CONFIG_LWIP_IPV6
    if (a.ss_family == AF_INET6) {
        struct sockaddr_in6 *a6 = (struct sockaddr_in6 *)&a;
        if (IN6_IS_ADDR_V4MAPPED(&a6->sin6_addr)) {
            return a6->sin6_addr.un.u32_addr[3];
        }
    }
#endif
    return 0;
}

static const char *status_line(int st)
{
    switch (st) {
    case 200: return "200 OK";
    case 202: return "202 Accepted";
    case 400: return "400 Bad Request";
    case 401: return "401 Unauthorized";
    case 403: return "403 Forbidden";
    case 404: return "404 Not Found";
    case 409: return "409 Conflict";
    case 413: return "413 Payload Too Large";
    case 429: return "429 Too Many Requests";
    case 502: return "502 Bad Gateway";
    default: return "500 Internal Server Error";
    }
}

static volatile bool s_factory_reset;

static void restart_cb(void *arg)
{
    control_all_off();
    if (s_factory_reset) {
        settings_erase_all();
    }
    esp_restart();
}

static void run_after(void *fn)
{
    ((void (*)(void))fn)();
}

/* A factory reset asked for while a plain restart is already queued still erases. */
void web_restart_soon(bool factory_reset, uint32_t delay_ms)
{
    static esp_timer_handle_t t;
    if (factory_reset) {
        s_factory_reset = true;
    }
    if (!t) {
        const esp_timer_create_args_t a = {.callback = restart_cb, .name = "rc_restart"};
        esp_timer_create(&a, &t);
        esp_timer_start_once(t, (uint64_t)delay_ms * 1000);
    }
}

static bool header_is(httpd_req_t *req, const char *name, const char *want)
{
    char v[64] = "";
    if (httpd_req_get_hdr_value_str(req, name, v, sizeof(v)) != ESP_OK) {
        return false;
    }
    char *semi = strchr(v, ';');
    if (semi) {
        *semi = '\0';
    }
    size_t n = strlen(v);
    while (n && isspace((unsigned char)v[n - 1])) {
        v[--n] = '\0';
    }
    return strcasecmp(v, want) == 0;
}

/* The JSON body as sent, NUL-terminated (the caller frees it), or NULL after web_fail. */
static char *read_body(web_req_t *r, size_t *len)
{
    httpd_req_t *req = r->req;
    if (!header_is(req, "Content-Type", "application/json")) {
        web_fail(r, 400, "Send JSON");
        return NULL;
    }
    if (req->content_len > JSON_LIMIT) {
        web_fail(r, 413, "Too large");
        return NULL;
    }
    char *buf = malloc(req->content_len + 1);
    if (!buf) {
        web_fail(r, 500, "Out of memory");
        return NULL;
    }
    size_t got = 0;
    while (got < req->content_len) {
        int n = httpd_req_recv(req, buf + got, req->content_len - got);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (n <= 0) {
            free(buf);
            web_fail(r, 400, "Body incomplete");
            return NULL;
        }
        got += n;
    }
    buf[got] = '\0';
    *len = got;
    return buf;
}

static cJSON *parse_json(web_req_t *r, const char *buf)
{
    if (!buf[0]) {
        return cJSON_CreateObject();
    }
    cJSON *j = cJSON_Parse(buf);
    if (!j) {
        return web_fail(r, 400, "Bad JSON");
    }
    if (!cJSON_IsObject(j)) {
        cJSON_Delete(j);
        return web_fail(r, 400, "Expected a JSON object");
    }
    return j;
}

static cJSON *read_json(web_req_t *r)
{
    size_t len;
    char *buf = read_body(r, &len);
    cJSON *j = buf ? parse_json(r, buf) : NULL;
    free(buf);
    return j;
}

/* ---------- login ---------- */

static cJSON *new_session(web_req_t *r)
{
    char token[33], csrf[33];
    r->session = web_session_create(token, csrf);
    snprintf(r->cookie, sizeof(r->cookie), COOKIE "=%s; HttpOnly; SameSite=Strict; Path=/", token);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "csrf", csrf);
    return o;
}

static cJSON *api_session(web_req_t *r)
{
    rc_settings_t s;
    settings_get(&s);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "state", !s.admin.set ? "setup" : r->session >= 0 ? "ok" : "login");
    cJSON_AddStringToObject(o, "name", s.name);
    if (r->session >= 0) {
        cJSON_AddStringToObject(o, "csrf", web_session_csrf(r->session));
    }
    return o;
}

static cJSON *api_setup(web_req_t *r)
{
    rc_settings_t *s = malloc(sizeof(*s));
    if (!s) {
        return web_fail(r, 500, "Out of memory");
    }
    settings_get(s);
    const char *pw = cJSON_GetStringValue(cJSON_GetObjectItem(r->body, "password"));
    cJSON *res = NULL;
    uint32_t peer = web_peer_ipv4(r->req);
    if (s->admin.set) {
        web_fail(r, 409, "Already set up");
    } else if (!peer || !net_is_setup_client(peer)) {
        /* Otherwise anyone on the home network could claim a controller that joined it
         * without a password (paired with Alexa first, say). */
        web_fail(r, 403, "Set the first password from the controller's setup network: hold BOOT for 5 seconds, "
                         "join RelayControl-%s and open http://192.168.4.1", identity_get()->suffix);
    } else if (!web_password_valid(pw)) {
        web_fail(r, 400, "Use 8 to 64 characters");
    } else if (!web_hash_password(pw, &s->admin) || settings_set(s) != ESP_OK) {
        web_fail(r, 500, "Couldn't save the password");
    } else {
        ESP_LOGI(TAG, "admin password set");
        res = new_session(r);
    }
    free(s);
    return res;
}

static cJSON *throttled(web_req_t *r, int wait)
{
    r->retry_after = wait;
    return web_fail(r, 429, "Too many attempts");
}

static cJSON *api_login(web_req_t *r)
{
    rc_settings_t s;
    settings_get(&s);
    char peer[48];
    web_peer(r->req, peer, sizeof(peer));
    if (!s.admin.set) {
        return web_fail(r, 409, "Not set up yet");
    }
    uint32_t addr = web_peer_ipv4(r->req);
    int wait = web_login_retry_after(addr);
    if (wait) {
        return throttled(r, wait);
    }
    const char *pw = cJSON_GetStringValue(cJSON_GetObjectItem(r->body, "password"));
    if (!web_check_password(pw, &s.admin)) {
        web_login_failed(addr);
        ESP_LOGW(TAG, "failed login from %s", peer);
        wait = web_login_retry_after(addr);
        return wait ? throttled(r, wait) : web_fail(r, 401, "Wrong password");
    }
    web_login_succeeded(addr);
    ESP_LOGI(TAG, "login from %s", peer);
    return new_session(r);
}

static cJSON *api_logout(web_req_t *r)
{
    web_session_drop(r->session);
    r->session = -1;
    strlcpy(r->cookie, COOKIE "=; HttpOnly; SameSite=Strict; Path=/; Max-Age=0", sizeof(r->cookie));
    return cJSON_CreateObject();
}

static cJSON *api_password(web_req_t *r)
{
    uint32_t addr = web_peer_ipv4(r->req);
    int wait = web_login_retry_after(addr);
    if (wait) {
        return throttled(r, wait);
    }
    rc_settings_t *s = malloc(sizeof(*s));
    if (!s) {
        return web_fail(r, 500, "Out of memory");
    }
    settings_get(s);
    const char *cur = cJSON_GetStringValue(cJSON_GetObjectItem(r->body, "current"));
    const char *pw = cJSON_GetStringValue(cJSON_GetObjectItem(r->body, "new"));
    cJSON *res = NULL;
    if (!web_check_password(cur, &s->admin)) {
        web_login_failed(addr);
        web_fail(r, 400, "The current password is wrong");
    } else {
        web_login_succeeded(addr);
        if (!web_password_valid(pw)) {
            web_fail(r, 400, "Use 8 to 64 characters");
        } else if (!web_hash_password(pw, &s->admin) || settings_set(s) != ESP_OK) {
            web_fail(r, 500, "Couldn't save the password");
        } else {
            web_session_drop_all_except(r->session);
            ESP_LOGI(TAG, "admin password changed");
            res = cJSON_CreateObject();
        }
    }
    free(s);
    return res;
}

/* ---------- dispatch ---------- */

/* REMOTE: for a remote, signed with its access key in place of a login (web_remote.c). */
enum { OPEN = 1, RAW = 2, REMOTE = 4 };

static const struct {
    httpd_method_t method;
    const char *path;
    web_route_fn fn;
    int flags;
} ROUTES[] = {
    {HTTP_GET, "session", api_session, OPEN},
    {HTTP_POST, "setup", api_setup, OPEN},
    {HTTP_POST, "login", api_login, OPEN},
    {HTTP_POST, "logout", api_logout, 0},
    {HTTP_POST, "password", api_password, 0},
    {HTTP_GET, "status", api_status, 0},
    {HTTP_POST, "door", api_door, 0},
    {HTTP_POST, "relay", api_relay, 0},
    {HTTP_POST, "remote/hello", api_remote_hello, OPEN},
    {HTTP_GET, "remote/status", api_remote_status, REMOTE},
    {HTTP_POST, "remote/door", api_remote_door, REMOTE},
    {HTTP_GET, "remotes", api_remotes_get, 0},
    {HTTP_POST, "remotes/add", api_remotes_add, 0},
    {HTTP_POST, "remotes/remove", api_remotes_remove, 0},
    {HTTP_POST, "identify", api_identify, 0},
    {HTTP_GET, "relays/config", api_relays_get, 0},
    {HTTP_POST, "relays/config", api_relays_set, 0},
    {HTTP_GET, "wifi", api_wifi_get, 0},
    {HTTP_GET, "wifi/scan", api_wifi_scan, 0},
    {HTTP_POST, "wifi", api_wifi_set, 0},
    {HTTP_POST, "device", api_device, 0},
    {HTTP_GET, "pairing", api_pairing, 0},
    {HTTP_POST, "homekit/reset", api_homekit_reset, 0},
    {HTTP_POST, "matter", api_matter_set, 0},
    {HTTP_POST, "matter/window", api_matter_window, 0},
    {HTTP_POST, "matter/remove", api_matter_remove, 0},
    {HTTP_GET, "firmware", api_firmware_get, 0},
    {HTTP_POST, "firmware", api_firmware_upload, RAW},
    {HTTP_GET, "update/check", api_update_check, 0},
    {HTTP_POST, "update/install", api_update_install, 0},
    {HTTP_GET, "update/status", api_update_status, 0},
    {HTTP_POST, "reboot", api_reboot, 0},
    {HTTP_POST, "factory-reset", api_factory_reset, 0},
};

static esp_err_t api_handler(httpd_req_t *req)
{
    common_headers(req);
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    web_req_t *r = calloc(1, sizeof(*r));
    if (!r) {
        return httpd_resp_send_500(req);
    }
    r->req = req;
    r->session = -1;
    r->remote = -1;

    char path[40];
    strlcpy(path, req->uri + 5, sizeof(path)); /* after "/api/" */
    char *q = strchr(path, '?');
    if (q) {
        *q = '\0';
    }

    cJSON *res = NULL;
    int route = -1;
    for (int i = 0; i < (int)(sizeof(ROUTES) / sizeof(ROUTES[0])); i++) {
        if (ROUTES[i].method == req->method && strcmp(ROUTES[i].path, path) == 0) {
            route = i;
            break;
        }
    }

    if (route < 0) {
        web_fail(r, 404, "Unknown API");
    } else if (ROUTES[route].flags & REMOTE) {
        char full[48];
        snprintf(full, sizeof(full), "/api/%s", path);
        char *raw = NULL;
        size_t raw_len = 0;
        if (req->method != HTTP_POST || (raw = read_body(r, &raw_len)) != NULL) {
            r->remote = web_remote_verify(req, full, raw, raw_len);
            if (r->remote < 0) {
                web_fail(r, 401, "Remote key or signature not accepted");
            } else if (!raw || (r->body = parse_json(r, raw)) != NULL) {
                res = ROUTES[route].fn(r);
                if (!res && !r->status) {
                    web_fail(r, 500, "Internal error");
                }
            }
        }
        free(raw);
    } else {
        char token[40] = "";
        size_t tl = sizeof(token);
        if (httpd_req_get_cookie_val(req, COOKIE, token, &tl) == ESP_OK) {
            r->session = web_session_find(token);
        }
        bool open = ROUTES[route].flags & OPEN;
        rc_settings_t s;
        settings_get(&s);
        if (!open && r->session < 0) {
            web_fail(r, 401, "Log in first");
        } else if (!open && !s.admin.set) {
            web_fail(r, 401, "Not set up");
        } else {
            bool ok = true;
            if (req->method == HTTP_POST) {
                char csrf[40] = "";
                httpd_req_get_hdr_value_str(req, "X-CSRF-Token", csrf, sizeof(csrf));
                if (!open && !web_csrf_ok(r->session, csrf)) {
                    ok = false;
                    web_fail(r, 403, "Missing or wrong CSRF token");
                } else if (!(ROUTES[route].flags & RAW)) {
                    r->body = read_json(r);
                    ok = r->body != NULL;
                }
            }
            if (ok) {
                res = ROUTES[route].fn(r);
                if (!res && !r->status) {
                    web_fail(r, 500, "Internal error");
                }
            }
        }
    }

    if (r->cookie[0]) {
        httpd_resp_set_hdr(req, "Set-Cookie", r->cookie);
    }
    if (!res) {
        res = cJSON_CreateObject();
        cJSON_AddStringToObject(res, "error", r->err);
        if (r->status == 429) {
            cJSON_AddNumberToObject(res, "retry_after_s", r->retry_after);
        }
        if (r->status >= 500) {
            ESP_LOGW(TAG, "%s %s: %s", req->method == HTTP_POST ? "POST" : "GET", req->uri, r->err);
        }
    }
    char *out = cJSON_PrintUnformatted(res);
    httpd_resp_set_status(req, status_line(r->status ? r->status : 200));
    httpd_resp_set_type(req, "application/json");
    esp_err_t e = httpd_resp_sendstr(req, out ? out : "{}");
    cJSON_free(out);
    cJSON_Delete(res);
    cJSON_Delete(r->body);
    if (r->after) {
        static esp_timer_handle_t t;
        if (t) {
            esp_timer_delete(t);
            t = NULL;
        }
        const esp_timer_create_args_t a = {.callback = run_after, .arg = (void *)r->after, .name = "web_after"};
        if (esp_timer_create(&a, &t) == ESP_OK) {
            esp_timer_start_once(t, 500 * 1000);
        }
    }
    if (r->restart) {
        web_restart_soon(r->factory_reset, 1000);
    }
    free(r);
    return e;
}

esp_err_t web_ui_start(void)
{
    web_auth_init();
    web_remote_init();
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = 80;
    cfg.ctrl_port = 32770;
    cfg.stack_size = 7168;
    cfg.max_open_sockets = 5;
    cfg.max_uri_handlers = 4;
    cfg.max_resp_headers = 10;
    cfg.lru_purge_enable = true;
    cfg.uri_match_fn = httpd_uri_match_wildcard;
    cfg.recv_wait_timeout = 10;
    cfg.send_wait_timeout = 10;
    esp_err_t e = httpd_start(&s_server, &cfg);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "web server didn't start: %s", esp_err_to_name(e));
        return e;
    }
    const httpd_uri_t api_get = {.uri = "/api/*", .method = HTTP_GET, .handler = api_handler};
    const httpd_uri_t api_post = {.uri = "/api/*", .method = HTTP_POST, .handler = api_handler};
    const httpd_uri_t files = {.uri = "/*", .method = HTTP_GET, .handler = static_handler};
    httpd_register_uri_handler(s_server, &api_get);
    httpd_register_uri_handler(s_server, &api_post);
    httpd_register_uri_handler(s_server, &files);
    ESP_LOGI(TAG, "web server on port 80");
    return ESP_OK;
}

bool web_ui_running(void)
{
    return s_server != NULL;
}
