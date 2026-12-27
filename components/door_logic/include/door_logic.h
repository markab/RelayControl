/*
 * door_logic: garage-door state machine, independent of hardware and of HomeKit/Matter.
 *
 * The opener has two momentary inputs: OPEN ("up and stop") and CLOSE ("down and stop").
 * door_logic decides which input to pulse and tracks the door state, either estimated
 * from a travel time or taken from optional reed-switch sensors.
 *
 * Time is a uint32_t millisecond counter supplied by the caller (wrap-around safe).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    DOOR_CLOSED = 0,
    DOOR_OPENING,
    DOOR_OPEN,
    DOOR_CLOSING,
    DOOR_STOPPED,
} door_state_t;

typedef enum {
    DOOR_CMD_OPEN = 0,
    DOOR_CMD_CLOSE,
    DOOR_CMD_STOP,
} door_cmd_t;

/* Which opener input a pulse goes to. */
typedef enum {
    DOOR_INPUT_OPEN = 0,
    DOOR_INPUT_CLOSE,
} door_input_t;

/* How to stop a moving door: pulse the input for the current direction, or the other one. */
typedef enum {
    DOOR_STOP_SAME_INPUT = 0,
    DOOR_STOP_OPPOSITE_INPUT,
} door_stop_mode_t;

typedef enum {
    DOOR_OK = 0,
    DOOR_ERR_PULSE,   /* the pulse callback refused (e.g. relay interlock) */
    DOOR_ERR_BLOCKED, /* command not allowed by policy (e.g. open disabled) */
} door_err_t;

/* Pulse an opener input. Return false if it could not be done. */
typedef bool (*door_pulse_fn)(void *ctx, door_input_t input, uint32_t ms);

typedef struct {
    uint32_t pulse_ms;         /* relay pulse length, e.g. 500 */
    uint32_t open_travel_ms;   /* full travel time, closed to open */
    uint32_t close_travel_ms;  /* full travel time, open to closed */
    uint32_t reverse_delay_ms; /* pause after a stop pulse before reversing */
    uint32_t sensor_margin_ms; /* extra time before declaring an obstruction */
    door_stop_mode_t stop_mode;
    bool has_closed_sensor;
    bool has_open_sensor;
    /* The door goes past that switch before it stops, so the switch gives a pulse on the way
     * by rather than staying active at the end of travel. */
    bool closed_passes;
    bool open_passes;
} door_cfg_t;

/* Active at least this long and the door is resting on the switch, not passing it, even if
 * the switch is set as one the door passes. */
#define DOOR_PASS_MAX_MS 3000

typedef struct {
    bool active;       /* last value: at the switch */
    bool rested;       /* active for DOOR_PASS_MAX_MS */
    uint32_t since_ms; /* when it became active */
    bool beyond;       /* the door is taken to be between this switch and its end of travel */
} door_end_t;

typedef struct {
    door_cfg_t cfg;
    door_state_t state;
    door_state_t target; /* DOOR_OPEN or DOOR_CLOSED (HomeKit "target door state") */
    bool obstruction;
    uint32_t move_start_ms;
    bool pending;          /* a reversing pulse is scheduled */
    door_input_t pending_input;
    uint32_t pending_at_ms;
    bool sensors_seen;     /* door_logic_sensors has been called at least once */
    door_end_t closed_end, open_end;
    door_pulse_fn pulse;
    void *ctx;
} door_logic_t;

void door_cfg_defaults(door_cfg_t *cfg);

/* initial: state to assume at boot when no sensor says otherwise (e.g. last saved state). */
void door_logic_init(door_logic_t *d, const door_cfg_t *cfg, door_state_t initial,
                     door_pulse_fn pulse, void *ctx);

door_err_t door_logic_command(door_logic_t *d, door_cmd_t cmd, uint32_t now_ms);

/* Feed current sensor levels (true = at limit). Unused sensors are ignored.
 * Call once at startup and then on every change (debounced by the caller). */
void door_logic_sensors(door_logic_t *d, bool closed_active, bool open_active, uint32_t now_ms);

void door_logic_tick(door_logic_t *d, uint32_t now_ms);

/* A reed switch input: debounce and which way round it is. Plain C, so the host tests
 * cover it; control.c feeds it the GPIO level every tick. */
typedef struct {
    bool absent_active; /* true: "at the limit" when the magnet is away (switch open) */
    uint16_t ticks;     /* readings in a row a change must hold for */
    bool active;        /* debounced: at the limit */
    bool raw_last;
    uint16_t stable;
} door_reed_t;

/* Starts the filter already settled on the current reading. */
void door_reed_init(door_reed_t *r, bool absent_active, uint16_t ticks, bool switch_closed);
/* One reading; true when the debounced state changed. */
bool door_reed_sample(door_reed_t *r, bool switch_closed);

const char *door_state_str(door_state_t s);
const char *door_cmd_str(door_cmd_t c);

#ifdef __cplusplus
}
#endif
