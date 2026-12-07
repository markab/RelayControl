/*
 * relay_logic: hardware-independent relay state machine.
 *
 * Enforces the safety rules for the relay outputs:
 *   - interlocked partners (e.g. door OPEN and CLOSE) are never on together
 *   - a dead time must elapse after a partner switches off before the other may switch on
 *   - pulses switch themselves off; channels with max_on_ms set are forced off after that time
 *
 * No ESP-IDF dependencies, so it can be unit-tested on the host. Time is passed in
 * as a uint32_t millisecond counter; wrap-around is handled.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define RELAY_MAX_CHANNELS 6
#define RELAY_NO_PARTNER 0xFF

typedef enum {
    RELAY_OK = 0,
    RELAY_ERR_ARG,       /* bad channel number or parameter */
    RELAY_ERR_INTERLOCK, /* partner channel is currently on */
    RELAY_ERR_DEADTIME,  /* partner switched off too recently */
    RELAY_ERR_BUSY,      /* a pulse is already running on this channel */
} relay_err_t;

typedef struct {
    uint32_t max_on_ms; /* 0 = unlimited (latching use); otherwise forced off after this */
    uint8_t partner;    /* interlocked channel, or RELAY_NO_PARTNER */
} relay_channel_cfg_t;

typedef struct {
    bool on;
    bool pulse_active; /* on, with a scheduled off at off_at_ms */
    bool ever_off;     /* last_off_ms is valid */
    uint32_t on_since_ms;
    uint32_t off_at_ms;
    uint32_t last_off_ms;
} relay_channel_state_t;

typedef struct {
    uint8_t count;
    uint32_t dead_time_ms;
    relay_channel_cfg_t cfg[RELAY_MAX_CHANNELS];
    relay_channel_state_t st[RELAY_MAX_CHANNELS];
} relay_logic_t;

void relay_logic_init(relay_logic_t *l, uint8_t count, uint32_t dead_time_ms);

/* Make a and b mutually exclusive (symmetric). Clears any previous partners of a and b. */
relay_err_t relay_logic_set_partner(relay_logic_t *l, uint8_t a, uint8_t b);
relay_err_t relay_logic_clear_partner(relay_logic_t *l, uint8_t ch);
relay_err_t relay_logic_set_max_on(relay_logic_t *l, uint8_t ch, uint32_t max_on_ms);

relay_err_t relay_logic_on(relay_logic_t *l, uint8_t ch, uint32_t now_ms);
relay_err_t relay_logic_off(relay_logic_t *l, uint8_t ch, uint32_t now_ms);
/* Switch on for ms, then off automatically (in relay_logic_tick). Clamped to max_on_ms. */
relay_err_t relay_logic_pulse(relay_logic_t *l, uint8_t ch, uint32_t ms, uint32_t now_ms);
void relay_logic_all_off(relay_logic_t *l, uint32_t now_ms);

/* Call periodically (e.g. every 10 ms). Ends pulses and enforces max_on_ms. */
void relay_logic_tick(relay_logic_t *l, uint32_t now_ms);

bool relay_logic_is_on(const relay_logic_t *l, uint8_t ch);
const char *relay_err_str(relay_err_t e);

#ifdef __cplusplus
}
#endif
