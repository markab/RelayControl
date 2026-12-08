#include "updater.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_app_desc.h"
#include "esp_app_format.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_image_format.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "psa/crypto.h"
#include "sdkconfig.h"

static const char *TAG = "updater";

#define HEAD_LEN (sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t))
#define MANIFEST_MAX 4096
#define CHUNK 4096

struct updater {
    const esp_partition_t *part;
    esp_ota_handle_t ota;
    bool begun;
    size_t total, received;
    uint8_t head[HEAD_LEN];
    size_t head_len;
    char version[32];
};

/* One install at a time: an upload and an online update would write the same slot. */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_slot_busy;
static bool s_install_running;
static updater_progress_t s_prog;

static void slot_release(void)
{
    taskENTER_CRITICAL(&s_mux);
    s_slot_busy = false;
    taskEXIT_CRITICAL(&s_mux);
}

static int fail(char *err, int status, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(err, UPDATER_ERR_LEN, fmt, ap);
    va_end(ap);
    ESP_LOGW(TAG, "%s", err);
    return status;
}

/* ---------- streaming install ---------- */

size_t updater_max_size(void)
{
    const esp_partition_t *p = esp_ota_get_next_update_partition(NULL);
    return p ? p->size : 0;
}

int updater_begin(updater_t **out, size_t total, char *err)
{
    *out = NULL;
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part) {
        return fail(err, 409, "There's no firmware slot to install into");
    }
    if (total < HEAD_LEN) {
        return fail(err, 400, "Not an ESP32 firmware image");
    }
    if (total > part->size) {
        return fail(err, 413, "The image is bigger than the firmware slot (%u KB)", (unsigned)(part->size / 1024));
    }
    taskENTER_CRITICAL(&s_mux);
    bool busy = s_slot_busy;
    s_slot_busy = true;
    taskEXIT_CRITICAL(&s_mux);
    if (busy) {
        return fail(err, 409, "Another firmware install is running");
    }
    updater_t *u = calloc(1, sizeof(*u));
    if (!u) {
        slot_release();
        return fail(err, 500, "Out of memory");
    }
    u->part = part;
    u->total = total;
    *out = u;
    return 200;
}

/* The first bytes: the image header, the first segment's header, then esp_app_desc_t. */
static int check_head(updater_t *u, char *err)
{
    const esp_image_header_t *ih = (const esp_image_header_t *)u->head;
    if (ih->magic != ESP_IMAGE_HEADER_MAGIC) {
        return fail(err, 400, "Not an ESP32 firmware image");
    }
    if (ih->chip_id != CONFIG_IDF_FIRMWARE_CHIP_ID) {
        return fail(err, 400, "This image is for a different chip");
    }
    const esp_app_desc_t *d =
        (const esp_app_desc_t *)(u->head + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t));
    if (d->magic_word != ESP_APP_DESC_MAGIC_WORD) {
        return fail(err, 400, "Firmware image has no application description");
    }
    char project[sizeof(d->project_name) + 1] = {0};
    memcpy(project, d->project_name, sizeof(d->project_name));
    if (strcmp(project, "relaycontrol") != 0) {
        return fail(err, 400, "This image is for “%s”, not RelayControl", project[0] ? project : "unknown");
    }
    memcpy(u->version, d->version, sizeof(u->version) - 1);
    esp_err_t e = esp_ota_begin(u->part, OTA_WITH_SEQUENTIAL_WRITES, &u->ota);
    if (e != ESP_OK) {
        return fail(err, 500, "Couldn't start writing (%s)", esp_err_to_name(e));
    }
    u->begun = true;
    ESP_LOGI(TAG, "installing %s into %s (%u bytes)", u->version, u->part->label, (unsigned)u->total);
    e = esp_ota_write(u->ota, u->head, u->head_len);
    return e == ESP_OK ? 200 : fail(err, 500, "Write failed (%s)", esp_err_to_name(e));
}

int updater_write(updater_t *u, const void *data, size_t len, char *err)
{
    if (u->received + len > u->total) {
        return fail(err, 400, "More data than announced");
    }
    u->received += len;
    const uint8_t *p = data;
    if (!u->begun) {
        size_t take = HEAD_LEN - u->head_len;
        if (take > len) {
            take = len;
        }
        memcpy(u->head + u->head_len, p, take);
        u->head_len += take;
        p += take;
        len -= take;
        if (u->head_len < HEAD_LEN) {
            return 200;
        }
        int st = check_head(u, err);
        if (st != 200) {
            return st;
        }
    }
    if (len == 0) {
        return 200;
    }
    esp_err_t e = esp_ota_write(u->ota, p, len);
    return e == ESP_OK ? 200 : fail(err, 500, "Write failed (%s)", esp_err_to_name(e));
}

void updater_abort(updater_t *u)
{
    if (!u) {
        return;
    }
    if (u->begun) {
        esp_ota_abort(u->ota);
    }
    free(u);
    slot_release();
}

int updater_finish(updater_t *u, char *version, size_t version_len, char *err)
{
    int st = 200;
    if (!u->begun || u->received != u->total) {
        st = fail(err, 400, "The image is incomplete. Nothing was installed.");
        updater_abort(u);
        return st;
    }
    esp_err_t e = esp_ota_end(u->ota); /* checks the image, and its signature */
    u->begun = false;
    if (e == ESP_ERR_OTA_VALIDATE_FAILED) {
        st = fail(err, 400, "The image isn't signed with this controller's key, or is damaged. Nothing was installed.");
    } else if (e != ESP_OK) {
        st = fail(err, 500, "Couldn't finish the install (%s)", esp_err_to_name(e));
    } else if ((e = esp_ota_set_boot_partition(u->part)) != ESP_OK) {
        st = fail(err, 500, "Couldn't select the new firmware (%s)", esp_err_to_name(e));
    } else {
        ESP_LOGW(TAG, "%s installed; it runs after a restart", u->version);
        strlcpy(version, u->version, version_len);
    }
    free(u);
    slot_release();
    return st;
}

/* ---------- versions ---------- */

bool updater_is_newer(const char *a, const char *b)
{
    for (;;) {
        long x = 0, y = 0;
        bool ma = *a && *a != '-', mb = *b && *b != '-';
        if (!ma && !mb) {
            return false;
        }
        if (ma) {
            x = strtol(a, (char **)&a, 10);
        }
        if (mb) {
            y = strtol(b, (char **)&b, 10);
        }
        if (x != y) {
            return x > y;
        }
        while (*a && *a != '.' && *a != '-') {
            a++;
        }
        while (*b && *b != '.' && *b != '-') {
            b++;
        }
        if (*a == '.') {
            a++;
        }
        if (*b == '.') {
            b++;
        }
    }
}

static bool valid_version(const char *v)
{
    int dots = 0;
    bool digit = false;
    for (; *v; v++) {
        if (isdigit((unsigned char)*v)) {
            digit = true;
        } else if (*v == '.' && digit && dots < 2) {
            dots++;
            digit = false;
        } else {
            return false;
        }
    }
    return dots == 2 && digit;
}

/* ---------- HTTPS ---------- */

static esp_http_client_handle_t http_new(const char *url)
{
    esp_http_client_config_t c = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 20000,
        .buffer_size = 2048,
        .keep_alive_enable = false,
    };
    return esp_http_client_init(&c);
}

/* Opens url (following up to 3 redirects) and reads its headers. */
static int http_open(esp_http_client_handle_t c, const char *what, int64_t *len, char *err)
{
    for (int hops = 0; hops < 4; hops++) {
        esp_err_t e = esp_http_client_open(c, 0);
        if (e != ESP_OK) {
            return fail(err, 502, "Couldn't reach the update site (%s)", esp_err_to_name(e));
        }
        *len = esp_http_client_fetch_headers(c);
        int st = esp_http_client_get_status_code(c);
        if (st == 301 || st == 302 || st == 303 || st == 307 || st == 308) {
            esp_http_client_flush_response(c, NULL);
            e = esp_http_client_set_redirection(c);
            esp_http_client_close(c);
            if (e != ESP_OK) {
                break;
            }
            continue;
        }
        if (st == 404) {
            return fail(err, 502, "No release has been published yet (%s not found)", what);
        }
        if (st != 200) {
            return fail(err, 502, "The update site answered %d for the %s", st, what);
        }
        return 200;
    }
    return fail(err, 502, "Too many redirects from the update site");
}

typedef struct {
    char version[32];
    char path[64];
    uint32_t size;
    uint8_t sha256[32];
    char notes_url[200];
} manifest_t;

static int read_manifest(manifest_t *m, char *err)
{
    memset(m, 0, sizeof(*m));
    esp_http_client_handle_t c = http_new(CONFIG_RC_UPDATE_MANIFEST_URL);
    if (!c) {
        return fail(err, 500, "Out of memory");
    }
    char *buf = malloc(MANIFEST_MAX + 1);
    int64_t len = 0;
    int st = buf ? http_open(c, "manifest", &len, err) : fail(err, 500, "Out of memory");
    int got = 0;
    if (st == 200) {
        while (got < MANIFEST_MAX) {
            int n = esp_http_client_read(c, buf + got, MANIFEST_MAX - got);
            if (n < 0) {
                st = fail(err, 502, "The manifest download failed");
                break;
            }
            if (n == 0) {
                break;
            }
            got += n;
        }
        if (st == 200 && got >= MANIFEST_MAX) {
            st = fail(err, 502, "The update manifest is too large");
        }
    }
    esp_http_client_cleanup(c);
    if (st != 200) {
        free(buf);
        return st;
    }
    buf[got] = '\0';
    cJSON *j = cJSON_Parse(buf);
    free(buf);
    if (!cJSON_IsObject(j)) {
        cJSON_Delete(j);
        return fail(err, 502, "The update manifest isn't valid JSON");
    }

    const char *v = cJSON_GetStringValue(cJSON_GetObjectItem(j, "version"));
    const char *board = cJSON_GetStringValue(cJSON_GetObjectItem(j, "board"));
    const cJSON *ota = cJSON_GetObjectItem(j, "ota");
    const char *path = cJSON_GetStringValue(cJSON_GetObjectItem(ota, "path"));
    const cJSON *size = cJSON_GetObjectItem(ota, "size");
    const char *sha = cJSON_GetStringValue(cJSON_GetObjectItem(ota, "sha256"));
    const char *notes = cJSON_GetStringValue(cJSON_GetObjectItem(j, "notes_url"));

    if (!v || strlen(v) >= sizeof(m->version) || !valid_version(v)) {
        st = fail(err, 502, "The update manifest has no version");
    } else if (!board || strcmp(board, UPDATER_BOARD) != 0) {
        st = fail(err, 502, "The update manifest is for “%s”, not this board", board ? board : "?");
    } else {
        bool ok = path && path[0] && path[0] != '.' && strlen(path) < sizeof(m->path) && cJSON_IsNumber(size) &&
                  size->valuedouble >= 1 && size->valuedouble <= 64 * 1024 * 1024 &&
                  size->valuedouble == (double)(uint32_t)size->valuedouble && sha && strlen(sha) == 64;
        for (const char *p = path; ok && *p; p++) {
            ok = isalnum((unsigned char)*p) || *p == '_' || *p == '.' || *p == '-';
        }
        for (int i = 0; ok && i < 32; i++) {
            unsigned b;
            ok = isxdigit((unsigned char)sha[2 * i]) && !isupper((unsigned char)sha[2 * i]) &&
                 isxdigit((unsigned char)sha[2 * i + 1]) && !isupper((unsigned char)sha[2 * i + 1]) &&
                 sscanf(sha + 2 * i, "%2x", &b) == 1;
            m->sha256[i] = (uint8_t)b;
        }
        if (!ok) {
            st = fail(err, 502, "The update manifest has no usable firmware entry");
        } else {
            strlcpy(m->version, v, sizeof(m->version));
            strlcpy(m->path, path, sizeof(m->path));
            m->size = (uint32_t)size->valuedouble;
            if (notes && strncmp(notes, "https://", 8) == 0 && strlen(notes) < sizeof(m->notes_url)) {
                strlcpy(m->notes_url, notes, sizeof(m->notes_url));
            }
        }
    }
    cJSON_Delete(j);
    return st;
}

/* ---------- work in a task of its own ---------- */

typedef struct {
    int (*fn)(void *);
    void *arg;
    int result;
    TaskHandle_t caller;
} job_t;

static void job_task(void *p)
{
    job_t *j = p;
    j->result = j->fn(j->arg);
    xTaskNotifyGive(j->caller);
    vTaskDelete(NULL);
}

static int run_job(int (*fn)(void *), void *arg, char *err)
{
    job_t j = {.fn = fn, .arg = arg, .caller = xTaskGetCurrentTaskHandle()};
    if (xTaskCreate(job_task, "rc_update", 8192, &j, 5, NULL) != pdPASS) {
        return fail(err, 500, "Out of memory");
    }
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    return j.result;
}

/* ---------- check ---------- */

typedef struct {
    updater_check_t *out;
    char *err;
} check_args_t;

static int do_check(void *p)
{
    check_args_t *a = p;
    manifest_t m;
    int st = read_manifest(&m, a->err);
    if (st != 200) {
        return st;
    }
    updater_check_t *o = a->out;
    strlcpy(o->latest, m.version, sizeof(o->latest));
    o->available = updater_is_newer(m.version, o->current);
    o->size = m.size;
    strlcpy(o->notes_url, m.notes_url, sizeof(o->notes_url));
    return 200;
}

int updater_check(updater_check_t *out, char *err)
{
    memset(out, 0, sizeof(*out));
    strlcpy(out->current, esp_app_get_description()->version, sizeof(out->current));
    out->configured = CONFIG_RC_UPDATE_MANIFEST_URL[0] != '\0';
    if (!out->configured) {
        return 200;
    }
    check_args_t a = {out, err};
    return run_job(do_check, &a, err);
}

/* ---------- install (in the background) ---------- */

static void set_progress(int state, int status, const char *err)
{
    taskENTER_CRITICAL(&s_mux);
    s_prog.state = state;
    s_prog.status = status;
    strlcpy(s_prog.err, err ? err : "", sizeof(s_prog.err));
    taskEXIT_CRITICAL(&s_mux);
}

/* The manifest still offers `version`, newer than this firmware, and it fits. */
static int prepare(manifest_t *m, const char *version, char *err)
{
    const char *running = esp_app_get_description()->version;
    int st = read_manifest(m, err);
    if (st != 200) {
        return st;
    }
    if (strcmp(m->version, version) != 0) {
        return fail(err, 409, "The available version is now %s. Check again.", m->version);
    }
    if (!updater_is_newer(m->version, running)) {
        return fail(err, 409, "Already up to date (%s)", running);
    }
    if (m->size > updater_max_size()) {
        return fail(err, 502, "The update is too big for this controller");
    }
    return 200;
}

static int download(const manifest_t *m, char *err)
{
    /* The firmware sits beside the manifest. */
    const char *base = CONFIG_RC_UPDATE_MANIFEST_URL;
    const char *slash = strrchr(base, '/');
    size_t blen = slash ? (size_t)(slash - base + 1) : strlen(base);
    char *url = malloc(blen + strlen(m->path) + 1);
    uint8_t *buf = malloc(CHUNK);
    if (!url || !buf) {
        free(url);
        free(buf);
        return fail(err, 500, "Out of memory");
    }
    memcpy(url, base, blen);
    strcpy(url + blen, m->path);
    ESP_LOGI(TAG, "downloading %s", url);

    esp_http_client_handle_t c = http_new(url);
    updater_t *u = NULL;
    psa_hash_operation_t h = PSA_HASH_OPERATION_INIT;
    int64_t len = 0;
    size_t got = 0;
    int st = c ? http_open(c, "firmware", &len, err) : fail(err, 500, "Out of memory");
    if (st == 200 && len > 0 && (uint64_t)len != m->size) {
        st = fail(err, 502, "The download is the wrong size. Nothing was installed.");
    }
    if (st == 200) {
        st = updater_begin(&u, m->size, err);
    }
    if (st == 200 && psa_hash_setup(&h, PSA_ALG_SHA_256) != PSA_SUCCESS) {
        st = fail(err, 500, "Couldn't start the checksum");
    }
    while (st == 200) {
        int n = esp_http_client_read(c, (char *)buf, CHUNK);
        if (n < 0) {
            st = fail(err, 502, "The download failed. Nothing was installed.");
            break;
        }
        if (n == 0) {
            break;
        }
        if (got + n > m->size) {
            st = fail(err, 502, "The download was damaged (size or checksum wrong). Nothing was installed.");
            break;
        }
        got += n;
        s_prog.received = got;
        psa_hash_update(&h, buf, n);
        st = updater_write(u, buf, n, err);
        if (st != 200) {
            st = 502;
        }
    }
    uint8_t digest[32];
    size_t dlen = 0;
    if (st == 200 && (psa_hash_finish(&h, digest, sizeof(digest), &dlen) != PSA_SUCCESS || got != m->size ||
                      memcmp(digest, m->sha256, 32) != 0)) {
        st = fail(err, 502, "The download was damaged (size or checksum wrong). Nothing was installed.");
    }
    psa_hash_abort(&h);
    if (st == 200 && strcmp(u->version, m->version) != 0) {
        st = fail(err, 502, "The image reports %s, not %s. Nothing was installed.", u->version, m->version);
    }
    if (c) {
        esp_http_client_cleanup(c);
    }
    free(url);
    free(buf);
    if (st != 200) {
        updater_abort(u);
        return st;
    }
    char installed[32];
    st = updater_finish(u, installed, sizeof(installed), err);
    return st == 200 ? 200 : 502;
}

typedef struct {
    char version[32];
    void (*done)(void);
    char *err; /* the caller's, until it is woken */
    int result;
    TaskHandle_t caller;
} start_t;

static void install_task(void *p)
{
    start_t *s = p;
    manifest_t m;
    int st = prepare(&m, s->version, s->err);
    if (st != 200) {
        s->result = st;
        xTaskNotifyGive(s->caller);
        vTaskDelete(NULL);
        return;
    }
    void (*done)(void) = s->done;
    taskENTER_CRITICAL(&s_mux);
    memset(&s_prog, 0, sizeof(s_prog));
    s_prog.state = UPDATER_INSTALLING;
    strlcpy(s_prog.version, m.version, sizeof(s_prog.version));
    s_prog.total = m.size;
    taskEXIT_CRITICAL(&s_mux);
    s->result = 202;
    xTaskNotifyGive(s->caller); /* s is gone from here on */

    char err[UPDATER_ERR_LEN] = "";
    st = download(&m, err);
    set_progress(st == 200 ? UPDATER_INSTALLED : UPDATER_FAILED, st, st == 200 ? NULL : err);
    taskENTER_CRITICAL(&s_mux);
    s_install_running = false;
    taskEXIT_CRITICAL(&s_mux);
    if (st == 200 && done) {
        done();
    }
    vTaskDelete(NULL);
}

int updater_install_start(const char *version, void (*done)(void), char *err)
{
    if (CONFIG_RC_UPDATE_MANIFEST_URL[0] == '\0') {
        return fail(err, 409, "Online updates aren't set up");
    }
    taskENTER_CRITICAL(&s_mux);
    bool busy = s_install_running || s_slot_busy || s_prog.state == UPDATER_INSTALLED;
    if (!busy) {
        s_install_running = true;
    }
    taskEXIT_CRITICAL(&s_mux);
    if (busy) {
        return fail(err, 409, "A firmware install is already running or waiting for the restart");
    }
    start_t s = {.done = done, .err = err, .caller = xTaskGetCurrentTaskHandle()};
    strlcpy(s.version, version, sizeof(s.version));
    if (xTaskCreate(install_task, "rc_update", 8192, &s, 5, NULL) != pdPASS) {
        s.result = fail(err, 500, "Out of memory");
    } else {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    }
    if (s.result != 202) {
        taskENTER_CRITICAL(&s_mux);
        s_install_running = false;
        taskEXIT_CRITICAL(&s_mux);
    }
    return s.result;
}

void updater_install_progress(updater_progress_t *out)
{
    taskENTER_CRITICAL(&s_mux);
    *out = s_prog;
    taskEXIT_CRITICAL(&s_mux);
}
