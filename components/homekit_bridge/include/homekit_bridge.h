/*
 * homekit_bridge: the controller in Apple Home over native HomeKit (HAP), with
 * esp-homekit-sdk: a Garage Door Opener for the door, and a Switch or Lightbulb for each
 * relay with that role. Setup code and setup ID come from identity.h.
 */
#pragma once
#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool running;
    bool paired;
    int controllers;
    char setup_code[11]; /* "XXX-XX-XXX" */
    char setup_uri[32];  /* "X-HM://..." */
} homekit_info_t;

/* Builds the accessory from the saved settings and starts HAP. After net_init. */
esp_err_t homekit_bridge_start(void);
void homekit_bridge_info(homekit_info_t *out);
/* An unpaired accessory stops advertising after 10 minutes (HAP spec): this reopens
 * pairing for another 10. Does nothing if it is paired or still open. */
void homekit_bridge_open_pairing(void);
/* Removes every pairing; HAP restarts the controller about a second later. */
void homekit_bridge_reset_pairings(void);

#ifdef __cplusplus
}
#endif
