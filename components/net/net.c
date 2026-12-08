#include "net.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/time.h>
#include <time.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "identity.h"
#include "mdns.h"

static const char *TAG = "net";

#define AP_GRACE_MINUTES 15
#define RECONNECT_DELAY_US (10 * 1000 * 1000)

static esp_netif_t *s_sta, *s_ap;
static SemaphoreHandle_t s_lock;
static bool s_connected;
static esp_ip4_addr_t s_ip;
static bool s_ap_active;
static bool s_ap_until_connected;
static char s_ap_ssid[33];
static esp_timer_handle_t s_ap_timer, s_reconnect_timer;
static bool s_services_started;
static char s_host[33], s_instance[65];
static bool s_delegate_added;
static net_scan_hook_t s_scan_hook;
static int s_matter_holds;  /* scans, saves and a busy setup network each hold Matter's retries */
static int s_ap_clients;    /* devices on the setup network */
static volatile bool s_sta_paused; /* no retries while someone uses the setup network */
static uint8_t s_fail_reason;
static volatile bool s_testing;        /* console "wifi join" is running */
static volatile uint8_t s_test_reason; /* its disconnect reason, 0 until one comes */ /* why the last attempt to join failed; 0 once connected */

/* What a failed join means, in the words the Wi-Fi tab shows. */
static const char *fail_text(uint8_t reason)
{
    switch (reason) {
    case 0:
        return "";
    case WIFI_REASON_NO_AP_FOUND:
        return "Network not found. It must be 2.4 GHz and in range.";
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
        return "The network's security isn't supported (it needs WPA2 or WPA3 Personal).";
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_MIC_FAILURE:
        return "Wrong password?";
    case WIFI_REASON_ASSOC_FAIL:
    case WIFI_REASON_CONNECTION_FAIL:
    case WIFI_REASON_ASSOC_TOOMANY:
        return "The access point refused the connection.";
    default:
        return "Couldn't connect.";
    }
}

/* How the station looks for its network. Check every channel and take the strongest
 * access point with the name (a home with several access points has one name on
 * several channels), and accept both WPA3 handshakes, as WPA3-only networks may
 * require hash-to-element. */
static void sta_tune(wifi_config_t *c)
{
    c->sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    c->sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    c->sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    c->sta.pmf_cfg.capable = true;
}

/* Matter retries a saved network by itself; while anything here holds it, Matter
 * leaves the station alone. Counted, as a scan can run while the setup network is busy. */
static void matter_hold(bool hold)
{
    int n = __atomic_add_fetch(&s_matter_holds, hold ? 1 : -1, __ATOMIC_SEQ_CST);
    if (s_scan_hook && ((hold && n == 1) || (!hold && n == 0))) {
        s_scan_hook(hold);
    }
}

/* Each attempt to join a network that isn't there scans every channel for about five
 * seconds, taking the radio off the setup network's channel, so a phone on it can
 * barely load the page. While a device is on the setup network, stop retrying. */
static void sta_pause(bool pause)
{
    if (pause == s_sta_paused) {
        return;
    }
    s_sta_paused = pause;
    if (pause) {
        esp_timer_stop(s_reconnect_timer);
        matter_hold(true);
        if (!s_connected) {
            esp_wifi_disconnect();
        }
        ESP_LOGI(TAG, "setup network in use: not retrying Wi-Fi meanwhile");
    } else {
        matter_hold(false);
        if (!s_connected && net_provisioned()) {
            esp_timer_start_once(s_reconnect_timer, 1000 * 1000);
        }
    }
}

/* ---------- setup network ---------- */

static void ap_timer_cb(void *arg)
{
    ESP_LOGI(TAG, "setup network closing (time limit)");
    net_setup_ap_stop();
}

esp_err_t net_setup_ap_start(uint32_t minutes)
{
    const rc_identity_t *id = identity_get();
    wifi_config_t ap = {0};
    strlcpy((char *)ap.ap.ssid, s_ap_ssid, sizeof(ap.ap.ssid));
    ap.ap.ssid_len = strlen(s_ap_ssid);
    strlcpy((char *)ap.ap.password, id->ap_password, sizeof(ap.ap.password));
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ap.ap.max_connection = 2;
    ap.ap.pmf_cfg.capable = true;

    wifi_mode_t mode = WIFI_MODE_NULL;
    esp_wifi_get_mode(&mode);
    if (mode != WIFI_MODE_APSTA) {
        esp_wifi_set_mode(WIFI_MODE_APSTA);
    }
    esp_err_t err = esp_wifi_set_config(WIFI_IF_AP, &ap);
    if (err) {
        ESP_LOGE(TAG, "setup network: %s", esp_err_to_name(err));
        return err;
    }
    s_ap_active = true;
    esp_timer_stop(s_ap_timer);
    s_ap_until_connected = minutes == 0;
    if (minutes) {
        esp_timer_start_once(s_ap_timer, (uint64_t)minutes * 60 * 1000000);
    }
    ESP_LOGW(TAG, "setup network \"%s\" is on, password %s; open http://192.168.4.1", s_ap_ssid, id->ap_password);
    return ESP_OK;
}

void net_setup_ap_stop(void)
{
    if (!s_ap_active) {
        return;
    }
    esp_timer_stop(s_ap_timer);
    s_ap_active = false;
    s_ap_until_connected = false;
    s_ap_clients = 0;
    sta_pause(false);
    esp_wifi_set_mode(WIFI_MODE_STA);
    ESP_LOGI(TAG, "setup network off");
}

/* ---------- mDNS ---------- */

static void mdns_update_locked(void)
{
    if (!s_services_started) {
        return;
    }
    mdns_ip_addr_t addr = {0};
    addr.addr.type = ESP_IPADDR_TYPE_V4;
    addr.addr.u_addr.ip4.addr = s_connected ? s_ip.addr : 0;
    if (!s_connected) {
        return; /* keep the last address; it comes back with the network */
    }
    if (!s_delegate_added) {
        if (mdns_delegate_hostname_add(s_host, &addr) == ESP_OK) {
            s_delegate_added = true;
            mdns_service_add_for_host(s_instance, "_http", "_tcp", s_host, 80, NULL, 0);
        }
    } else {
        mdns_delegate_hostname_set_address(s_host, &addr);
    }
}

/* ---------- events ---------- */

static void reconnect_cb(void *arg)
{
    if (!s_connected && !s_sta_paused && net_provisioned()) {
        esp_wifi_connect();
    }
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (net_provisioned()) {
            esp_wifi_connect();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *ev = data;
        if (s_testing) {
            s_test_reason = ev->reason;
            return;
        }
        xSemaphoreTake(s_lock, portMAX_DELAY);
        bool was = s_connected;
        s_connected = false;
        bool changed = !was && ev->reason != s_fail_reason;
        if (!was) {
            s_fail_reason = ev->reason;
        }
        xSemaphoreGive(s_lock);
        if (was) {
            ESP_LOGW(TAG, "Wi-Fi disconnected (reason %u)", ev->reason);
        } else if (changed) { /* once per new reason, not on every retry */
            ESP_LOGW(TAG, "Wi-Fi \"%.32s\" didn't connect: %s (reason %u)", (const char *)ev->ssid,
                     fail_text(ev->reason), ev->reason);
        }
        /* Matter reconnects too; this is the backstop for when it isn't. */
        esp_timer_stop(s_reconnect_timer);
        if (!s_sta_paused) {
            esp_timer_start_once(s_reconnect_timer, RECONNECT_DELAY_US);
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        if (++s_ap_clients == 1) {
            sta_pause(true);
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) {
        if (s_ap_clients > 0 && --s_ap_clients == 0) {
            sta_pause(false);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = data;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_connected = true;
        s_fail_reason = 0;
        s_ip = ev->ip_info.ip;
        mdns_update_locked();
        xSemaphoreGive(s_lock);
        ESP_LOGI(TAG, "Wi-Fi connected: " IPSTR " (http://%s.local)", IP2STR(&ev->ip_info.ip), s_host);
        if (s_ap_active && s_ap_until_connected) {
            /* Set up from the setup network: leave it a while, so the page can follow. */
            s_ap_until_connected = false;
            esp_timer_start_once(s_ap_timer, (uint64_t)AP_GRACE_MINUTES * 60 * 1000000);
        }
    }
}

/* ---------- public ---------- */

bool net_provisioned(void)
{
    wifi_config_t c = {0};
    return esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK && c.sta.ssid[0] != '\0';
}

esp_err_t net_init(const char *hostname)
{
    s_lock = xSemaphoreCreateMutex();
    strlcpy(s_host, hostname, sizeof(s_host));
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "RelayControl-%s", identity_get()->suffix);

    ESP_ERROR_CHECK(esp_netif_init());
    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    s_sta = esp_netif_create_default_wifi_sta();
    s_ap = esp_netif_create_default_wifi_ap();
    esp_netif_set_hostname(s_sta, hostname);

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_FLASH));
    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);

    const esp_timer_create_args_t ta = {.callback = ap_timer_cb, .name = "setup_ap"};
    esp_timer_create(&ta, &s_ap_timer);
    const esp_timer_create_args_t tr = {.callback = reconnect_cb, .name = "wifi_retry"};
    esp_timer_create(&tr, &s_reconnect_timer);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    /* A network saved by an earlier version, or by Matter pairing, gets the same search. */
    wifi_config_t saved = {0};
    if (esp_wifi_get_config(WIFI_IF_STA, &saved) == ESP_OK && saved.sta.ssid[0]) {
        sta_tune(&saved);
        esp_wifi_set_config(WIFI_IF_STA, &saved);
    }
    if (!net_provisioned()) {
        ESP_LOGW(TAG, "no Wi-Fi network set");
        net_setup_ap_start(0);
    }
    ESP_ERROR_CHECK(esp_wifi_start());
    return ESP_OK;
}

void net_start_services(const char *hostname, const char *instance_name)
{
    /* Matter usually initialises mDNS first; the shim makes this safe either way. */
    if (mdns_init() == ESP_OK) {
        char cur[64] = "";
        if (mdns_hostname_get(cur) != ESP_OK || cur[0] == '\0') {
            /* What Matter would use (MAC in hex), until it sets its own. */
            uint8_t mac[6];
            esp_read_mac(mac, ESP_MAC_WIFI_STA);
            snprintf(cur, sizeof(cur), "%02X%02X%02X%02X%02X%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
            mdns_hostname_set(cur);
        }
        xSemaphoreTake(s_lock, portMAX_DELAY);
        strlcpy(s_host, hostname, sizeof(s_host));
        strlcpy(s_instance, instance_name, sizeof(s_instance));
        s_services_started = true;
        mdns_update_locked();
        xSemaphoreGive(s_lock);
    } else {
        ESP_LOGE(TAG, "mDNS didn't start: no .local name");
    }

    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    esp_netif_sntp_init(&sntp);
}

esp_err_t net_set_hostname(const char *hostname, const char *instance_name)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_delegate_added) {
        mdns_service_remove_for_host(s_instance, "_http", "_tcp", s_host);
        mdns_delegate_hostname_remove(s_host);
        s_delegate_added = false;
    }
    strlcpy(s_host, hostname, sizeof(s_host));
    strlcpy(s_instance, instance_name, sizeof(s_instance));
    esp_netif_set_hostname(s_sta, hostname); /* DHCP name: from the next lease */
    mdns_update_locked();
    xSemaphoreGive(s_lock);
    return ESP_OK;
}

void net_get_status(net_status_t *out)
{
    memset(out, 0, sizeof(*out));
    wifi_config_t c = {0};
    if (esp_wifi_get_config(WIFI_IF_STA, &c) == ESP_OK) {
        size_t n = strnlen((const char *)c.sta.ssid, sizeof(c.sta.ssid)); /* not terminated at 32 */
        memcpy(out->ssid, c.sta.ssid, n);
        out->ssid[n] = '\0';
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    out->connected = s_connected;
    if (s_connected) {
        snprintf(out->ip, sizeof(out->ip), IPSTR, IP2STR(&s_ip));
    }
    out->ap_active = s_ap_active;
    /* No network saved (just forgotten, say) means nothing failed. */
    strlcpy(out->error, s_connected || !net_provisioned() ? "" : fail_text(s_fail_reason), sizeof(out->error));
    xSemaphoreGive(s_lock);
    strlcpy(out->ap_ssid, s_ap_ssid, sizeof(out->ap_ssid));
    wifi_ap_record_t ap;
    if (out->connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        out->rssi = ap.rssi;
    }
}

/* Scans and returns the driver's records, strongest first (free them), or NULL with
 * *n = -1 if the radio couldn't scan. */
void net_set_scan_hook(net_scan_hook_t hook)
{
    s_scan_hook = hook;
}

static wifi_ap_record_t *scan_records(int *n)
{
    /* The driver refuses to scan while the station is trying to connect, which it
     * keeps doing for a saved network that isn't reachable: pause that meanwhile. */
    bool paused = false;
    matter_hold(true);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool connected = s_connected;
    xSemaphoreGive(s_lock);
    if (!connected) {
        esp_timer_stop(s_reconnect_timer);
        esp_wifi_disconnect();
        paused = true;
    }
    /* Back to the home channel between channels, so a phone on the setup network doesn't
     * miss so many beacons that it drops off. The time on each channel stays the
     * default: with Bluetooth on (Matter), the driver refuses a scan that changes it and
     * returns nothing. */
    wifi_scan_config_t sc = {
        .show_hidden = false,
        .home_chan_dwell_time = 100,
    };
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < 3; attempt++) {
        err = esp_wifi_scan_start(&sc, true);
        if (err != ESP_ERR_WIFI_STATE) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    matter_hold(false);
    if (paused && net_provisioned()) {
        esp_timer_stop(s_reconnect_timer);
        esp_timer_start_once(s_reconnect_timer, 1000 * 1000);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "scan failed: %s", esp_err_to_name(err));
        *n = -1;
        return NULL;
    }
    uint16_t got = 24;
    wifi_ap_record_t *recs = calloc(got, sizeof(*recs));
    if (!recs) {
        esp_wifi_clear_ap_list();
        *n = 0;
        return NULL;
    }
    esp_wifi_scan_get_ap_records(&got, recs);
    *n = got;
    return recs;
}

int net_scan(net_ap_t *out, int max)
{
    int n;
    wifi_ap_record_t *recs = scan_records(&n);
    if (!recs) {
        return n;
    }
    int count = 0;
    /* The driver lists strongest first, so the first of each name is its strongest. */
    for (int i = 0; i < n && count < max; i++) {
        const char *ssid = (const char *)recs[i].ssid;
        if (ssid[0] == '\0') {
            continue;
        }
        bool dup = false;
        for (int j = 0; j < count && !dup; j++) {
            dup = strcmp(out[j].ssid, ssid) == 0;
        }
        if (dup) {
            continue;
        }
        strlcpy(out[count].ssid, ssid, sizeof(out[count].ssid));
        out[count].rssi = recs[i].rssi;
        out[count].secure = recs[i].authmode != WIFI_AUTH_OPEN;
        count++;
    }
    free(recs);
    return count;
}

/* The driver refuses a new station config while the station is connecting, which it
 * keeps doing for a saved network that isn't there: stop that (Matter's retries too)
 * and try again for a few seconds. Leaves the reconnect timer stopped. */
static esp_err_t sta_set_config(wifi_config_t *c)
{
    matter_hold(true);
    esp_timer_stop(s_reconnect_timer);
    esp_err_t err = ESP_FAIL;
    for (int attempt = 0; attempt < 20; attempt++) {
        esp_wifi_disconnect();
        err = esp_wifi_set_config(WIFI_IF_STA, c);
        if (err != ESP_ERR_WIFI_STATE) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(250));
    }
    matter_hold(false);
    return err;
}

esp_err_t net_set_wifi(const char *ssid, const char *password)
{
    wifi_config_t cur = {0}, c = {0};
    esp_wifi_get_config(WIFI_IF_STA, &cur);
    /* An SSID is up to 32 bytes, with no terminator when it uses all 32. */
    size_t n = strnlen(ssid, sizeof(c.sta.ssid) + 1);
    if (n == 0 || n > sizeof(c.sta.ssid)) {
        return ESP_ERR_INVALID_ARG;
    }
    memcpy(c.sta.ssid, ssid, n);
    size_t cur_n = strnlen((const char *)cur.sta.ssid, sizeof(cur.sta.ssid));
    bool same = cur_n == n && memcmp(cur.sta.ssid, ssid, n) == 0;
    if (password) {
        strlcpy((char *)c.sta.password, password, sizeof(c.sta.password));
    } else if (same) {
        memcpy(c.sta.password, cur.sta.password, sizeof(c.sta.password));
    }
    c.sta.threshold.authmode = c.sta.password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    sta_tune(&c);
    esp_err_t err = sta_set_config(&c);
    if (err) {
        ESP_LOGE(TAG, "couldn't save Wi-Fi \"%s\": %s", ssid, esp_err_to_name(err));
        esp_timer_start_once(s_reconnect_timer, 1000 * 1000);
        return err;
    }
    ESP_LOGI(TAG, "Wi-Fi set to \"%s\"; reconnecting", ssid);
    esp_wifi_disconnect();
    return esp_wifi_connect();
}

void net_forget_wifi(void)
{
    esp_wifi_restore();
}

esp_err_t net_forget_network(void)
{
    wifi_config_t empty = {0};
    esp_err_t err = sta_set_config(&empty);
    if (err) {
        ESP_LOGE(TAG, "couldn't forget the Wi-Fi network: %s", esp_err_to_name(err));
        esp_timer_start_once(s_reconnect_timer, 1000 * 1000);
        return err;
    }
    s_fail_reason = 0;
    ESP_LOGW(TAG, "Wi-Fi network forgotten");
    return net_setup_ap_start(0);
}

bool net_ready(void)
{
    return s_connected || s_ap_active;
}

bool net_is_setup_client(uint32_t addr)
{
    esp_netif_ip_info_t ip;
    if (!s_ap_active || esp_netif_get_ip_info(s_ap, &ip) != ESP_OK) {
        return false;
    }
    return (addr & ip.netmask.addr) == (ip.ip.addr & ip.netmask.addr);
}

bool net_time_valid(void)
{
    return time(NULL) > 1767225600; /* 2026-01-01 */
}

static const char *auth_name(wifi_auth_mode_t a)
{
    switch (a) {
    case WIFI_AUTH_OPEN: return "open";
    case WIFI_AUTH_WEP: return "WEP";
    case WIFI_AUTH_WPA_PSK: return "WPA";
    case WIFI_AUTH_WPA2_PSK: return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK: return "WPA/WPA2";
    case WIFI_AUTH_WPA3_PSK: return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK: return "WPA2/WPA3";
    case WIFI_AUTH_WPA2_ENTERPRISE: return "WPA2-Ent";
    case WIFI_AUTH_WPA3_ENTERPRISE: return "WPA3-Ent";
    default: return "other";
    }
}

static const char *cipher_name(wifi_cipher_type_t c)
{
    switch (c) {
    case WIFI_CIPHER_TYPE_NONE: return "none";
    case WIFI_CIPHER_TYPE_WEP40:
    case WIFI_CIPHER_TYPE_WEP104: return "WEP";
    case WIFI_CIPHER_TYPE_TKIP: return "TKIP";
    case WIFI_CIPHER_TYPE_CCMP: return "CCMP";
    case WIFI_CIPHER_TYPE_TKIP_CCMP: return "TKIP+CCMP";
    case WIFI_CIPHER_TYPE_GCMP: return "GCMP";
    case WIFI_CIPHER_TYPE_GCMP256: return "GCMP256";
    default: return "other";
    }
}

/* The same name apart from case or spaces at either end: a saved name that would
 * never match, as when a page trimmed it. */
static bool near_name(const char *a, const char *b)
{
    while (*a == ' ') a++;
    while (*b == ' ') b++;
    size_t na = strlen(a), nb = strlen(b);
    while (na && a[na - 1] == ' ') na--;
    while (nb && b[nb - 1] == ' ') nb--;
    return na == nb && strncasecmp(a, b, na) == 0;
}

static void print_ssid_bytes(const char *label, const uint8_t *ssid)
{
    size_t n = strnlen((const char *)ssid, 32);
    printf("%s \"%.*s\", %u bytes:", label, (int)n, (const char *)ssid, (unsigned)n);
    for (size_t i = 0; i < n; i++) {
        printf(" %02x", ssid[i]);
    }
    printf("\n");
}

void net_print_wifi(void)
{
    net_status_t st;
    net_get_status(&st);
    printf("saved network: \"%s\"  %s%s\n", st.ssid, st.connected ? "connected, " : "not connected",
           st.connected ? st.ip : "");
    if (st.error[0]) {
        printf("last failure: %s (reason %u)\n", st.error, s_fail_reason);
    }
    if (st.connected) {
        printf("signal: %d dBm\n", st.rssi);
    }
    printf("setup network: %s\n", st.ap_active ? st.ap_ssid : "off");
    wifi_country_t cc = {0};
    if (esp_wifi_get_country(&cc) == ESP_OK) {
        printf("country: %.2s, channels %u-%u\n", cc.cc, cc.schan, cc.schan + cc.nchan - 1);
    }
    int n;
    wifi_ap_record_t *recs = scan_records(&n);
    if (!recs) {
        printf(n < 0 ? "scan failed: the radio is busy, try again\n" : "out of memory\n");
        return;
    }
    printf("%d networks heard\n", n);
    printf("%-24s %4s %3s %-9s %-9s %-9s %-5s %s\n", "network", "dBm", "ch", "security", "pairwise", "group",
           "modes", "access point");
    for (int i = 0; i < n; i++) {
        const wifi_ap_record_t *r = &recs[i];
        const uint8_t *b = r->bssid;
        char modes[6] = "";
        snprintf(modes, sizeof(modes), "%s%s%s%s", r->phy_11b ? "b" : "", r->phy_11g ? "g" : "", r->phy_11n ? "n" : "",
                 r->phy_11ax ? "x" : "");
        printf("%-24.24s %4d %3u %-9s %-9s %-9s %-5s %02x:%02x:%02x:%02x:%02x:%02x%s\n",
               r->ssid[0] ? (const char *)r->ssid : "(hidden)", r->rssi, r->primary, auth_name(r->authmode),
               cipher_name(r->pairwise_cipher), cipher_name(r->group_cipher), modes, b[0], b[1], b[2], b[3], b[4],
               b[5], strncmp((const char *)r->ssid, st.ssid, sizeof(r->ssid)) == 0 ? "  <- saved" : "");
    }
    bool warned = false;
    for (int i = 0; i < n && !warned; i++) {
        const char *s = (const char *)recs[i].ssid;
        if (st.ssid[0] && strncmp(s, st.ssid, sizeof(recs[i].ssid)) != 0 && near_name(s, st.ssid)) {
            printf("the saved name differs from a network heard here, so joining can't find it:\n");
            print_ssid_bytes("  saved", (const uint8_t *)st.ssid);
            print_ssid_bytes("  heard", recs[i].ssid);
            warned = true;
        }
    }
    free(recs);
}

static void print_config(const wifi_config_t *c)
{
    size_t n = strnlen((const char *)c->sta.ssid, sizeof(c->sta.ssid));
    printf("config: ssid %u bytes:", (unsigned)n);
    for (size_t i = 0; i < n; i++) {
        printf(" %02x", c->sta.ssid[i]);
    }
    printf("\n        password %u chars, channel %u, bssid_set %u, scan %s, sort %s\n",
           (unsigned)strnlen((const char *)c->sta.password, sizeof(c->sta.password)), c->sta.channel,
           c->sta.bssid_set, c->sta.scan_method == WIFI_ALL_CHANNEL_SCAN ? "all" : "fast",
           c->sta.sort_method == WIFI_CONNECT_AP_BY_SIGNAL ? "signal" : "security");
    printf("        threshold %s rssi %d, pmf capable %u required %u, sae_pwe_h2e %u, retries %u\n",
           auth_name(c->sta.threshold.authmode), c->sta.threshold.rssi, c->sta.pmf_cfg.capable,
           c->sta.pmf_cfg.required, c->sta.sae_pwe_h2e, c->sta.failure_retry_cnt);
}

void net_test_join(uint8_t channel, bool plain, bool pin_ap, bool no_wpa3_compat)
{
    uint8_t ap_bssid[6] = {0}, ap_channel = 0;
    if (pin_ap) { /* the strongest access point with the saved name, from a scan */
        net_status_t st;
        net_get_status(&st);
        int n = 0;
        wifi_ap_record_t *recs = NULL;
        for (int attempt = 0; attempt < 3 && n <= 0; attempt++) { /* a retry can cut a scan short */
            free(recs);
            recs = scan_records(&n);
            if (n <= 0) {
                vTaskDelay(pdMS_TO_TICKS(1500));
            }
        }
        for (int i = 0; recs && i < n && !ap_channel; i++) {
            if (strncmp((const char *)recs[i].ssid, st.ssid, sizeof(recs[i].ssid)) == 0) {
                memcpy(ap_bssid, recs[i].bssid, 6);
                ap_channel = recs[i].primary;
                printf("strongest \"%s\": %02x:%02x:%02x:%02x:%02x:%02x, channel %u, %d dBm\n", st.ssid,
                       ap_bssid[0], ap_bssid[1], ap_bssid[2], ap_bssid[3], ap_bssid[4], ap_bssid[5], ap_channel,
                       recs[i].rssi);
            }
        }
        free(recs);
        if (!ap_channel) {
            printf("the scan didn't hear \"%s\"\n", st.ssid);
            return;
        }
    }
    matter_hold(true);
    esp_timer_stop(s_reconnect_timer);
    s_testing = true;
    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(500));

    wifi_config_t saved = {0}, c;
    esp_wifi_get_config(WIFI_IF_STA, &saved);
    print_config(&saved);
    c = saved;
    if (plain) { /* only the name and password, every other setting the driver's default */
        memset(&c, 0, sizeof(c));
        memcpy(c.sta.ssid, saved.sta.ssid, sizeof(c.sta.ssid));
        memcpy(c.sta.password, saved.sta.password, sizeof(c.sta.password));
        esp_wifi_set_config(WIFI_IF_STA, &c);
        printf("trying with default settings\n");
    }
    if (no_wpa3_compat) {
        c.sta.disable_wpa3_compatible_mode = 1;
        esp_wifi_set_config(WIFI_IF_STA, &c);
        printf("trying with WPA3 compatible mode (RSN override) off\n");
    }
    if (pin_ap) {
        c.sta.channel = ap_channel;
        c.sta.bssid_set = 1;
        memcpy(c.sta.bssid, ap_bssid, 6);
        esp_wifi_set_config(WIFI_IF_STA, &c);
        printf("trying that access point only\n");
    }
    if (channel) {
        c.sta.channel = channel;
        c.sta.scan_method = WIFI_FAST_SCAN;
        esp_wifi_set_config(WIFI_IF_STA, &c);
        printf("trying channel %u only\n", channel);
    }
    s_test_reason = 0;
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = esp_wifi_connect();
    printf("esp_wifi_connect: %s\n", esp_err_to_name(err));
    int ms = 0;
    while (err == ESP_OK && ms < 20000 && !s_test_reason) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        bool up = s_connected;
        xSemaphoreGive(s_lock);
        if (up) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
        ms += 100;
    }
    int took = (int)((esp_timer_get_time() - t0) / 1000);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool up = s_connected;
    xSemaphoreGive(s_lock);
    if (up) {
        printf("joined in %d ms\n", took);
    } else if (s_test_reason) {
        printf("failed after %d ms: %s (reason %u)\n", took, fail_text(s_test_reason), s_test_reason);
    } else {
        printf("no result after %d ms\n", took);
    }
    if (channel || plain || pin_ap || no_wpa3_compat) {
        if (up) { /* keep what worked, and say so */
            printf("these settings worked; they stay until the next restart\n");
        } else {
            esp_wifi_set_config(WIFI_IF_STA, &saved);
        }
    }
    s_testing = false;
    matter_hold(false);
    if (!up && net_provisioned()) {
        esp_timer_start_once(s_reconnect_timer, 1000 * 1000);
    }
}

void net_set_power_save(bool on)
{
    esp_err_t e = esp_wifi_set_ps(on ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE);
    printf("Wi-Fi power save %s: %s\n", on ? "on" : "off", esp_err_to_name(e));
}
