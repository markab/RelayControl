/*
 * matter_bridge: the controller over Matter (esp-matter), for Alexa, Google Home and
 * SmartThings: the door as a Window Covering (or a Closure), and an On/Off endpoint for
 * each relay with a momentary, switch or light role. Passcode, discriminator and salt
 * come from identity.h.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define MATTER_BRIDGE_MAX_FABRICS 5

typedef struct {
    uint8_t index;
    uint16_t vendor_id;
    char label[33];
} matter_fabric_t;

typedef struct {
    bool running;
    bool commissioned;
    bool window_open;
    char manual_code[24];
    char qr_payload[40];
    int fabric_count;
    matter_fabric_t fabrics[MATTER_BRIDGE_MAX_FABRICS];
} matter_info_t;

/* Builds the endpoints from the saved settings and starts Matter. After net_init. */
esp_err_t matter_bridge_start(void);
void matter_bridge_info(matter_info_t *out);
/* A 15-minute pairing window, to add another app (multi-admin). */
esp_err_t matter_bridge_open_window(void);
/* ESP_ERR_NOT_FOUND if there is no such fabric. *restarting: it was the last one, so the
 * controller restarts in 3 s to bring back Bluetooth pairing. */
esp_err_t matter_bridge_remove_fabric(int fabric_index, bool *restarting);
void matter_bridge_set_allow_open(bool allow);

#ifdef __cplusplus
}
#endif
