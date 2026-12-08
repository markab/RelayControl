/*
 * net: Wi-Fi station, the setup network, scanning, the controller's .local name and
 * network time.
 *
 * Matter shares the Wi-Fi: it reads and writes the station credentials esp_wifi keeps,
 * and reconnects too. net_init must run before esp_matter::start, so the network
 * interfaces exist when Matter looks for them.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char ssid[33];
    bool connected;
    char ip[16];
    int rssi;
    bool ap_active;
    char ap_ssid[33];
    char error[80]; /* why joining the network failed, or "" */
} net_status_t;

typedef struct {
    char ssid[33];
    int rssi;
    bool secure;
} net_ap_t;

/* Interfaces, Wi-Fi driver and events. Starts the setup network if no Wi-Fi is set. */
esp_err_t net_init(const char *hostname);

/* mDNS name and web service, and network time. After esp_matter::start. */
void net_start_services(const char *hostname, const char *instance_name);

bool net_provisioned(void);
/* The setup network, for minutes (0: until Wi-Fi is set and connected, then 15 more). */
esp_err_t net_setup_ap_start(uint32_t minutes);
void net_setup_ap_stop(void);

void net_get_status(net_status_t *out);
/* Blocking scan (a few seconds). Strongest first, one entry per name. Returns the count. */
/* Networks found, strongest first; -1 if the radio couldn't scan (try again). */
int net_scan(net_ap_t *out, int max);
/* Called with true before a scan and false after it. Matter registers one that stops
 * its own reconnect attempts meanwhile, which otherwise cut the scan short. */
typedef void (*net_scan_hook_t)(bool scanning);
void net_set_scan_hook(net_scan_hook_t hook);
/* USB console: the saved network, why it last failed, and everything a scan hears
 * (signal, channel, security, access point). */
void net_print_wifi(void);
/* USB console: prints the saved station config, then one connection attempt with
 * Matter's and net's own retries paused, and its result. channel 0 searches as
 * configured; 1-13 tries only that channel. plain tries with only the name and password
 * set, every other station setting left at the driver's default. pin_ap joins the
 * strongest access point a scan hears with the saved name, by address and channel.
 * no_wpa3_compat turns off ESP-IDF 6's WPA3 compatible mode (RSN override). */
void net_test_join(uint8_t channel, bool plain, bool pin_ap, bool no_wpa3_compat);
/* USB console: Wi-Fi modem power save (on by default; Bluetooth needs it on). */
void net_set_power_save(bool on);
/* Saves and connects. password NULL keeps the saved one if ssid is unchanged. Blocks
 * for up to about 5 s while a connection attempt finishes: not from the esp_timer task. */
esp_err_t net_set_wifi(const char *ssid, const char *password);
esp_err_t net_set_hostname(const char *hostname, const char *instance_name);
/* Forgets the Wi-Fi network (factory reset). */
void net_forget_wifi(void);
/* Forgets the saved network only, and keeps the setup network on until a new one
 * joins. Blocks up to about 5 s. */
esp_err_t net_forget_network(void);

/* Station has an address, or the setup network is up: the self-test's "network ready". */
bool net_ready(void);
/* True if addr (IPv4, network byte order) is a client on the setup network while it's on. */
bool net_is_setup_client(uint32_t addr);
/* The clock has been set from the network (needed to check HTTPS certificates). */
bool net_time_valid(void);

#ifdef __cplusplus
}
#endif
