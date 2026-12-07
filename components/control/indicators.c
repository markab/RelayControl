#include "indicators.h"

#include "board.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "led_strip.h"

static const char *TAG = "indicators";

#define BUZZER_MODE LEDC_LOW_SPEED_MODE
#define BUZZER_TIMER LEDC_TIMER_0
#define BUZZER_CHANNEL LEDC_CHANNEL_0
#define BUZZER_DUTY_HALF 512 /* 10-bit resolution */

static led_strip_handle_t s_strip;
static esp_timer_handle_t s_beep_off;
static volatile bool s_identifying;

static void beep_off_cb(void *arg)
{
    (void)arg;
    ledc_set_duty(BUZZER_MODE, BUZZER_CHANNEL, 0);
    ledc_update_duty(BUZZER_MODE, BUZZER_CHANNEL);
}

esp_err_t indicators_init(void)
{
    led_strip_config_t strip_cfg = {
        .strip_gpio_num = BOARD_GPIO_RGB_LED,
        .max_leds = 1,
        .led_model = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
    };
    led_strip_rmt_config_t rmt_cfg = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
    };
    ESP_RETURN_ON_ERROR(led_strip_new_rmt_device(&strip_cfg, &rmt_cfg, &s_strip), TAG, "led");
    led_strip_clear(s_strip);

    ledc_timer_config_t tcfg = {
        .speed_mode = BUZZER_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = BUZZER_TIMER,
        .freq_hz = 2700,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_RETURN_ON_ERROR(ledc_timer_config(&tcfg), TAG, "buzzer timer");
    ledc_channel_config_t ccfg = {
        .gpio_num = BOARD_GPIO_BUZZER,
        .speed_mode = BUZZER_MODE,
        .channel = BUZZER_CHANNEL,
        .timer_sel = BUZZER_TIMER,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_RETURN_ON_ERROR(ledc_channel_config(&ccfg), TAG, "buzzer channel");

    const esp_timer_create_args_t args = {.callback = beep_off_cb, .name = "beep_off"};
    ESP_RETURN_ON_ERROR(esp_timer_create(&args, &s_beep_off), TAG, "beep timer");
    return ESP_OK;
}

void indicators_led(uint8_t r, uint8_t g, uint8_t b)
{
    if (!s_strip) {
        return;
    }
    led_strip_set_pixel(s_strip, 0, r, g, b);
    led_strip_refresh(s_strip);
}

void indicators_beep(uint32_t freq_hz, uint32_t ms)
{
    if (!s_beep_off || freq_hz < 100 || freq_hz > 10000 || ms == 0) {
        return;
    }
    esp_timer_stop(s_beep_off);
    ledc_set_freq(BUZZER_MODE, BUZZER_TIMER, freq_hz);
    ledc_set_duty(BUZZER_MODE, BUZZER_CHANNEL, BUZZER_DUTY_HALF);
    ledc_update_duty(BUZZER_MODE, BUZZER_CHANNEL);
    esp_timer_start_once(s_beep_off, (uint64_t)ms * 1000);
}

static void identify_task(void *arg)
{
    (void)arg;
    for (int i = 0; i < 5; i++) {
        indicators_led(0, 0, 64);
        indicators_beep(2700, 120);
        vTaskDelay(pdMS_TO_TICKS(250));
        indicators_led(0, 0, 0);
        vTaskDelay(pdMS_TO_TICKS(250));
    }
    indicators_led(0, 8, 0);
    s_identifying = false;
    vTaskDelete(NULL);
}

void indicators_identify(void)
{
    if (s_identifying) {
        return;
    }
    s_identifying = true;
    if (xTaskCreate(identify_task, "identify", 2560, NULL, 3, NULL) != pdPASS) {
        s_identifying = false;
        ESP_LOGW(TAG, "identify task not started");
    }
}

bool indicators_identifying(void)
{
    return s_identifying;
}
