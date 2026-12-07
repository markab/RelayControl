#include "relay_driver.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"

static const char *TAG = "relay_drv";
static relay_hw_cfg_t s_hw;
static bool s_ready;

static inline uint32_t level_for(bool on)
{
    return (on == s_hw.active_high) ? 1 : 0;
}

void relay_driver_force_all_off(void)
{
    for (uint8_t i = 0; i < s_hw.count; i++) {
        gpio_set_level(s_hw.gpio[i], level_for(false));
    }
}

static void on_shutdown(void)
{
    relay_driver_force_all_off();
}

esp_err_t relay_driver_init(const relay_hw_cfg_t *hw)
{
    if (!hw || hw->count == 0 || hw->count > RELAY_MAX_CHANNELS) {
        return ESP_ERR_INVALID_ARG;
    }
    s_hw = *hw;
    for (uint8_t i = 0; i < s_hw.count; i++) {
        /* Latch the inactive level before the pin becomes an output, so it never glitches on. */
        gpio_set_level(s_hw.gpio[i], level_for(false));
        gpio_config_t io = {
            .pin_bit_mask = 1ULL << s_hw.gpio[i],
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        esp_err_t err = gpio_config(&io);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "gpio_config(%d) failed: %s", s_hw.gpio[i], esp_err_to_name(err));
            return err;
        }
        gpio_set_level(s_hw.gpio[i], level_for(false));
    }
    esp_register_shutdown_handler(on_shutdown);
    s_ready = true;
    ESP_LOGI(TAG, "%u relays initialised, all off (active %s)", s_hw.count,
             s_hw.active_high ? "high" : "low");
    return ESP_OK;
}

void relay_driver_apply(const relay_logic_t *l)
{
    if (!s_ready) {
        return;
    }
    for (uint8_t i = 0; i < s_hw.count && i < l->count; i++) {
        gpio_set_level(s_hw.gpio[i], level_for(l->st[i].on));
    }
}
