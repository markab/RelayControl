/*
 * Linker wraps (see CMakeLists.txt) so Matter and HomeKit can share one mDNS responder.
 *
 * mdns_init: both stacks call it, and the second call fails with "already initialised",
 * which stops that stack advertising. The first call initialises; later ones succeed.
 *
 * mdns_hostname_set: Matter sets its own host name (from the MAC), which its records
 * need. HomeKit then sets "MyHost". Ignore HomeKit's; HomeKit's records use Matter's
 * host, which resolves to the same addresses. The controller's own name
 * (relaycontrol-xxxx.local) is a delegated host added by net.c.
 */
#include <stdbool.h>
#include <string.h>

#include "esp_err.h"
#include "esp_log.h"

esp_err_t __real_mdns_init(void);
esp_err_t __real_mdns_hostname_set(const char *hostname);

static bool s_mdns_up;

esp_err_t __wrap_mdns_init(void)
{
    if (s_mdns_up) {
        return ESP_OK;
    }
    esp_err_t err = __real_mdns_init();
    s_mdns_up = err == ESP_OK;
    return err;
}

esp_err_t __wrap_mdns_hostname_set(const char *hostname)
{
    if (hostname && strcmp(hostname, "MyHost") == 0) {
        return ESP_OK;
    }
    return __real_mdns_hostname_set(hostname);
}
