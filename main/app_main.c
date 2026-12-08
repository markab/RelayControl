/*
 * RelayControl: garage door controller for the Waveshare ESP32-S3-Relay-6CH.
 *
 * Start-up order matters:
 *   1. relays off, before anything else;
 *   2. NVS, the per-device identity and the saved settings, then the door and relays;
 *   3. Wi-Fi (net_init creates the netifs and esp_wifi, which Matter then reuses);
 *   4. Matter and HomeKit, then mDNS for the web page, then the web server;
 *   5. the update self-test, the status LED and BOOT button, and the USB console.
 */
#include <inttypes.h>
#include <stdio.h>

#include "board.h"
#include "console_cmds.h"
#include "control.h"
#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_console.h"
#include "esp_heap_caps.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "homekit_bridge.h"
#include "identity.h"
#include "indicators.h"
#include "matter_bridge.h"
#include "net.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "settings.h"
#include "web_ui.h"

static const char *TAG = "main";

#define SELF_TEST_S 120
#define BOOT_HOLD_MS 5000
#define BOOT_FORGET_MS 10000
#define SETUP_AP_MINUTES 15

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

/* A newly installed image must show it works (network and web page up) within two
 * minutes, or the bootloader goes back to the previous one. */
static void self_test_task(void *arg)
{
    for (int i = 0; i < SELF_TEST_S; i++) {
        if (net_ready() && web_ui_running()) {
            esp_ota_mark_app_valid_cancel_rollback();
            ESP_LOGI(TAG, "self-test passed: this firmware is kept");
            vTaskDelete(NULL);
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    ESP_LOGE(TAG, "self-test failed: going back to the previous firmware");
    esp_ota_mark_app_invalid_rollback_and_reboot();
    vTaskDelete(NULL);
}

static void start_self_test(void)
{
    esp_ota_img_states_t st;
    const esp_partition_t *run = esp_ota_get_running_partition();
    if (esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGW(TAG, "new firmware: self-test for up to %d s", SELF_TEST_S);
        xTaskCreate(self_test_task, "self_test", 3072, NULL, 4, NULL);
    }
}

/* Memory watch: logs each new low of free memory, 2 KB at a time once start-up has
 * settled, so the log shows what was going on when memory ran shortest. */
#define MEM_WATCH_AFTER_TICKS 200 /* 10 s of 50 ms ticks */
#define MEM_WATCH_STEP (2 * 1024)

static void mem_watch(uint32_t tick)
{
    static size_t reported;
    if (tick < MEM_WATCH_AFTER_TICKS) {
        return;
    }
    size_t low = esp_get_minimum_free_heap_size();
    if (reported && low + MEM_WATCH_STEP > reported) {
        return;
    }
    if (reported) {
        ESP_LOGW("mem", "new low: %u KB (free now %u KB, largest block %u KB)", (unsigned)(low / 1024),
                 (unsigned)(esp_get_free_heap_size() / 1024),
                 (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) / 1024));
    } else {
        ESP_LOGI("mem", "after start-up: low %u KB, free %u KB", (unsigned)(low / 1024),
                 (unsigned)(esp_get_free_heap_size() / 1024));
    }
    reported = low;
}

/* A failed allocation, which is what running out of memory looks like. Plain ROM
 * printing: this can run where logging isn't safe. */
static void alloc_failed(size_t size, uint32_t caps, const char *function)
{
    esp_rom_printf("mem: couldn't allocate %u bytes (caps 0x%x) in %s; largest block %u\n", (unsigned)size,
                   (unsigned)caps, function ? function : "?",
                   (unsigned)heap_caps_get_largest_free_block(caps));
}

/* Status LED and BOOT button. BOOT held for 5 s starts the setup network for 15 minutes
 * (one high beep); held on to 10 s it also forgets the saved Wi-Fi, keeping the setup
 * network on until a new one joins (two low beeps). The admin password and pairings stay.
 *   blue blink: setup network on    amber: no Wi-Fi    dim green: connected */
static void status_task(void *arg)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << BOARD_GPIO_BOOT_BTN,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&io);
    uint32_t held = 0, tick = 0;
    bool fired = false, forgot = false;
    for (;; tick++) {
        vTaskDelay(pdMS_TO_TICKS(50));
        if (gpio_get_level(BOARD_GPIO_BOOT_BTN) == 0) {
            held += 50;
            if (held >= BOOT_HOLD_MS && !fired) {
                fired = true;
                ESP_LOGW(TAG, "BOOT held: setup network on for %d minutes", SETUP_AP_MINUTES);
                indicators_beep(2700, 150);
                net_setup_ap_start(SETUP_AP_MINUTES);
            }
            if (held >= BOOT_FORGET_MS && !forgot) {
                forgot = true;
                ESP_LOGW(TAG, "BOOT held: forgetting the saved Wi-Fi");
                indicators_beep(1800, 120);
                vTaskDelay(pdMS_TO_TICKS(220));
                indicators_beep(1800, 120);
                net_forget_network();
            }
        } else {
            held = 0;
            fired = forgot = false;
        }
        if (tick % 10 == 0) {
            mem_watch(tick);
        }
        if (tick % 10 || indicators_identifying()) {
            continue;
        }
        net_status_t n;
        net_get_status(&n);
        if (n.ap_active) {
            bool on = (tick / 10) % 2;
            indicators_led(0, 0, on ? 24 : 0);
        } else if (!n.connected) {
            indicators_led(24, 10, 0);
        } else {
            indicators_led(0, 6, 0);
        }
    }
}

static void print_setup_info(const rc_settings_t *cfg)
{
    const rc_identity_t *id = identity_get();
    printf("\n"
           "RelayControl %s  \"%s\"\n"
           "  web page:       http://%s.local\n"
           "  setup network:  RelayControl-%s  password %s  (http://192.168.4.1)\n"
           "  HomeKit code:   %s\n"
           "  Matter:         passcode %08" PRIu32 ", discriminator %u\n"
           "  Hold BOOT 5 s for the setup network, 10 s to also forget the Wi-Fi.\n\n",
           esp_app_get_description()->version, cfg->name, cfg->hostname, id->suffix, id->ap_password,
           id->hap_setup_code, id->matter_passcode, id->matter_discriminator);
}

void app_main(void)
{
    /* Relays first: drive every output to its safe (off) level before anything else. */
    ESP_ERROR_CHECK(control_init());
    heap_caps_register_failed_alloc_callback(alloc_failed);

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
        indicators_led(8, 8, 8);
        indicators_beep(2700, 80);
    }

    ESP_ERROR_CHECK(net_init(cfg.hostname));
    if (matter_bridge_start() != ESP_OK) {
        ESP_LOGW(TAG, "Matter is off");
    }
    if (homekit_bridge_start() != ESP_OK) {
        ESP_LOGW(TAG, "HomeKit is off");
    }
    net_start_services(cfg.hostname, cfg.name);
    web_ui_start();

    start_self_test();
    xTaskCreate(status_task, "status", 3072, NULL, 3, NULL);
    print_setup_info(&cfg);
    start_console();
}
