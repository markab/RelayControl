/*
 * RelayControl: garage door controller for the Waveshare ESP32-S3-Relay-6CH.
 *
 * Phase 1 (bring-up): relays, door logic, LED/buzzer and a serial console.
 * Wi-Fi, web UI, HomeKit and Matter are added in later phases (docs/PLAN.md).
 */
#include "console_cmds.h"
#include "control.h"
#include "esp_console.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "homekit_bridge.h"
#include "identity.h"
#include "indicators.h"
#include "matter_bridge.h"
#include "net.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "settings.h"

static const char *TAG = "main";

static void start_console(void)
{
    esp_console_repl_t *repl = NULL;
    esp_console_repl_config_t repl_cfg = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_cfg.prompt = "relay> ";
    ESP_ERROR_CHECK(esp_console_register_help_command());
    console_cmds_register();

#if defined(CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG)
    esp_console_dev_usb_serial_jtag_config_t hw = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_usb_serial_jtag(&hw, &repl_cfg, &repl));
#elif defined(CONFIG_ESP_CONSOLE_USB_CDC)
    esp_console_dev_usb_cdc_config_t hw = ESP_CONSOLE_DEV_CDC_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_usb_cdc(&hw, &repl_cfg, &repl));
#else
    esp_console_dev_uart_config_t hw = ESP_CONSOLE_DEV_UART_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_console_new_repl_uart(&hw, &repl_cfg, &repl));
#endif
    ESP_ERROR_CHECK(esp_console_start_repl(repl));
}

void app_main(void)
{
    /* Relays first: drive every output to its safe (off) level before anything else. */
    ESP_ERROR_CHECK(control_init());

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    ESP_ERROR_CHECK(identity_init());
    ESP_ERROR_CHECK(settings_init());
    rc_settings_t cfg;
    settings_get(&cfg);
    control_apply(&cfg.relays, settings_load_door_state());

    if (indicators_init() == ESP_OK) {
        indicators_led(0, 8, 0);
        indicators_beep(2700, 80);
    }

    /* Bring-up build has nothing that can fail later, so accept this image now.
     * From phase 4 this moves behind a self-test (Wi-Fi + web server up). */
    esp_ota_mark_app_valid_cancel_rollback();

    ESP_ERROR_CHECK(net_init(cfg.hostname));
    matter_bridge_probe();
    homekit_bridge_probe();
    net_start_services(cfg.hostname, cfg.name);
    ESP_LOGI(TAG, "RelayControl ready. Type 'help' on the console.");
    start_console();
}
