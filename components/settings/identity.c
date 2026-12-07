#include "identity.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "identity";
static const char *PART = "fctry";
static const char *NS = "rc_id";

static rc_identity_t s_id;

static uint32_t rand_below(uint32_t n)
{
    /* Rejection sampling, so every value is equally likely. */
    uint32_t limit = UINT32_MAX - (UINT32_MAX % n);
    uint32_t r;
    do {
        r = esp_random();
    } while (r >= limit);
    return r % n;
}

static bool trivial_digits(const char *d)
{
    static const char *bad[] = {"00000000", "11111111", "22222222", "33333333", "44444444",
                                "55555555", "66666666", "77777777", "88888888", "99999999",
                                "12345678", "87654321"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        if (strcmp(d, bad[i]) == 0) {
            return true;
        }
    }
    return false;
}

static void make_hap_code(char out[11])
{
    char d[9];
    do {
        snprintf(d, sizeof(d), "%08lu", (unsigned long)rand_below(100000000));
    } while (trivial_digits(d));
    snprintf(out, 11, "%.3s-%.2s-%.3s", d, d + 3, d + 5);
}

static uint32_t make_matter_passcode(void)
{
    /* Matter spec 5.1.7.1: 1..99999998, not one of the trivial values. */
    char d[9];
    uint32_t p;
    do {
        p = 1 + rand_below(99999998);
        snprintf(d, sizeof(d), "%08lu", (unsigned long)p);
    } while (trivial_digits(d));
    return p;
}

static void random_string(char *out, size_t len, const char *alphabet)
{
    size_t n = strlen(alphabet);
    for (size_t i = 0; i < len; i++) {
        out[i] = alphabet[rand_below(n)];
    }
    out[len] = '\0';
}

static esp_err_t generate(nvs_handle_t h)
{
    make_hap_code(s_id.hap_setup_code);
    random_string(s_id.hap_setup_id, 4, "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ");
    s_id.matter_passcode = make_matter_passcode();
    s_id.matter_discriminator = (uint16_t)rand_below(4096);
    esp_fill_random(s_id.matter_salt, sizeof(s_id.matter_salt));
    /* No 0/O or 1/l/I, so it can be typed from the console without mistakes. */
    random_string(s_id.ap_password, 12, "23456789abcdefghjkmnpqrstuvwxyzABCDEFGHJKLMNPQRSTUVWXYZ");

    esp_err_t err = nvs_set_str(h, "hap_code", s_id.hap_setup_code);
    if (!err) err = nvs_set_str(h, "hap_id", s_id.hap_setup_id);
    if (!err) err = nvs_set_u32(h, "mt_pass", s_id.matter_passcode);
    if (!err) err = nvs_set_u16(h, "mt_disc", s_id.matter_discriminator);
    if (!err) err = nvs_set_blob(h, "mt_salt", s_id.matter_salt, sizeof(s_id.matter_salt));
    if (!err) err = nvs_set_str(h, "ap_pass", s_id.ap_password);
    if (!err) err = nvs_commit(h);
    ESP_LOGI(TAG, "generated this controller's pairing codes (first start)");
    return err;
}

static esp_err_t load(nvs_handle_t h)
{
    size_t len = sizeof(s_id.hap_setup_code);
    esp_err_t err = nvs_get_str(h, "hap_code", s_id.hap_setup_code, &len);
    len = sizeof(s_id.hap_setup_id);
    if (!err) err = nvs_get_str(h, "hap_id", s_id.hap_setup_id, &len);
    if (!err) err = nvs_get_u32(h, "mt_pass", &s_id.matter_passcode);
    if (!err) err = nvs_get_u16(h, "mt_disc", &s_id.matter_discriminator);
    len = sizeof(s_id.matter_salt);
    if (!err) err = nvs_get_blob(h, "mt_salt", s_id.matter_salt, &len);
    len = sizeof(s_id.ap_password);
    if (!err) err = nvs_get_str(h, "ap_pass", s_id.ap_password, &len);
    return err;
}

esp_err_t identity_init(void)
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(s_id.suffix, sizeof(s_id.suffix), "%02X%02X", mac[4], mac[5]);
    snprintf(s_id.mac_str, sizeof(s_id.mac_str), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1],
             mac[2], mac[3], mac[4], mac[5]);

    esp_err_t err = nvs_flash_init_partition(PART);
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        /* Only on a blank or foreign partition: the codes are then made anew. */
        ESP_LOGW(TAG, "fctry partition unreadable (%s); erasing", esp_err_to_name(err));
        nvs_flash_erase_partition(PART);
        err = nvs_flash_init_partition(PART);
    }
    if (err) {
        return err;
    }
    nvs_handle_t h;
    err = nvs_open_from_partition(PART, NS, NVS_READWRITE, &h);
    if (err) {
        return err;
    }
    err = load(h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = generate(h);
    }
    nvs_close(h);
    return err;
}

const rc_identity_t *identity_get(void)
{
    return &s_id;
}
