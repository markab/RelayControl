/*
 * identity: what makes each controller distinguishable, generated once on first start
 * and kept in the "fctry" partition, which factory reset doesn't erase:
 *   - HomeKit setup code and setup ID
 *   - Matter passcode, discriminator and PASE salt
 *   - the setup network's WPA2 password
 * Never the published defaults (20202021, 111-22-333 ...).
 */
#pragma once
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char suffix[5];          /* last two MAC bytes, "5D73" */
    char mac_str[18];        /* "AA:BB:CC:DD:5D:73" (Wi-Fi station MAC) */
    char hap_setup_code[11]; /* "XXX-XX-XXX" */
    char hap_setup_id[5];    /* "7K2Q" */
    uint32_t matter_passcode;
    uint16_t matter_discriminator;
    uint8_t matter_salt[32];
    char ap_password[13];    /* 12 characters */
} rc_identity_t;

esp_err_t identity_init(void);
const rc_identity_t *identity_get(void);

#ifdef __cplusplus
}
#endif
