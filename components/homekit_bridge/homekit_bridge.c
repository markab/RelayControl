#include "homekit_bridge.h"

#include <string.h>

/* Placeholder until the bridge is built: HomeKit reported as off. */
esp_err_t homekit_bridge_start(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

void homekit_bridge_info(homekit_info_t *out)
{
    memset(out, 0, sizeof(*out));
}

void homekit_bridge_reset_pairings(void)
{
}
