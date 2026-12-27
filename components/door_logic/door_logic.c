#include "door_logic.h"

#include <string.h>

static bool time_reached(uint32_t now, uint32_t t)
{
    return (int32_t)(now - t) >= 0;
}

void door_cfg_defaults(door_cfg_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->pulse_ms = 500;
    cfg->open_travel_ms = 20000;
    cfg->close_travel_ms = 20000;
    cfg->reverse_delay_ms = 1000;
    cfg->sensor_margin_ms = 5000;
    cfg->stop_mode = DOOR_STOP_SAME_INPUT;
}

static void set_moving(door_logic_t *d, door_state_t moving, uint32_t now_ms)
{
    d->state = moving;
    d->target = (moving == DOOR_OPENING) ? DOOR_OPEN : DOOR_CLOSED;
    d->move_start_ms = now_ms;
    d->obstruction = false;
}

static door_err_t start_move(door_logic_t *d, door_input_t in, uint32_t now_ms)
{
    if (!d->pulse(d->ctx, in, d->cfg.pulse_ms)) {
        return DOOR_ERR_PULSE;
    }
    set_moving(d, in == DOOR_INPUT_OPEN ? DOOR_OPENING : DOOR_CLOSING, now_ms);
    return DOOR_OK;
}

static door_err_t stop_move(door_logic_t *d)
{
    door_input_t dir_in = (d->state == DOOR_OPENING) ? DOOR_INPUT_OPEN : DOOR_INPUT_CLOSE;
    door_input_t in = dir_in;
    if (d->cfg.stop_mode == DOOR_STOP_OPPOSITE_INPUT) {
        in = (dir_in == DOOR_INPUT_OPEN) ? DOOR_INPUT_CLOSE : DOOR_INPUT_OPEN;
    }
    if (!d->pulse(d->ctx, in, d->cfg.pulse_ms)) {
        return DOOR_ERR_PULSE;
    }
    d->state = DOOR_STOPPED;
    return DOOR_OK;
}

void door_logic_init(door_logic_t *d, const door_cfg_t *cfg, door_state_t initial,
                     door_pulse_fn pulse, void *ctx)
{
    memset(d, 0, sizeof(*d));
    d->cfg = *cfg;
    /* Never boot into a moving state: nothing is driving the door yet. */
    if (initial == DOOR_OPENING) {
        initial = DOOR_OPEN;
    } else if (initial == DOOR_CLOSING) {
        initial = DOOR_CLOSED;
    }
    d->state = initial;
    d->target = (initial == DOOR_CLOSED) ? DOOR_CLOSED : DOOR_OPEN;
    d->pulse = pulse;
    d->ctx = ctx;
}

door_err_t door_logic_command(door_logic_t *d, door_cmd_t cmd, uint32_t now_ms)
{
    door_state_t want_end = (cmd == DOOR_CMD_OPEN) ? DOOR_OPEN : DOOR_CLOSED;
    door_state_t want_move = (cmd == DOOR_CMD_OPEN) ? DOOR_OPENING : DOOR_CLOSING;
    door_state_t against = (cmd == DOOR_CMD_OPEN) ? DOOR_CLOSING : DOOR_OPENING;
    door_input_t in = (cmd == DOOR_CMD_OPEN) ? DOOR_INPUT_OPEN : DOOR_INPUT_CLOSE;

    if (cmd == DOOR_CMD_STOP) {
        d->pending = false;
        if (d->state == DOOR_OPENING || d->state == DOOR_CLOSING) {
            return stop_move(d);
        }
        return DOOR_OK;
    }

    if (d->state == want_end || d->state == want_move) {
        d->pending = false;
        d->target = want_end;
        return DOOR_OK;
    }

    if (d->state == against) {
        /* Moving the other way: stop first, then reverse after a pause. */
        door_err_t e = stop_move(d);
        if (e != DOOR_OK) {
            return e;
        }
        d->pending = true;
        d->pending_input = in;
        d->pending_at_ms = now_ms + d->cfg.reverse_delay_ms;
        d->target = want_end;
        return DOOR_OK;
    }

    /* CLOSED, OPEN (other end) or STOPPED */
    d->pending = false;
    return start_move(d, in, now_ms);
}

/* At rest at one end, as told by a switch or by time. */
static void arrive(door_logic_t *d, door_state_t end)
{
    d->state = end;
    d->target = end;
    d->obstruction = false;
    d->pending = false;
    d->closed_end.beyond = end == DOOR_CLOSED;
    d->open_end.beyond = end == DOOR_OPEN;
}

/* One switch changed (or not). end is the end of travel it marks. */
static void end_sensor(door_logic_t *d, door_state_t end, bool active, uint32_t now_ms)
{
    door_end_t *e = (end == DOOR_CLOSED) ? &d->closed_end : &d->open_end;
    bool passes = (end == DOOR_CLOSED) ? d->cfg.closed_passes : d->cfg.open_passes;
    door_state_t away = (end == DOOR_CLOSED) ? DOOR_OPENING : DOOR_CLOSING;
    door_state_t toward = (end == DOOR_CLOSED) ? DOOR_CLOSING : DOOR_OPENING;

    if (active == e->active) {
        return;
    }
    e->active = active;
    if (active) {
        e->since_ms = now_ms;
        e->rested = false;
        if (passes && e->beyond && d->state != toward) {
            /* Coming back past the switch: leaving this end, by our command or without one. */
            e->beyond = false;
            if (d->state == end || (d->state == DOOR_STOPPED && !d->pending)) {
                set_moving(d, away, now_ms);
            }
            return;
        }
        /* Reached this end, whatever we thought was happening. */
        arrive(d, end);
        return;
    }
    if (d->state == away) {
        e->beyond = false;
    }
    if (d->state == end && (!passes || e->rested || time_reached(now_ms, e->since_ms + DOOR_PASS_MAX_MS))) {
        /* Left the switch it was resting on without a command from us: wall button or remote.
         * (A door that passes the switch has only just gone by it, and is still at this end.) */
        e->beyond = false;
        set_moving(d, away, now_ms);
    }
}

void door_logic_sensors(door_logic_t *d, bool closed_active, bool open_active, uint32_t now_ms)
{
    if (!d->sensors_seen) {
        /* First reading: correct an assumed boot state that the sensors contradict. A switch
         * the door passes says nothing while inactive, so the assumed state stands. */
        d->sensors_seen = true;
        d->closed_end.active = d->closed_end.rested = closed_active;
        d->open_end.active = d->open_end.rested = open_active;
        d->closed_end.since_ms = d->open_end.since_ms = now_ms;
        bool at_closed = d->cfg.has_closed_sensor && closed_active;
        bool at_open = d->cfg.has_open_sensor && open_active;
        if (at_closed) {
            d->state = DOOR_CLOSED;
        } else if (at_open) {
            d->state = DOOR_OPEN;
        } else if ((d->cfg.has_closed_sensor && !d->cfg.closed_passes && d->state == DOOR_CLOSED) ||
                   (d->cfg.has_open_sensor && !d->cfg.open_passes && d->state == DOOR_OPEN)) {
            d->state = DOOR_STOPPED; /* somewhere in between */
        }
        d->target = (d->state == DOOR_CLOSED) ? DOOR_CLOSED : DOOR_OPEN;
        d->closed_end.beyond = d->state == DOOR_CLOSED;
        d->open_end.beyond = d->state == DOOR_OPEN;
        return;
    }
    if (d->cfg.has_closed_sensor) {
        end_sensor(d, DOOR_CLOSED, closed_active, now_ms);
    }
    if (d->cfg.has_open_sensor) {
        end_sensor(d, DOOR_OPEN, open_active, now_ms);
    }
}

static void note_rest(door_end_t *e, uint32_t now_ms)
{
    if (e->active && !e->rested && time_reached(now_ms, e->since_ms + DOOR_PASS_MAX_MS)) {
        e->rested = true;
    }
}

void door_logic_tick(door_logic_t *d, uint32_t now_ms)
{
    note_rest(&d->closed_end, now_ms);
    note_rest(&d->open_end, now_ms);

    if (d->pending && time_reached(now_ms, d->pending_at_ms)) {
        d->pending = false;
        if (start_move(d, d->pending_input, now_ms) != DOOR_OK) {
            d->state = DOOR_STOPPED;
        }
        return;
    }

    if (d->state != DOOR_OPENING && d->state != DOOR_CLOSING) {
        return;
    }
    bool opening = (d->state == DOOR_OPENING);
    bool has_sensor = opening ? d->cfg.has_open_sensor : d->cfg.has_closed_sensor;
    uint32_t travel_ms = opening ? d->cfg.open_travel_ms : d->cfg.close_travel_ms;
    uint32_t elapsed_limit = travel_ms + (has_sensor ? d->cfg.sensor_margin_ms : 0);

    if (!time_reached(now_ms, d->move_start_ms + elapsed_limit)) {
        return;
    }
    bool beyond = opening ? (d->cfg.open_passes && d->open_end.beyond) : (d->cfg.closed_passes && d->closed_end.beyond);
    if (has_sensor && !beyond) {
        /* Should have reached the limit switch by now. */
        d->state = DOOR_STOPPED;
        d->obstruction = true;
    } else {
        /* No switch at this end, or the door turned back before it had come out past it. */
        arrive(d, opening ? DOOR_OPEN : DOOR_CLOSED);
    }
}

const char *door_state_str(door_state_t s)
{
    switch (s) {
    case DOOR_CLOSED: return "closed";
    case DOOR_OPENING: return "opening";
    case DOOR_OPEN: return "open";
    case DOOR_CLOSING: return "closing";
    case DOOR_STOPPED: return "stopped";
    }
    return "unknown";
}

const char *door_cmd_str(door_cmd_t c)
{
    switch (c) {
    case DOOR_CMD_OPEN: return "open";
    case DOOR_CMD_CLOSE: return "close";
    case DOOR_CMD_STOP: return "stop";
    }
    return "unknown";
}

/* ---------- reed switch filter ---------- */

void door_reed_init(door_reed_t *r, bool absent_active, uint16_t ticks, bool switch_closed)
{
    r->absent_active = absent_active;
    r->ticks = ticks ? ticks : 1;
    r->raw_last = r->active = switch_closed != absent_active;
    r->stable = r->ticks;
}

bool door_reed_sample(door_reed_t *r, bool switch_closed)
{
    bool raw = switch_closed != r->absent_active;
    if (raw != r->raw_last) {
        r->raw_last = raw;
        r->stable = 1; /* this reading is the first of the new level */
    } else if (r->stable < r->ticks) {
        r->stable++;
    }
    if (r->stable >= r->ticks && raw != r->active) {
        r->active = raw;
        return true;
    }
    return false;
}
