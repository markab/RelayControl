/* web_ui: the configuration page and its API (docs/API.md) on port 80. */
#pragma once
#include <stdbool.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t web_ui_start(void);
/* True once the server is up (the update self-test). */
bool web_ui_running(void);

#ifdef __cplusplus
}
#endif
