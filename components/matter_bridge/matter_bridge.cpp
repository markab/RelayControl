#include "matter_bridge.h"
#include <esp_matter.h>
using namespace esp_matter;
esp_err_t matter_bridge_probe(void)
{
    node::config_t cfg;
    node_t *n = node::create(&cfg, nullptr, nullptr);
    endpoint::window_covering::config_t wc;
    endpoint::window_covering::create(n, &wc, ENDPOINT_FLAG_NONE, nullptr);
    return n ? ESP_OK : ESP_FAIL;
}
