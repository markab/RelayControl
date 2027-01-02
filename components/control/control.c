#include "control.h"

#include <stdio.h>
#include <string.h>

#include "board.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "relay_driver.h"
#include "sdkconfig.h"

static const char *TAG = "control";

#define TICK_PERIOD_US (10 * 1000)
#define DOOR_TEST_MAX_MS 2000
#define MOMENTARY_MAX_MS 10000
#define UNUSED_PULSE_MS 500
#define MAX_LISTENERS 4

static SemaphoreHandle_t s_lock;
static relay_logic_t s_relays;
static door_logic_t s_door;
static rc_relays_t s_cfg;
static bool s_door_enabled;
static int s_open_ch = -1, s_close_ch = -1;
static esp_timer_handle_t s_tick_timer;

static float s_position; /* percent open */
static uint32_t s_last_tick_ms;

typedef struct {
    int gpio;
    door_reed_t reed; /* debounce, and which way round (door_logic.c) */
} sensor_t;
static sensor_t s_closed_sensor = {.gpio = RC_NO_GPIO}, s_open_sensor = {.gpio = RC_NO_GPIO};

static control_listener_t s_listeners[MAX_LISTENERS];
static int s_listener_count;

/* What listeners last saw, to call them only on change. */
static struct {
    door_state_t state, target;
    bool obstruction;
    uint8_t position;
    bool relays[RELAY_MAX_CHANNELS];
} s_seen;

static inline uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* Called by door_logic with s_lock held. */
static bool door_pulse(void *ctx, door_input_t input, uint32_t ms)
{
    (void)ctx;
    int ch = (input == DOOR_INPUT_OPEN) ? s_open_ch : s_close_ch;
    if (ch < 0) {
        return false;
    }
    relay_err_t e = relay_logic_pulse(&s_relays, (uint8_t)ch, ms, now_ms());
    if (e != RELAY_OK) {
        ESP_LOGW(TAG, "door pulse on CH%d refused: %s", ch + 1, relay_err_str(e));
        return false;
    }
    ESP_LOGI(TAG, "door: pulse %s input (CH%d) for %lu ms", input == DOOR_INPUT_OPEN ? "OPEN" : "CLOSE",
             ch + 1, (unsigned long)ms);
    return true;
}

/* Reed switches connect the input to ground; it is pulled up, so low means the switch is
 * closed. Whether closed means "at the limit" is the sensor's magnet setting. */
static bool sensor_sample(sensor_t *s)
{
    if (s->gpio == RC_NO_GPIO) {
        return false;
    }
    return door_reed_sample(&s->reed, gpio_get_level(s->gpio) == 0);
}

/* The debounced switch contact, before the magnet setting gives it a meaning. */
static bool sensor_contact(const sensor_t *s)
{
    return s->gpio != RC_NO_GPIO && s->reed.active != s->reed.absent_active;
}

static void sensor_setup(sensor_t *s, int gpio, bool absent_active, uint32_t debounce_ms)
{
    if (s->gpio != RC_NO_GPIO) {
        gpio_reset_pin(s->gpio);
    }
    s->gpio = gpio;
    if (gpio == RC_NO_GPIO) {
        return;
    }
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << gpio,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&io);
    uint32_t ticks = (debounce_ms * 1000 + TICK_PERIOD_US - 1) / TICK_PERIOD_US;
    door_reed_init(&s->reed, absent_active, (uint16_t)ticks, gpio_get_level(gpio) == 0);
}

static void update_position(uint32_t t)
{
    uint32_t dt = t - s_last_tick_ms;
    s_last_tick_ms = t;
    uint32_t travel_s = s_door.state == DOOR_OPENING ? s_cfg.door.open_travel_s : s_cfg.door.close_travel_s;
    float travel = (float)travel_s * 1000.0f;
    switch (s_door.state) {
    case DOOR_OPEN:
        s_position = 100;
        break;
    case DOOR_CLOSED:
        s_position = 0;
        break;
    case DOOR_OPENING:
        s_position += 100.0f * (float)dt / travel;
        if (s_position > 99) {
            s_position = 99;
        }
        break;
    case DOOR_CLOSING:
        s_position -= 100.0f * (float)dt / travel;
        if (s_position < 1) {
            s_position = 1;
        }
        break;
    default:
        break;
    }
}

/* With s_lock held: did anything listeners show change? Records it if so. */
static bool changed_locked(void)
{
    bool changed = false;
    uint8_t pos = (uint8_t)(s_position + 0.5f);
    if (s_seen.state != s_door.state || s_seen.target != s_door.target ||
        s_seen.obstruction != s_door.obstruction || s_seen.position != pos) {
        changed = true;
    }
    for (int i = 0; i < RELAY_MAX_CHANNELS; i++) {
        bool on = i < s_relays.count && s_relays.st[i].on;
        if (s_seen.relays[i] != on) {
            s_seen.relays[i] = on;
            changed = true;
        }
    }
    if (s_seen.state != s_door.state) {
        ESP_LOGI(TAG, "door: %s -> %s", door_state_str(s_seen.state), door_state_str(s_door.state));
    }
    s_seen.state = s_door.state;
    s_seen.target = s_door.target;
    s_seen.obstruction = s_door.obstruction;
    s_seen.position = pos;
    return changed;
}

static void notify(void)
{
    for (int i = 0; i < s_listener_count; i++) {
        s_listeners[i]();
    }
}

static void tick_cb(void *arg)
{
    (void)arg;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t t = now_ms();
    if (s_door_enabled) {
        bool c = sensor_sample(&s_closed_sensor);
        bool o = sensor_sample(&s_open_sensor);
        if (c || o) {
            door_logic_sensors(&s_door, s_closed_sensor.reed.active, s_open_sensor.reed.active, t);
        }
        door_logic_tick(&s_door, t);
    }
    relay_logic_tick(&s_relays, t);
    relay_driver_apply(&s_relays);
    update_position(t);
    door_state_t st = s_door.state;
    if (s_door.cfg.has_closed_sensor && s_door.cfg.closed_passes && st != DOOR_CLOSED) {
        /* This switch can't confirm "closed" after a restart, so a power cut part-way must
         * not bring back the "closed" saved before the door moved. */
        st = DOOR_OPEN;
    }
    bool changed = changed_locked();
    xSemaphoreGive(s_lock);

    if (changed) {
        if (st == DOOR_OPEN || st == DOOR_CLOSED) {
            settings_save_door_state(st);
        }
        notify();
    }
}

esp_err_t control_init(void)
{
    const int gpios[] = BOARD_RELAY_GPIOS;
#ifdef CONFIG_RC_RELAY_ACTIVE_HIGH
    const bool active_high = true;
#else
    const bool active_high = false;
#endif
    relay_hw_cfg_t hw = {.count = BOARD_RELAY_COUNT, .active_high = active_high};
    for (int i = 0; i < BOARD_RELAY_COUNT; i++) {
        hw.gpio[i] = gpios[i];
    }
    ESP_RETURN_ON_ERROR(relay_driver_init(&hw), TAG, "relay driver");

    s_lock = xSemaphoreCreateMutex();
    if (!s_lock) {
        return ESP_ERR_NO_MEM;
    }
    relay_logic_init(&s_relays, BOARD_RELAY_COUNT, CONFIG_RC_RELAY_DEAD_TIME_MS);
    door_cfg_t dc;
    door_cfg_defaults(&dc);
    door_logic_init(&s_door, &dc, DOOR_CLOSED, door_pulse, NULL);

    const esp_timer_create_args_t args = {.callback = tick_cb, .name = "ctl_tick"};
    ESP_RETURN_ON_ERROR(esp_timer_create(&args, &s_tick_timer), TAG, "timer");
    return ESP_OK;
}

void control_apply(const rc_relays_t *cfg, door_state_t initial)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t t = now_ms();
    relay_logic_all_off(&s_relays, t);
    relay_driver_apply(&s_relays);
    s_cfg = *cfg;

    for (uint8_t i = 0; i < BOARD_RELAY_COUNT; i++) {
        relay_logic_clear_partner(&s_relays, i);
        uint32_t max_on = 0;
        switch (cfg->ch[i].role) {
        case RC_ROLE_DOOR_OPEN:
        case RC_ROLE_DOOR_CLOSE:
            max_on = CONFIG_RC_MOMENTARY_MAX_ON_MS;
            break;
        case RC_ROLE_MOMENTARY:
            max_on = MOMENTARY_MAX_MS;
            break;
        default:
            break;
        }
        relay_logic_set_max_on(&s_relays, i, max_on);
    }
    s_open_ch = settings_door_channel(cfg, RC_ROLE_DOOR_OPEN);
    s_close_ch = settings_door_channel(cfg, RC_ROLE_DOOR_CLOSE);
    s_door_enabled = s_open_ch >= 0 && s_close_ch >= 0;
    if (s_door_enabled) {
        relay_logic_set_partner(&s_relays, (uint8_t)s_open_ch, (uint8_t)s_close_ch);
    }

    door_cfg_t dc;
    door_cfg_defaults(&dc);
    dc.pulse_ms = cfg->door.pulse_ms;
    dc.open_travel_ms = cfg->door.open_travel_s * 1000;
    dc.close_travel_ms = cfg->door.close_travel_s * 1000;
    dc.stop_mode = cfg->door.stop_mode;
    dc.has_closed_sensor = cfg->door.closed_sensor_gpio != RC_NO_GPIO;
    dc.has_open_sensor = cfg->door.open_sensor_gpio != RC_NO_GPIO;
    dc.closed_passes = cfg->door.closed_sensor_passes;
    dc.open_passes = cfg->door.open_sensor_passes;
    door_logic_init(&s_door, &dc, initial, door_pulse, NULL);
    sensor_setup(&s_closed_sensor, cfg->door.closed_sensor_gpio, cfg->door.closed_sensor_absent,
                 cfg->door.sensor_debounce_ms);
    sensor_setup(&s_open_sensor, cfg->door.open_sensor_gpio, cfg->door.open_sensor_absent,
                 cfg->door.sensor_debounce_ms);
    if (s_door_enabled && (dc.has_closed_sensor || dc.has_open_sensor)) {
        door_logic_sensors(&s_door, s_closed_sensor.reed.active, s_open_sensor.reed.active, t);
    }
    s_position = s_door.state == DOOR_OPEN ? 100 : 0;
    s_last_tick_ms = t;
    xSemaphoreGive(s_lock);

    if (!esp_timer_is_active(s_tick_timer)) {
        esp_timer_start_periodic(s_tick_timer, TICK_PERIOD_US);
    }
    if (s_door_enabled) {
        ESP_LOGI(TAG, "door OPEN=CH%d CLOSE=CH%d pulse %lu ms, opens in %lu s, closes in %lu s, sensors %s/%s, starts %s",
                 s_open_ch + 1, s_close_ch + 1, (unsigned long)dc.pulse_ms,
                 (unsigned long)cfg->door.open_travel_s, (unsigned long)cfg->door.close_travel_s,
                 dc.has_closed_sensor ? "closed" : "-",
                 dc.has_open_sensor ? "open" : "-", door_state_str(s_door.state));
    } else {
        ESP_LOGI(TAG, "no garage door configured");
    }
    notify();
}

void control_add_listener(control_listener_t fn)
{
    if (s_listener_count < MAX_LISTENERS) {
        s_listeners[s_listener_count++] = fn;
    }
}

door_err_t control_door(door_cmd_t cmd)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    door_err_t e = s_door_enabled ? door_logic_command(&s_door, cmd, now_ms()) : DOOR_ERR_BLOCKED;
    relay_driver_apply(&s_relays);
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "door command %s: %s", door_cmd_str(cmd), e == DOOR_OK ? "ok" : "refused");
    return e;
}

static const char *refusal(relay_err_t e, int partner)
{
    static char buf[80];
    switch (e) {
    case RELAY_ERR_INTERLOCK:
        snprintf(buf, sizeof(buf), "Refused: relay %d is on (open and close are interlocked)", partner + 1);
        return buf;
    case RELAY_ERR_DEADTIME:
        snprintf(buf, sizeof(buf), "Refused: relay %d switched off under %d ms ago", partner + 1,
                 CONFIG_RC_RELAY_DEAD_TIME_MS);
        return buf;
    case RELAY_ERR_BUSY:
        return "That relay is already pulsing";
    default:
        return relay_err_str(e);
    }
}

esp_err_t control_relay_test(int ch, const char *action, int ms, char *err, size_t err_len)
{
    if (ch < 1 || ch > BOARD_RELAY_COUNT) {
        snprintf(err, err_len, "No such relay");
        return ESP_ERR_INVALID_STATE;
    }
    int i = ch - 1;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    rc_role_t role = s_cfg.ch[i].role;
    bool is_door = role == RC_ROLE_DOOR_OPEN || role == RC_ROLE_DOOR_CLOSE;
    int partner = s_relays.cfg[i].partner;
    relay_err_t e = RELAY_OK;
    esp_err_t ret = ESP_OK;

    if (strcmp(action, "pulse") == 0) {
        int def = is_door ? (int)s_cfg.door.pulse_ms
                          : role == RC_ROLE_MOMENTARY ? (int)s_cfg.ch[i].pulse_ms : UNUSED_PULSE_MS;
        int len = ms < 0 ? def : ms;
        int max = is_door ? DOOR_TEST_MAX_MS : MOMENTARY_MAX_MS;
        if (len < 50 || len > max) {
            snprintf(err, err_len, "Pulse must be 50 to %d ms", max);
            ret = ESP_ERR_INVALID_STATE;
        } else {
            e = relay_logic_pulse(&s_relays, (uint8_t)i, (uint32_t)len, now_ms());
        }
    } else if (strcmp(action, "on") == 0 || strcmp(action, "off") == 0) {
        if (is_door || role == RC_ROLE_MOMENTARY) {
            snprintf(err, err_len, "This relay only pulses");
            ret = ESP_ERR_INVALID_STATE;
        } else if (action[1] == 'n') {
            e = relay_logic_on(&s_relays, (uint8_t)i, now_ms());
        } else {
            e = relay_logic_off(&s_relays, (uint8_t)i, now_ms());
        }
    } else {
        snprintf(err, err_len, "Unknown action");
        ret = ESP_ERR_INVALID_ARG;
    }
    relay_driver_apply(&s_relays);
    xSemaphoreGive(s_lock);

    if (ret == ESP_OK && e != RELAY_OK) {
        snprintf(err, err_len, "%s", refusal(e, partner));
        ret = ESP_ERR_INVALID_STATE;
    }
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "relay test: CH%d %s", ch, action);
    }
    return ret;
}

esp_err_t control_output_set(int ch, bool on)
{
    if (ch < 0 || ch >= BOARD_RELAY_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    rc_role_t role = s_cfg.ch[ch].role;
    relay_err_t e = RELAY_ERR_ARG;
    if (role == RC_ROLE_SWITCH || role == RC_ROLE_LIGHT) {
        e = on ? relay_logic_on(&s_relays, (uint8_t)ch, now_ms()) : relay_logic_off(&s_relays, (uint8_t)ch, now_ms());
        relay_driver_apply(&s_relays);
    }
    xSemaphoreGive(s_lock);
    return e == RELAY_OK ? ESP_OK : ESP_ERR_INVALID_STATE;
}

esp_err_t control_output_pulse(int ch)
{
    if (ch < 0 || ch >= BOARD_RELAY_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    relay_err_t e = RELAY_ERR_ARG;
    if (s_cfg.ch[ch].role == RC_ROLE_MOMENTARY) {
        e = relay_logic_pulse(&s_relays, (uint8_t)ch, s_cfg.ch[ch].pulse_ms, now_ms());
        relay_driver_apply(&s_relays);
    }
    xSemaphoreGive(s_lock);
    return e == RELAY_OK ? ESP_OK : ESP_ERR_INVALID_STATE;
}

void control_get_status(control_status_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    out->relay_count = s_relays.count;
    for (uint8_t i = 0; i < RELAY_MAX_CHANNELS; i++) {
        out->relay_on[i] = (i < s_relays.count) && s_relays.st[i].on;
    }
    out->door_enabled = s_door_enabled;
    out->door_state = s_door.state;
    out->door_target = s_door.target;
    out->door_obstruction = s_door.obstruction;
    out->door_position = (uint8_t)(s_position + 0.5f);
    out->door_sensors = s_door.cfg.has_closed_sensor || s_door.cfg.has_open_sensor;
    out->door_closed_sensor_fitted = s_door.cfg.has_closed_sensor;
    out->door_closed_sensor_contact = sensor_contact(&s_closed_sensor);
    out->door_open_sensor_fitted = s_door.cfg.has_open_sensor;
    out->door_open_sensor_contact = sensor_contact(&s_open_sensor);
    out->door_open_ch = s_open_ch;
    out->door_close_ch = s_close_ch;
    xSemaphoreGive(s_lock);
}

static relay_err_t locked_relay_op(relay_err_t (*op)(relay_logic_t *, uint8_t, uint32_t), uint8_t ch)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    relay_err_t e = op(&s_relays, ch, now_ms());
    relay_driver_apply(&s_relays);
    xSemaphoreGive(s_lock);
    return e;
}

relay_err_t control_relay_on(uint8_t ch)
{
    return locked_relay_op(relay_logic_on, ch);
}

relay_err_t control_relay_off(uint8_t ch)
{
    return locked_relay_op(relay_logic_off, ch);
}

relay_err_t control_relay_pulse(uint8_t ch, uint32_t ms)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    relay_err_t e = relay_logic_pulse(&s_relays, ch, ms, now_ms());
    relay_driver_apply(&s_relays);
    xSemaphoreGive(s_lock);
    return e;
}

void control_all_off(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    relay_logic_all_off(&s_relays, now_ms());
    relay_driver_apply(&s_relays);
    xSemaphoreGive(s_lock);
}
