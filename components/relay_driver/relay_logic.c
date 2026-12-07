#include "relay_logic.h"

#include <string.h>

/* true once now has reached or passed t (wrap-around safe for spans < 24 days) */
static bool time_reached(uint32_t now, uint32_t t)
{
    return (int32_t)(now - t) >= 0;
}

static bool valid_ch(const relay_logic_t *l, uint8_t ch)
{
    return l && ch < l->count;
}

static void switch_off(relay_logic_t *l, uint8_t ch, uint32_t now_ms)
{
    relay_channel_state_t *s = &l->st[ch];
    if (s->on) {
        s->last_off_ms = now_ms;
        s->ever_off = true;
    }
    s->on = false;
    s->pulse_active = false;
}

void relay_logic_init(relay_logic_t *l, uint8_t count, uint32_t dead_time_ms)
{
    memset(l, 0, sizeof(*l));
    l->count = count > RELAY_MAX_CHANNELS ? RELAY_MAX_CHANNELS : count;
    l->dead_time_ms = dead_time_ms;
    for (uint8_t i = 0; i < RELAY_MAX_CHANNELS; i++) {
        l->cfg[i].partner = RELAY_NO_PARTNER;
    }
}

relay_err_t relay_logic_clear_partner(relay_logic_t *l, uint8_t ch)
{
    if (!valid_ch(l, ch)) {
        return RELAY_ERR_ARG;
    }
    uint8_t p = l->cfg[ch].partner;
    if (p != RELAY_NO_PARTNER && p < l->count && l->cfg[p].partner == ch) {
        l->cfg[p].partner = RELAY_NO_PARTNER;
    }
    l->cfg[ch].partner = RELAY_NO_PARTNER;
    return RELAY_OK;
}

relay_err_t relay_logic_set_partner(relay_logic_t *l, uint8_t a, uint8_t b)
{
    if (!valid_ch(l, a) || !valid_ch(l, b) || a == b) {
        return RELAY_ERR_ARG;
    }
    relay_logic_clear_partner(l, a);
    relay_logic_clear_partner(l, b);
    l->cfg[a].partner = b;
    l->cfg[b].partner = a;
    return RELAY_OK;
}

relay_err_t relay_logic_set_max_on(relay_logic_t *l, uint8_t ch, uint32_t max_on_ms)
{
    if (!valid_ch(l, ch)) {
        return RELAY_ERR_ARG;
    }
    l->cfg[ch].max_on_ms = max_on_ms;
    return RELAY_OK;
}

static relay_err_t check_partner(const relay_logic_t *l, uint8_t ch, uint32_t now_ms)
{
    uint8_t p = l->cfg[ch].partner;
    if (p == RELAY_NO_PARTNER) {
        return RELAY_OK;
    }
    const relay_channel_state_t *ps = &l->st[p];
    if (ps->on) {
        return RELAY_ERR_INTERLOCK;
    }
    if (ps->ever_off && !time_reached(now_ms, ps->last_off_ms + l->dead_time_ms)) {
        return RELAY_ERR_DEADTIME;
    }
    return RELAY_OK;
}

relay_err_t relay_logic_on(relay_logic_t *l, uint8_t ch, uint32_t now_ms)
{
    if (!valid_ch(l, ch)) {
        return RELAY_ERR_ARG;
    }
    relay_channel_state_t *s = &l->st[ch];
    if (s->on) {
        s->pulse_active = false; /* becomes a plain "on" (max_on_ms still applies) */
        return RELAY_OK;
    }
    relay_err_t e = check_partner(l, ch, now_ms);
    if (e != RELAY_OK) {
        return e;
    }
    s->on = true;
    s->pulse_active = false;
    s->on_since_ms = now_ms;
    return RELAY_OK;
}

relay_err_t relay_logic_off(relay_logic_t *l, uint8_t ch, uint32_t now_ms)
{
    if (!valid_ch(l, ch)) {
        return RELAY_ERR_ARG;
    }
    switch_off(l, ch, now_ms);
    return RELAY_OK;
}

relay_err_t relay_logic_pulse(relay_logic_t *l, uint8_t ch, uint32_t ms, uint32_t now_ms)
{
    if (!valid_ch(l, ch) || ms == 0) {
        return RELAY_ERR_ARG;
    }
    relay_channel_state_t *s = &l->st[ch];
    if (s->on) {
        return RELAY_ERR_BUSY;
    }
    uint32_t max = l->cfg[ch].max_on_ms;
    if (max && ms > max) {
        ms = max;
    }
    relay_err_t e = relay_logic_on(l, ch, now_ms);
    if (e != RELAY_OK) {
        return e;
    }
    s->pulse_active = true;
    s->off_at_ms = now_ms + ms;
    return RELAY_OK;
}

void relay_logic_all_off(relay_logic_t *l, uint32_t now_ms)
{
    for (uint8_t i = 0; i < l->count; i++) {
        switch_off(l, i, now_ms);
    }
}

void relay_logic_tick(relay_logic_t *l, uint32_t now_ms)
{
    for (uint8_t i = 0; i < l->count; i++) {
        relay_channel_state_t *s = &l->st[i];
        if (!s->on) {
            continue;
        }
        if (s->pulse_active && time_reached(now_ms, s->off_at_ms)) {
            switch_off(l, i, now_ms);
            continue;
        }
        uint32_t max = l->cfg[i].max_on_ms;
        if (max && time_reached(now_ms, s->on_since_ms + max)) {
            switch_off(l, i, now_ms);
        }
    }
}

bool relay_logic_is_on(const relay_logic_t *l, uint8_t ch)
{
    return valid_ch(l, ch) && l->st[ch].on;
}

const char *relay_err_str(relay_err_t e)
{
    switch (e) {
    case RELAY_OK: return "ok";
    case RELAY_ERR_ARG: return "invalid argument";
    case RELAY_ERR_INTERLOCK: return "interlocked relay is on";
    case RELAY_ERR_DEADTIME: return "interlock dead time not elapsed";
    case RELAY_ERR_BUSY: return "pulse already running";
    }
    return "unknown";
}
