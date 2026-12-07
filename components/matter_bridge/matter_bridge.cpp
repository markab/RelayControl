#include "matter_bridge.h"

#include <string.h>

/* Placeholder until the bridge is built: Matter reported as off. */
esp_err_t matter_bridge_start(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

void matter_bridge_info(matter_info_t *out)
{
    memset(out, 0, sizeof(*out));
}

esp_err_t matter_bridge_open_window(void)
{
    return ESP_ERR_INVALID_STATE;
}

esp_err_t matter_bridge_remove_fabric(int fabric_index)
{
    return ESP_ERR_NOT_FOUND;
}

void matter_bridge_set_allow_open(bool allow)
{
}
