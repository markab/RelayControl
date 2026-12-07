#include <stdlib.h>
#include <string.h>

#include "qrcode.h"
#include "web_internal.h"

/* esp_qrcode_generate hands the result to a callback with no context, so it is built
 * into this static: only the web server task calls it. */
static cJSON *s_out;

static void collect(esp_qrcode_handle_t q)
{
    int n = esp_qrcode_get_size(q);
    cJSON *o = cJSON_CreateObject();
    cJSON_AddNumberToObject(o, "size", n);
    cJSON *rows = cJSON_AddArrayToObject(o, "rows");
    char *line = malloc(n + 1);
    if (!line) {
        cJSON_Delete(o);
        return;
    }
    for (int y = 0; y < n; y++) {
        for (int x = 0; x < n; x++) {
            line[x] = esp_qrcode_get_module(q, x, y) ? '1' : '0';
        }
        line[n] = '\0';
        cJSON_AddItemToArray(rows, cJSON_CreateString(line));
    }
    free(line);
    s_out = o;
}

cJSON *web_qr_matrix(const char *text)
{
    if (!text || !text[0]) {
        return NULL;
    }
    esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
    cfg.display_func = collect;
    cfg.max_qrcode_version = 6;
    cfg.qrcode_ecc_level = ESP_QRCODE_ECC_MED;
    s_out = NULL;
    esp_qrcode_generate(&cfg, text);
    cJSON *o = s_out;
    s_out = NULL;
    return o;
}
