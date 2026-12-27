/* Host unit tests for the hardware-independent logic. Build and run: make -C test/host */
#include <stdio.h>
#include <string.h>

#include "door_logic.h"
#include "relay_logic.h"

static int g_failed, g_checks;

#define CHECK(cond)                                                                    \
    do {                                                                               \
        g_checks++;                                                                    \
        if (!(cond)) {                                                                 \
            g_failed++;                                                                \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                   \
        }                                                                              \
    } while (0)
#define CHECK_EQ(a, b) CHECK((a) == (b))
#define RUN(t)                                                                         \
    do {                                                                               \
        printf("%s\n", #t);                                                            \
        t();                                                                           \
    } while (0)

/* ---------------- relay_logic ---------------- */

static void relay_pulse_turns_off(void)
{
    relay_logic_t l;
    relay_logic_init(&l, 6, 300);
    CHECK_EQ(relay_logic_pulse(&l, 0, 500, 1000), RELAY_OK);
    CHECK(relay_logic_is_on(&l, 0));
    relay_logic_tick(&l, 1499);
    CHECK(relay_logic_is_on(&l, 0));
    relay_logic_tick(&l, 1500);
    CHECK(!relay_logic_is_on(&l, 0));
}

static void relay_interlock_blocks_partner(void)
{
    relay_logic_t l;
    relay_logic_init(&l, 6, 300);
    CHECK_EQ(relay_logic_set_partner(&l, 0, 1), RELAY_OK);
    CHECK_EQ(relay_logic_pulse(&l, 0, 500, 0), RELAY_OK);
    CHECK_EQ(relay_logic_pulse(&l, 1, 500, 100), RELAY_ERR_INTERLOCK);
    CHECK_EQ(relay_logic_on(&l, 1, 100), RELAY_ERR_INTERLOCK);
    CHECK(!relay_logic_is_on(&l, 1));
    relay_logic_tick(&l, 500); /* ch0 off at 500 */
    CHECK_EQ(relay_logic_pulse(&l, 1, 500, 600), RELAY_ERR_DEADTIME);
    CHECK_EQ(relay_logic_pulse(&l, 1, 500, 800), RELAY_OK);
    CHECK(!(relay_logic_is_on(&l, 0) && relay_logic_is_on(&l, 1)));
    /* unrelated channel is unaffected */
    CHECK_EQ(relay_logic_on(&l, 2, 800), RELAY_OK);
}

static void relay_partner_reassign_clears_old(void)
{
    relay_logic_t l;
    relay_logic_init(&l, 6, 0);
    relay_logic_set_partner(&l, 0, 1);
    relay_logic_set_partner(&l, 0, 2);
    CHECK_EQ(l.cfg[1].partner, RELAY_NO_PARTNER);
    CHECK_EQ(relay_logic_on(&l, 1, 0), RELAY_OK);
    CHECK_EQ(relay_logic_on(&l, 0, 0), RELAY_OK);
    CHECK_EQ(relay_logic_on(&l, 2, 0), RELAY_ERR_INTERLOCK);
    CHECK_EQ(relay_logic_set_partner(&l, 3, 3), RELAY_ERR_ARG);
}

static void relay_max_on_and_clamp(void)
{
    relay_logic_t l;
    relay_logic_init(&l, 6, 0);
    relay_logic_set_max_on(&l, 0, 2000);
    CHECK_EQ(relay_logic_on(&l, 0, 0), RELAY_OK);
    relay_logic_tick(&l, 1999);
    CHECK(relay_logic_is_on(&l, 0));
    relay_logic_tick(&l, 2000);
    CHECK(!relay_logic_is_on(&l, 0));
    /* pulse longer than max is clamped */
    CHECK_EQ(relay_logic_pulse(&l, 0, 60000, 3000), RELAY_OK);
    relay_logic_tick(&l, 5000);
    CHECK(!relay_logic_is_on(&l, 0));
}

static void relay_busy_and_args(void)
{
    relay_logic_t l;
    relay_logic_init(&l, 6, 0);
    CHECK_EQ(relay_logic_pulse(&l, 0, 500, 0), RELAY_OK);
    CHECK_EQ(relay_logic_pulse(&l, 0, 500, 10), RELAY_ERR_BUSY);
    CHECK_EQ(relay_logic_pulse(&l, 6, 500, 10), RELAY_ERR_ARG);
    CHECK_EQ(relay_logic_pulse(&l, 1, 0, 10), RELAY_ERR_ARG);
    CHECK(!relay_logic_is_on(&l, 6));
}

static void relay_time_wraparound(void)
{
    relay_logic_t l;
    relay_logic_init(&l, 6, 300);
    relay_logic_set_partner(&l, 0, 1);
    uint32_t t = 0xFFFFFF00u;
    CHECK_EQ(relay_logic_pulse(&l, 0, 500, t), RELAY_OK);
    relay_logic_tick(&l, t + 400); /* still before wrap end */
    CHECK(relay_logic_is_on(&l, 0));
    relay_logic_tick(&l, t + 500); /* wrapped past zero */
    CHECK(!relay_logic_is_on(&l, 0));
    CHECK_EQ(relay_logic_pulse(&l, 1, 500, t + 600), RELAY_ERR_DEADTIME);
    CHECK_EQ(relay_logic_pulse(&l, 1, 500, t + 800), RELAY_OK);
}

static void relay_all_off(void)
{
    relay_logic_t l;
    relay_logic_init(&l, 6, 0);
    for (uint8_t i = 0; i < 6; i++) {
        relay_logic_on(&l, i, 0);
    }
    relay_logic_all_off(&l, 10);
    for (uint8_t i = 0; i < 6; i++) {
        CHECK(!relay_logic_is_on(&l, i));
    }
}

/* ---------------- door_logic ---------------- */

typedef struct {
    int count;
    door_input_t last;
    bool refuse;
} pulse_log_t;

static bool fake_pulse(void *ctx, door_input_t in, uint32_t ms)
{
    (void)ms;
    pulse_log_t *p = ctx;
    if (p->refuse) {
        return false;
    }
    p->count++;
    p->last = in;
    return true;
}

static void door_setup(door_logic_t *d, pulse_log_t *p, door_state_t initial, bool closed_s,
                       bool open_s)
{
    door_cfg_t c;
    door_cfg_defaults(&c);
    c.open_travel_ms = 10000;
    c.close_travel_ms = 10000;
    c.reverse_delay_ms = 1000;
    c.sensor_margin_ms = 3000;
    c.has_closed_sensor = closed_s;
    c.has_open_sensor = open_s;
    memset(p, 0, sizeof(*p));
    door_logic_init(d, &c, initial, fake_pulse, p);
}

static void door_open_then_timed_complete(void)
{
    door_logic_t d;
    pulse_log_t p;
    door_setup(&d, &p, DOOR_CLOSED, false, false);
    CHECK_EQ(d.target, DOOR_CLOSED);
    CHECK_EQ(door_logic_command(&d, DOOR_CMD_OPEN, 0), DOOR_OK);
    CHECK_EQ(p.count, 1);
    CHECK_EQ(p.last, DOOR_INPUT_OPEN);
    CHECK_EQ(d.state, DOOR_OPENING);
    CHECK_EQ(d.target, DOOR_OPEN);
    door_logic_tick(&d, 9999);
    CHECK_EQ(d.state, DOOR_OPENING);
    door_logic_tick(&d, 10000);
    CHECK_EQ(d.state, DOOR_OPEN);
    /* open again: no pulse (pulsing "up" would stop/confuse the opener) */
    CHECK_EQ(door_logic_command(&d, DOOR_CMD_OPEN, 11000), DOOR_OK);
    CHECK_EQ(p.count, 1);
    CHECK_EQ(door_logic_command(&d, DOOR_CMD_CLOSE, 12000), DOOR_OK);
    CHECK_EQ(p.last, DOOR_INPUT_CLOSE);
    CHECK_EQ(d.state, DOOR_CLOSING);
    door_logic_tick(&d, 22000);
    CHECK_EQ(d.state, DOOR_CLOSED);
}

static void door_repeat_command_while_moving_is_noop(void)
{
    door_logic_t d;
    pulse_log_t p;
    door_setup(&d, &p, DOOR_CLOSED, false, false);
    door_logic_command(&d, DOOR_CMD_OPEN, 0);
    door_logic_command(&d, DOOR_CMD_OPEN, 500);
    CHECK_EQ(p.count, 1);
    CHECK_EQ(d.state, DOOR_OPENING);
}

static void door_reverse_stops_then_reverses(void)
{
    door_logic_t d;
    pulse_log_t p;
    door_setup(&d, &p, DOOR_OPEN, false, false);
    door_logic_command(&d, DOOR_CMD_CLOSE, 0);
    CHECK_EQ(d.state, DOOR_CLOSING);
    /* Open while closing: stop pulse on CLOSE input (same-input mode), then OPEN later */
    CHECK_EQ(door_logic_command(&d, DOOR_CMD_OPEN, 3000), DOOR_OK);
    CHECK_EQ(p.count, 2);
    CHECK_EQ(p.last, DOOR_INPUT_CLOSE);
    CHECK_EQ(d.state, DOOR_STOPPED);
    CHECK_EQ(d.target, DOOR_OPEN);
    door_logic_tick(&d, 3999);
    CHECK_EQ(p.count, 2);
    door_logic_tick(&d, 4000);
    CHECK_EQ(p.count, 3);
    CHECK_EQ(p.last, DOOR_INPUT_OPEN);
    CHECK_EQ(d.state, DOOR_OPENING);
}

static void door_stop_cancels_pending_reverse(void)
{
    door_logic_t d;
    pulse_log_t p;
    door_setup(&d, &p, DOOR_OPEN, false, false);
    door_logic_command(&d, DOOR_CMD_CLOSE, 0);
    door_logic_command(&d, DOOR_CMD_OPEN, 3000);
    CHECK_EQ(door_logic_command(&d, DOOR_CMD_STOP, 3500), DOOR_OK);
    door_logic_tick(&d, 5000);
    CHECK_EQ(p.count, 2); /* no reversing pulse */
    CHECK_EQ(d.state, DOOR_STOPPED);
    /* stop when already stopped does nothing */
    door_logic_command(&d, DOOR_CMD_STOP, 6000);
    CHECK_EQ(p.count, 2);
}

static void door_stop_opposite_mode(void)
{
    door_logic_t d;
    pulse_log_t p;
    door_setup(&d, &p, DOOR_CLOSED, false, false);
    d.cfg.stop_mode = DOOR_STOP_OPPOSITE_INPUT;
    door_logic_command(&d, DOOR_CMD_OPEN, 0);
    door_logic_command(&d, DOOR_CMD_STOP, 2000);
    CHECK_EQ(p.last, DOOR_INPUT_CLOSE);
    CHECK_EQ(d.state, DOOR_STOPPED);
    /* from stopped, open moves again */
    door_logic_command(&d, DOOR_CMD_OPEN, 4000);
    CHECK_EQ(p.last, DOOR_INPUT_OPEN);
    CHECK_EQ(d.state, DOOR_OPENING);
}

static void door_pulse_refused(void)
{
    door_logic_t d;
    pulse_log_t p;
    door_setup(&d, &p, DOOR_CLOSED, false, false);
    p.refuse = true;
    CHECK_EQ(door_logic_command(&d, DOOR_CMD_OPEN, 0), DOOR_ERR_PULSE);
    CHECK_EQ(d.state, DOOR_CLOSED);
}

static void door_boot_never_moving(void)
{
    door_logic_t d;
    pulse_log_t p;
    door_setup(&d, &p, DOOR_CLOSING, false, false);
    CHECK_EQ(d.state, DOOR_CLOSED);
    door_setup(&d, &p, DOOR_OPENING, false, false);
    CHECK_EQ(d.state, DOOR_OPEN);
}

static void door_travel_time_each_way(void)
{
    door_logic_t d;
    pulse_log_t p;
    door_setup(&d, &p, DOOR_CLOSED, false, false);
    d.cfg.open_travel_ms = 15000;
    d.cfg.close_travel_ms = 9000;
    door_logic_command(&d, DOOR_CMD_OPEN, 0);
    door_logic_tick(&d, 14999);
    CHECK_EQ(d.state, DOOR_OPENING);
    door_logic_tick(&d, 15000);
    CHECK_EQ(d.state, DOOR_OPEN);
    door_logic_command(&d, DOOR_CMD_CLOSE, 20000);
    door_logic_tick(&d, 28999);
    CHECK_EQ(d.state, DOOR_CLOSING);
    door_logic_tick(&d, 29000);
    CHECK_EQ(d.state, DOOR_CLOSED);

    /* With a switch, the obstruction limit follows the direction too (margin 3 s). */
    door_setup(&d, &p, DOOR_OPEN, true, false);
    d.cfg.open_travel_ms = 15000;
    d.cfg.close_travel_ms = 9000;
    door_logic_command(&d, DOOR_CMD_CLOSE, 0);
    door_logic_tick(&d, 11999);
    CHECK_EQ(d.state, DOOR_CLOSING);
    door_logic_tick(&d, 12000);
    CHECK_EQ(d.state, DOOR_STOPPED);
    CHECK(d.obstruction);
}

static void door_closed_sensor_flow(void)
{
    door_logic_t d;
    pulse_log_t p;
    door_setup(&d, &p, DOOR_OPEN, true, false);
    door_logic_sensors(&d, true, false, 0); /* boot: sensor says closed */
    CHECK_EQ(d.state, DOOR_CLOSED);
    door_logic_command(&d, DOOR_CMD_OPEN, 100);
    CHECK_EQ(d.state, DOOR_OPENING);
    door_logic_sensors(&d, false, false, 1500); /* leaves closed limit */
    CHECK_EQ(d.state, DOOR_OPENING);
    door_logic_tick(&d, 10100); /* no open sensor: timed */
    CHECK_EQ(d.state, DOOR_OPEN);
    door_logic_command(&d, DOOR_CMD_CLOSE, 20000);
    door_logic_tick(&d, 30000); /* travel time passed but has sensor: keep waiting */
    CHECK_EQ(d.state, DOOR_CLOSING);
    door_logic_sensors(&d, true, false, 31000);
    CHECK_EQ(d.state, DOOR_CLOSED);
    CHECK(!d.obstruction);
}

static void door_obstruction_when_sensor_not_reached(void)
{
    door_logic_t d;
    pulse_log_t p;
    door_setup(&d, &p, DOOR_OPEN, true, false);
    door_logic_sensors(&d, false, false, 0);
    CHECK_EQ(d.state, DOOR_OPEN);
    door_logic_command(&d, DOOR_CMD_CLOSE, 0);
    door_logic_tick(&d, 12999);
    CHECK_EQ(d.state, DOOR_CLOSING);
    door_logic_tick(&d, 13000);
    CHECK_EQ(d.state, DOOR_STOPPED);
    CHECK(d.obstruction);
    /* a new command clears it */
    door_logic_command(&d, DOOR_CMD_CLOSE, 14000);
    CHECK(!d.obstruction);
}

static void door_external_movement_detected(void)
{
    door_logic_t d;
    pulse_log_t p;
    door_setup(&d, &p, DOOR_CLOSED, true, true);
    door_logic_sensors(&d, true, false, 0);
    door_logic_sensors(&d, false, false, 1000); /* wall button */
    CHECK_EQ(d.state, DOOR_OPENING);
    CHECK_EQ(d.target, DOOR_OPEN);
    CHECK_EQ(p.count, 0);
    door_logic_sensors(&d, false, true, 9000);
    CHECK_EQ(d.state, DOOR_OPEN);
    door_logic_sensors(&d, false, false, 20000);
    CHECK_EQ(d.state, DOOR_CLOSING);
    /* door reverses and comes back up to the open limit mid-close */
    door_logic_sensors(&d, false, true, 22000);
    CHECK_EQ(d.state, DOOR_OPEN);
}

/* ---- switches the door passes just before the end of travel ---- */

static void passes_setup(door_logic_t *d, pulse_log_t *p, door_state_t initial, bool closed_p, bool open_p)
{
    door_setup(d, p, initial, true, true);
    d->cfg.closed_passes = closed_p;
    d->cfg.open_passes = open_p;
    door_logic_sensors(d, false, false, 0);
}

/* The magnet goes by one switch: active for 200 ms. */
static void pass(door_logic_t *d, door_state_t end, uint32_t t)
{
    door_logic_sensors(d, end == DOOR_CLOSED, end == DOOR_OPEN, t);
    door_logic_sensors(d, false, false, t + 200);
}

static void door_passes_by_hand_both_ways(void)
{
    door_logic_t d;
    pulse_log_t p;
    passes_setup(&d, &p, DOOR_CLOSED, true, true);
    CHECK_EQ(d.state, DOOR_CLOSED); /* boot: an inactive passing switch contradicts nothing */
    for (uint32_t t = 100000; t < 400000; t += 100000) {
        pass(&d, DOOR_CLOSED, t);
        CHECK_EQ(d.state, DOOR_OPENING);
        pass(&d, DOOR_OPEN, t + 9000);
        CHECK_EQ(d.state, DOOR_OPEN);
        door_logic_tick(&d, t + 30000);
        CHECK_EQ(d.state, DOOR_OPEN);
        pass(&d, DOOR_OPEN, t + 40000);
        CHECK_EQ(d.state, DOOR_CLOSING);
        pass(&d, DOOR_CLOSED, t + 49000);
        CHECK_EQ(d.state, DOOR_CLOSED);
        door_logic_tick(&d, t + 80000);
        CHECK_EQ(d.state, DOOR_CLOSED);
    }
    CHECK(!d.obstruction);
    CHECK_EQ(p.count, 0);
}

static void door_passes_on_command(void)
{
    door_logic_t d;
    pulse_log_t p;
    passes_setup(&d, &p, DOOR_CLOSED, true, true);
    door_logic_command(&d, DOOR_CMD_OPEN, 1000);
    pass(&d, DOOR_CLOSED, 1300); /* on the way out: not "closed" */
    CHECK_EQ(d.state, DOOR_OPENING);
    pass(&d, DOOR_OPEN, 10000);
    CHECK_EQ(d.state, DOOR_OPEN);
    door_logic_command(&d, DOOR_CMD_CLOSE, 20000);
    pass(&d, DOOR_OPEN, 20300);
    CHECK_EQ(d.state, DOOR_CLOSING);
    pass(&d, DOOR_CLOSED, 29000);
    CHECK_EQ(d.state, DOOR_CLOSED);
    /* opened again, but a handset turns it round part-way */
    door_logic_command(&d, DOOR_CMD_OPEN, 40000);
    pass(&d, DOOR_CLOSED, 40300);
    pass(&d, DOOR_CLOSED, 45000);
    CHECK_EQ(d.state, DOOR_CLOSED);
}

static void door_passes_each_end_separately(void)
{
    door_logic_t d;
    pulse_log_t p;
    passes_setup(&d, &p, DOOR_OPEN, false, true); /* stops at closed, passes open */
    CHECK_EQ(d.state, DOOR_OPEN);
    pass(&d, DOOR_OPEN, 1000);
    CHECK_EQ(d.state, DOOR_CLOSING);
    door_logic_sensors(&d, true, false, 9000);
    CHECK_EQ(d.state, DOOR_CLOSED);
    door_logic_sensors(&d, false, false, 9500); /* a stopping switch: leaving it is opening */
    CHECK_EQ(d.state, DOOR_OPENING);
    pass(&d, DOOR_OPEN, 18000);
    CHECK_EQ(d.state, DOOR_OPEN);

    passes_setup(&d, &p, DOOR_CLOSED, true, false); /* and the other way round */
    pass(&d, DOOR_CLOSED, 1000);
    CHECK_EQ(d.state, DOOR_OPENING);
    door_logic_sensors(&d, false, true, 9000);
    CHECK_EQ(d.state, DOOR_OPEN);
    door_logic_sensors(&d, false, false, 9500);
    CHECK_EQ(d.state, DOOR_CLOSING);
    pass(&d, DOOR_CLOSED, 18000);
    CHECK_EQ(d.state, DOOR_CLOSED);
}

static void door_passes_but_rests_on_switch(void)
{
    door_logic_t d;
    pulse_log_t p;
    passes_setup(&d, &p, DOOR_OPEN, true, true);
    door_logic_command(&d, DOOR_CMD_CLOSE, 0);
    door_logic_sensors(&d, true, false, 9000); /* stays active: still within reach */
    CHECK_EQ(d.state, DOOR_CLOSED);
    door_logic_tick(&d, 9000 + DOOR_PASS_MAX_MS);
    door_logic_sensors(&d, false, false, 60000); /* there is no second pulse to wait for */
    CHECK_EQ(d.state, DOOR_OPENING);
    pass(&d, DOOR_CLOSED, 63000);
    CHECK_EQ(d.state, DOOR_CLOSED);

    /* on the switch at start-up */
    door_setup(&d, &p, DOOR_OPEN, true, false);
    d.cfg.closed_passes = true;
    door_logic_sensors(&d, true, false, 0);
    CHECK_EQ(d.state, DOOR_CLOSED);
    door_logic_sensors(&d, false, false, 500);
    CHECK_EQ(d.state, DOOR_OPENING);
}

static void door_passes_stop_and_timeouts(void)
{
    door_logic_t d;
    pulse_log_t p;
    /* the pulse on the way down is missed: not reported as closed */
    passes_setup(&d, &p, DOOR_OPEN, true, true);
    door_logic_command(&d, DOOR_CMD_CLOSE, 0);
    pass(&d, DOOR_OPEN, 300);
    door_logic_tick(&d, 13000);
    CHECK_EQ(d.state, DOOR_STOPPED);
    CHECK(d.obstruction);
    pass(&d, DOOR_CLOSED, 20000);
    CHECK_EQ(d.state, DOOR_CLOSED);
    CHECK(!d.obstruction);

    /* stopped before coming out past the switch, then closed again: no pulse is due */
    door_logic_command(&d, DOOR_CMD_OPEN, 30000);
    door_logic_command(&d, DOOR_CMD_STOP, 30050);
    door_logic_command(&d, DOOR_CMD_CLOSE, 32000);
    door_logic_tick(&d, 45000);
    CHECK_EQ(d.state, DOOR_CLOSED);
    CHECK(!d.obstruction);

    /* stopped there, then moved on by hand */
    door_logic_command(&d, DOOR_CMD_OPEN, 50000);
    door_logic_command(&d, DOOR_CMD_STOP, 50050);
    pass(&d, DOOR_CLOSED, 55000);
    CHECK_EQ(d.state, DOOR_OPENING);
}

static void door_boot_sensor_contradicts_saved_state(void)
{
    door_logic_t d;
    pulse_log_t p;
    door_setup(&d, &p, DOOR_CLOSED, true, false);
    door_logic_sensors(&d, false, false, 0); /* not at closed limit */
    CHECK_EQ(d.state, DOOR_STOPPED);
    CHECK_EQ(d.target, DOOR_OPEN);
}

/* ---------------- reed switch filter ---------------- */

static void reed_present_debounce(void)
{
    door_reed_t r;
    door_reed_init(&r, false, 5, false); /* magnet away: not at the limit */
    CHECK(!r.active);
    for (int i = 0; i < 4; i++) {
        CHECK(!door_reed_sample(&r, true));
    }
    CHECK(!r.active);
    CHECK(door_reed_sample(&r, true)); /* fifth reading in a row: 50 ms at 10 ms ticks */
    CHECK(r.active);
    CHECK(!door_reed_sample(&r, true)); /* no change reported twice */
}

static void reed_bounce_is_ignored(void)
{
    door_reed_t r;
    door_reed_init(&r, false, 5, true);
    CHECK(r.active);
    for (int i = 0; i < 20; i++) { /* chatter shorter than the debounce */
        CHECK(!door_reed_sample(&r, i % 2 == 0 ? false : true));
    }
    CHECK(r.active);
    for (int i = 0; i < 4; i++) {
        door_reed_sample(&r, false);
    }
    CHECK(r.active);
    CHECK(door_reed_sample(&r, false));
    CHECK(!r.active);
}

static void reed_absent_inverts(void)
{
    door_reed_t r;
    door_reed_init(&r, true, 1, true); /* magnet holds the switch closed: not at the limit */
    CHECK(!r.active);
    CHECK(door_reed_sample(&r, false)); /* magnet gone (or the wire broken): at the limit */
    CHECK(r.active);
    door_reed_init(&r, true, 1, false);
    CHECK(r.active);
}

static void reed_zero_ticks_is_one(void)
{
    door_reed_t r;
    door_reed_init(&r, false, 0, false);
    CHECK(door_reed_sample(&r, true));
    CHECK(r.active);
}

int main(void)
{
    RUN(relay_pulse_turns_off);
    RUN(relay_interlock_blocks_partner);
    RUN(relay_partner_reassign_clears_old);
    RUN(relay_max_on_and_clamp);
    RUN(relay_busy_and_args);
    RUN(relay_time_wraparound);
    RUN(relay_all_off);
    RUN(door_open_then_timed_complete);
    RUN(door_travel_time_each_way);
    RUN(door_repeat_command_while_moving_is_noop);
    RUN(door_reverse_stops_then_reverses);
    RUN(door_stop_cancels_pending_reverse);
    RUN(door_stop_opposite_mode);
    RUN(door_pulse_refused);
    RUN(door_boot_never_moving);
    RUN(door_closed_sensor_flow);
    RUN(door_obstruction_when_sensor_not_reached);
    RUN(door_external_movement_detected);
    RUN(door_boot_sensor_contradicts_saved_state);
    RUN(door_passes_by_hand_both_ways);
    RUN(door_passes_on_command);
    RUN(door_passes_each_end_separately);
    RUN(door_passes_but_rests_on_switch);
    RUN(door_passes_stop_and_timeouts);
    RUN(reed_present_debounce);
    RUN(reed_bounce_is_ignored);
    RUN(reed_absent_inverts);
    RUN(reed_zero_ticks_is_one);
    printf("\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
