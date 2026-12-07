#include "homekit_bridge.h"
#include <hap.h>
#include <hap_apple_servs.h>
esp_err_t homekit_bridge_probe(void)
{
    hap_cfg_t cfg;
    hap_get_config(&cfg);
    hap_set_config(&cfg);
    hap_serv_t *s = hap_serv_garage_door_opener_create(0, 0, false);
    return s ? ESP_OK : ESP_FAIL;
}
