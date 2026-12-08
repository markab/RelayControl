/*
 * Linker wraps (see CMakeLists.txt) so Matter and HomeKit can share one mDNS responder.
 *
 * mdns_init: both stacks call it, and the second call fails with "already initialised",
 * which stops that stack advertising. The first call initialises; later ones succeed.
 *
 * mdns_hostname_set: Matter's records need its own host name, the Wi-Fi MAC in hex
 * (D8BFC0678E24.local, say). HomeKit asks for "MyHost": set Matter's name instead, so
 * both stacks share one host. That also covers start-up once Matter is paired: Matter
 * then sets its name only when Wi-Fi is up, after HomeKit has announced, and without a
 * host name the responder refuses HomeKit's service (silently), so Apple Home lost the
 * controller. The controller's own name (relaycontrol-xxxx.local) is a delegated host
 * added by net.c.
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_mac.h"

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

static bool s_host_set;

esp_err_t __wrap_mdns_hostname_set(const char *hostname)
{
    if (hostname && strcmp(hostname, "MyHost") == 0) {
        if (s_host_set) {
            return ESP_OK; /* Matter's name is already in place */
        }
        /* The name Matter will set (its MakeHostName): the 6-byte MAC, upper-case hex. */
        uint8_t mac[6];
        static char name[13];
        if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
            return ESP_FAIL;
        }
        snprintf(name, sizeof(name), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        hostname = name;
    }
    esp_err_t err = __real_mdns_hostname_set(hostname);
    s_host_set = s_host_set || err == ESP_OK;
    return err;
}
