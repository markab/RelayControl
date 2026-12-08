/* Admin password, sessions, CSRF and login throttling: docs/API.md "Authentication",
 * the same rules as the simulator's sim/src/auth.js. Only the web server task calls
 * these, so they need no lock. */
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "psa/crypto.h"
#include "web_internal.h"

static const char *TAG = "web";

#define PBKDF2_ITERATIONS 10000
#define SESSION_IDLE_US (30LL * 60 * 1000000)
#define MAX_SESSIONS 4
#define FREE_FAILURES 5
#define LOCK_BASE_US (30LL * 1000000)
#define LOCK_MAX_US (15LL * 60 * 1000000)
#define MAX_CLIENTS 8

typedef struct {
    bool used;
    char token[33];
    char csrf[33];
    int64_t last;
} session_t;

/* Login failures are counted per client address, so a wrong guess from one device
 * doesn't lock the owner out on another. */
typedef struct {
    uint32_t addr; /* IPv4, network order; 0 for a client without one */
    int failures;
    int64_t locked_until;
    int64_t last;
} client_t;

static session_t s_sessions[MAX_SESSIONS];
static client_t s_clients[MAX_CLIENTS];

static int64_t now(void)
{
    return esp_timer_get_time();
}

static bool ct_equal(const char *a, const char *b, size_t n)
{
    unsigned char d = 0;
    for (size_t i = 0; i < n; i++) {
        d |= (unsigned char)a[i] ^ (unsigned char)b[i];
    }
    return d == 0;
}

static void random_hex(char out[33])
{
    uint8_t b[16];
    esp_fill_random(b, sizeof(b));
    for (int i = 0; i < 16; i++) {
        sprintf(out + 2 * i, "%02x", b[i]);
    }
}

void web_auth_init(void)
{
    psa_crypto_init();
}

bool web_password_valid(const char *pw)
{
    size_t n = pw ? strlen(pw) : 0;
    return n >= 8 && n <= 64;
}

static bool pbkdf2(const char *pw, const uint8_t *salt, uint32_t iterations, uint8_t out[32])
{
    psa_key_derivation_operation_t op = PSA_KEY_DERIVATION_OPERATION_INIT;
    bool ok = psa_key_derivation_setup(&op, PSA_ALG_PBKDF2_HMAC(PSA_ALG_SHA_256)) == PSA_SUCCESS &&
              psa_key_derivation_input_integer(&op, PSA_KEY_DERIVATION_INPUT_COST, iterations) == PSA_SUCCESS &&
              psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_SALT, salt, 16) == PSA_SUCCESS &&
              psa_key_derivation_input_bytes(&op, PSA_KEY_DERIVATION_INPUT_PASSWORD, (const uint8_t *)pw,
                                             strlen(pw)) == PSA_SUCCESS &&
              psa_key_derivation_output_bytes(&op, out, 32) == PSA_SUCCESS;
    psa_key_derivation_abort(&op);
    if (!ok) {
        ESP_LOGE(TAG, "PBKDF2 failed");
    }
    return ok;
}

bool web_hash_password(const char *pw, rc_admin_t *out)
{
    memset(out, 0, sizeof(*out));
    esp_fill_random(out->salt, sizeof(out->salt));
    out->iterations = PBKDF2_ITERATIONS;
    out->set = pbkdf2(pw, out->salt, out->iterations, out->hash);
    return out->set;
}

bool web_check_password(const char *pw, const rc_admin_t *a)
{
    uint8_t got[32];
    if (!pw || !a->set || a->iterations == 0 || !pbkdf2(pw, a->salt, a->iterations, got)) {
        return false;
    }
    return ct_equal((const char *)got, (const char *)a->hash, sizeof(got));
}

static void expire(void)
{
    int64_t cutoff = now() - SESSION_IDLE_US;
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (s_sessions[i].used && s_sessions[i].last < cutoff) {
            s_sessions[i].used = false;
        }
    }
}

int web_session_create(char token[33], char csrf[33])
{
    expire();
    int slot = -1;
    for (int i = 0; i < MAX_SESSIONS && slot < 0; i++) {
        if (!s_sessions[i].used) {
            slot = i;
        }
    }
    if (slot < 0) { /* full: drop the least recently used */
        slot = 0;
        for (int i = 1; i < MAX_SESSIONS; i++) {
            if (s_sessions[i].last < s_sessions[slot].last) {
                slot = i;
            }
        }
    }
    session_t *s = &s_sessions[slot];
    s->used = true;
    random_hex(s->token);
    random_hex(s->csrf);
    s->last = now();
    strcpy(token, s->token);
    strcpy(csrf, s->csrf);
    return slot;
}

int web_session_find(const char *token)
{
    expire();
    if (!token || strlen(token) != 32) {
        return -1;
    }
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (s_sessions[i].used && ct_equal(s_sessions[i].token, token, 32)) {
            s_sessions[i].last = now();
            return i;
        }
    }
    return -1;
}

const char *web_session_csrf(int slot)
{
    return slot >= 0 && slot < MAX_SESSIONS && s_sessions[slot].used ? s_sessions[slot].csrf : NULL;
}

void web_session_drop(int slot)
{
    if (slot >= 0 && slot < MAX_SESSIONS) {
        memset(&s_sessions[slot], 0, sizeof(s_sessions[slot]));
    }
}

void web_session_drop_all_except(int keep)
{
    for (int i = 0; i < MAX_SESSIONS; i++) {
        if (i != keep) {
            web_session_drop(i);
        }
    }
}

static client_t *client_find(uint32_t addr)
{
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (s_clients[i].failures && s_clients[i].addr == addr) {
            return &s_clients[i];
        }
    }
    return NULL;
}

int web_login_retry_after(uint32_t addr)
{
    client_t *c = client_find(addr);
    int64_t wait = c ? c->locked_until - now() : 0;
    return wait > 0 ? (int)((wait + 999999) / 1000000) : 0;
}

void web_login_failed(uint32_t addr)
{
    client_t *c = client_find(addr);
    if (!c) { /* a free slot, else the one that failed longest ago */
        c = &s_clients[0];
        for (int i = 0; i < MAX_CLIENTS && c->failures; i++) {
            if (!s_clients[i].failures || s_clients[i].last < c->last) {
                c = &s_clients[i];
            }
        }
        memset(c, 0, sizeof(*c));
        c->addr = addr;
    }
    c->failures++;
    c->last = now();
    if (c->failures >= FREE_FAILURES) {
        int shift = c->failures - FREE_FAILURES;
        int64_t us = shift >= 5 ? LOCK_MAX_US : LOCK_BASE_US << shift;
        if (us > LOCK_MAX_US) {
            us = LOCK_MAX_US;
        }
        c->locked_until = c->last + us;
    }
}

void web_login_succeeded(uint32_t addr)
{
    client_t *c = client_find(addr);
    if (c) {
        memset(c, 0, sizeof(*c));
    }
}

bool web_csrf_ok(int slot, const char *header)
{
    const char *csrf = web_session_csrf(slot);
    return csrf && header && strlen(header) == 32 && ct_equal(csrf, header, 32);
}
