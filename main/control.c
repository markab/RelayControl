#include "control.h"

#include "board.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "relay_driver.h"
#include "sdkconfig.h"

static const char *TAG = "control";

#define TICK_PERIOD_US (10 * 1000)

static SemaphoreHandle_t s_lock;
static relay_logic_t s_relays;
static door_logic_t s_door;
static uint8_t s_open_ch, s_close_ch;
static esp_timer_handle_t s_tick_timer;
static door_state_t s_last_logged_state;

static inline uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* Called by door_logic with s_lock held. */
static bool door_pulse(void *ctx, door_input_t input, uint32_t ms)
{
    (void)ctx;
    uint8_t ch = (input == DOOR_INPUT_OPEN) ? s_open_ch : s_close_ch;
    relay_err_t e = relay_logic_pulse(&s_relays, ch, ms, now_ms());
    if (e != RELAY_OK) {
        ESP_LOGW(TAG, "door pulse on CH%u refused: %s", ch + 1, relay_err_str(e));
        return false;
    }
    ESP_LOGI(TAG, "door: pulse %s input (CH%u) for %lu ms",
             input == DOOR_INPUT_OPEN ? "OPEN" : "CLOSE", ch + 1, (unsigned long)ms);
    return true;
}

static void tick_cb(void *arg)
{
    (void)arg;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t t = now_ms();
    door_logic_tick(&s_door, t);
    relay_logic_tick(&s_relays, t);
    relay_driver_apply(&s_relays);
    door_state_t st = s_door.state;
    xSemaphoreGive(s_lock);

    if (st != s_last_logged_state) {
        ESP_LOGI(TAG, "door: %s -> %s", door_state_str(s_last_logged_state), door_state_str(st));
        s_last_logged_state = st;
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

    s_open_ch = CONFIG_RC_DOOR_OPEN_CHANNEL - 1;
    s_close_ch = CONFIG_RC_DOOR_CLOSE_CHANNEL - 1;

    relay_logic_init(&s_relays, BOARD_RELAY_COUNT, CONFIG_RC_RELAY_DEAD_TIME_MS);
    if (s_open_ch != s_close_ch) {
        relay_logic_set_partner(&s_relays, s_open_ch, s_close_ch);
    }
    relay_logic_set_max_on(&s_relays, s_open_ch, CONFIG_RC_MOMENTARY_MAX_ON_MS);
    relay_logic_set_max_on(&s_relays, s_close_ch, CONFIG_RC_MOMENTARY_MAX_ON_MS);

    door_cfg_t dc;
    door_cfg_defaults(&dc);
    dc.pulse_ms = CONFIG_RC_DOOR_PULSE_MS;
    dc.travel_ms = CONFIG_RC_DOOR_TRAVEL_MS;
    /* TODO(phase 2): restore the last state and door settings from NVS. */
    door_logic_init(&s_door, &dc, DOOR_CLOSED, door_pulse, NULL);
    s_last_logged_state = s_door.state;

    const esp_timer_create_args_t args = {.callback = tick_cb, .name = "ctl_tick"};
    ESP_RETURN_ON_ERROR(esp_timer_create(&args, &s_tick_timer), TAG, "timer");
    ESP_RETURN_ON_ERROR(esp_timer_start_periodic(s_tick_timer, TICK_PERIOD_US), TAG, "timer");

    ESP_LOGI(TAG, "door OPEN=CH%u CLOSE=CH%u pulse=%d ms travel=%d ms", s_open_ch + 1,
             s_close_ch + 1, CONFIG_RC_DOOR_PULSE_MS, CONFIG_RC_DOOR_TRAVEL_MS);
    return ESP_OK;
}

static relay_err_t locked_relay_op(relay_err_t (*op)(relay_logic_t *, uint8_t, uint32_t),
                                   uint8_t ch)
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

door_err_t control_door(door_cmd_t cmd)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    door_err_t e = door_logic_command(&s_door, cmd, now_ms());
    relay_driver_apply(&s_relays);
    xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "door command %s: %s", door_cmd_str(cmd), e == DOOR_OK ? "ok" : "refused");
    return e;
}

void control_get_status(control_status_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    out->relay_count = s_relays.count;
    for (uint8_t i = 0; i < RELAY_MAX_CHANNELS; i++) {
        out->relay_on[i] = (i < s_relays.count) && s_relays.st[i].on;
    }
    out->door_state = s_door.state;
    out->door_target = s_door.target;
    out->door_obstruction = s_door.obstruction;
    out->door_open_ch = s_open_ch;
    out->door_close_ch = s_close_ch;
    xSemaphoreGive(s_lock);
}
