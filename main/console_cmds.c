/* Serial console commands for board bring-up and bench testing. Type "help". */
#include "console_cmds.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "control.h"
#include "esp_app_desc.h"
#include "esp_chip_info.h"
#include "esp_console.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_mac.h"
#include "esp_system.h"
#include "indicators.h"
#include "net.h"

static int parse_channel(const char *s)
{
    char *end;
    long ch = strtol(s, &end, 10);
    if (*end != '\0' || ch < 1 || ch > RELAY_MAX_CHANNELS) {
        return -1;
    }
    return (int)ch - 1;
}

static int report(relay_err_t e)
{
    printf("%s\n", relay_err_str(e));
    return e == RELAY_OK ? 0 : 1;
}

static int cmd_relay(int argc, char **argv)
{
    if (argc < 3) {
        printf("usage: relay <1-6> on|off|pulse [ms]\n");
        return 1;
    }
    int ch = parse_channel(argv[1]);
    if (ch < 0) {
        printf("channel must be 1-6\n");
        return 1;
    }
    if (strcmp(argv[2], "on") == 0) {
        return report(control_relay_on(ch));
    }
    if (strcmp(argv[2], "off") == 0) {
        return report(control_relay_off(ch));
    }
    if (strcmp(argv[2], "pulse") == 0) {
        long ms = argc > 3 ? strtol(argv[3], NULL, 10) : 500;
        if (ms <= 0 || ms > 10000) {
            printf("pulse ms must be 1-10000\n");
            return 1;
        }
        return report(control_relay_pulse(ch, (uint32_t)ms));
    }
    printf("unknown action '%s'\n", argv[2]);
    return 1;
}

static int cmd_alloff(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    control_all_off();
    printf("all relays off\n");
    return 0;
}

static void print_status(void)
{
    control_status_t st;
    control_get_status(&st);
    if (!st.door_enabled) {
        printf("door: not set up (no open and close relays)\n");
    } else {
        printf("door: %s (target %s, ~%u%% open)%s  OPEN=CH%d CLOSE=CH%d%s\n", door_state_str(st.door_state),
               door_state_str(st.door_target), st.door_position, st.door_obstruction ? " OBSTRUCTION" : "",
               st.door_open_ch + 1, st.door_close_ch + 1, st.door_sensors ? " (sensors)" : "");
    }
    printf("relays:");
    for (uint8_t i = 0; i < st.relay_count; i++) {
        printf(" CH%u=%s", i + 1, st.relay_on[i] ? "ON" : "off");
    }
    printf("\n");
}

static int cmd_door(int argc, char **argv)
{
    if (argc < 2) {
        printf("usage: door open|close|stop|status\n");
        return 1;
    }
    door_cmd_t cmd;
    if (strcmp(argv[1], "open") == 0) {
        cmd = DOOR_CMD_OPEN;
    } else if (strcmp(argv[1], "close") == 0) {
        cmd = DOOR_CMD_CLOSE;
    } else if (strcmp(argv[1], "stop") == 0) {
        cmd = DOOR_CMD_STOP;
    } else if (strcmp(argv[1], "status") == 0) {
        print_status();
        return 0;
    } else {
        printf("unknown door command '%s'\n", argv[1]);
        return 1;
    }
    door_err_t e = control_door(cmd);
    print_status();
    return e == DOOR_OK ? 0 : 1;
}

static int cmd_status(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    print_status();
    return 0;
}

static int cmd_info(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    uint32_t flash = 0;
    esp_flash_get_size(NULL, &flash);
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    const esp_app_desc_t *app = esp_app_get_description();

    printf("firmware: %s %s (IDF %s)\n", app->project_name, app->version, app->idf_ver);
    printf("chip: ESP32-S3 rev %d.%d, %d cores, features:%s%s%s\n", chip.revision / 100,
           chip.revision % 100, chip.cores, (chip.features & CHIP_FEATURE_WIFI_BGN) ? " WiFi" : "",
           (chip.features & CHIP_FEATURE_BLE) ? " BLE" : "",
           (chip.features & CHIP_FEATURE_EMB_PSRAM) ? " embedded-PSRAM" : "");
    printf("flash: %lu MB\n", (unsigned long)(flash / (1024 * 1024)));
    printf("PSRAM in use: %u KB\n", (unsigned)(heap_caps_get_total_size(MALLOC_CAP_SPIRAM) / 1024));
    printf("free heap: %u KB (min %u KB, largest block %u KB)\n", (unsigned)(esp_get_free_heap_size() / 1024),
           (unsigned)(esp_get_minimum_free_heap_size() / 1024),
           (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) / 1024));
    printf("MAC: %02X:%02X:%02X:%02X:%02X:%02X  id: %02X%02X\n", mac[0], mac[1], mac[2], mac[3],
           mac[4], mac[5], mac[4], mac[5]);
    return 0;
}

static int cmd_wifi(int argc, char **argv)
{
    net_print_wifi();
    return 0;
}

static int cmd_identify(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    indicators_identify();
    return 0;
}

static int cmd_beep(int argc, char **argv)
{
    long hz = argc > 1 ? strtol(argv[1], NULL, 10) : 2700;
    long ms = argc > 2 ? strtol(argv[2], NULL, 10) : 200;
    indicators_beep((uint32_t)hz, (uint32_t)ms);
    return 0;
}

static int cmd_led(int argc, char **argv)
{
    if (argc < 4) {
        printf("usage: led <r> <g> <b>   (0-255)\n");
        return 1;
    }
    indicators_led((uint8_t)atoi(argv[1]), (uint8_t)atoi(argv[2]), (uint8_t)atoi(argv[3]));
    return 0;
}

static int cmd_restart(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    esp_restart();
    return 0;
}

/* Each task's stack headroom: the least free stack it has had since start-up. A big
 * number means its stack could be smaller, which frees that much memory. */
static int cmp_free(const void *a, const void *b)
{
    const TaskStatus_t *x = a, *y = b;
    return (int)x->usStackHighWaterMark - (int)y->usStackHighWaterMark;
}

static int cmd_tasks(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    UBaseType_t n = uxTaskGetNumberOfTasks() + 4;
    TaskStatus_t *t = calloc(n, sizeof(*t));
    if (!t) {
        printf("out of memory\n");
        return 1;
    }
    n = uxTaskGetSystemState(t, n, NULL);
    qsort(t, n, sizeof(*t), cmp_free);
    printf("%-16s %4s %10s\n", "task", "prio", "stack free");
    for (UBaseType_t i = 0; i < n; i++) {
        printf("%-16s %4u %10u\n", t[i].pcTaskName, (unsigned)t[i].uxCurrentPriority,
               (unsigned)t[i].usStackHighWaterMark);
    }
    printf("%u tasks; stack free is the least since start-up, in bytes\n", (unsigned)n);
    free(t);
    return 0;
}

void console_cmds_register(void)
{
    const esp_console_cmd_t cmds[] = {
        {.command = "relay", .help = "relay <1-6> on|off|pulse [ms]", .func = cmd_relay},
        {.command = "alloff", .help = "switch every relay off", .func = cmd_alloff},
        {.command = "door", .help = "door open|close|stop|status", .func = cmd_door},
        {.command = "status", .help = "door and relay state", .func = cmd_status},
        {.command = "info", .help = "firmware, chip, flash, heap, MAC", .func = cmd_info},
        {.command = "tasks", .help = "each task's least free stack since start-up", .func = cmd_tasks},
        {.command = "wifi", .help = "wifi: saved network, why it last failed, and what a scan hears", .func = cmd_wifi},
        {.command = "identify", .help = "blink the LED and beep", .func = cmd_identify},
        {.command = "beep", .help = "beep [hz] [ms]", .func = cmd_beep},
        {.command = "led", .help = "led <r> <g> <b>", .func = cmd_led},
        {.command = "restart", .help = "reboot", .func = cmd_restart},
    };
    for (size_t i = 0; i < sizeof(cmds) / sizeof(cmds[0]); i++) {
        ESP_ERROR_CHECK(esp_console_cmd_register(&cmds[i]));
    }
}
