/*
 * updater: installs new firmware into the other OTA slot, from an upload or from the
 * release manifest on the Pages site (CONFIG_RC_UPDATE_MANIFEST_URL), as docs/API.md
 * describes. esp_ota_end verifies the image's signature against the running app's key
 * (CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT), so only images signed with the same key
 * are ever set to boot.
 *
 * Functions return an HTTP status (200 on success) and fill err (UPDATER_ERR_LEN) with a
 * message for the person, so the web API can pass both on unchanged.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UPDATER_ERR_LEN 160
#define UPDATER_BOARD "esp32s3-relay-6ch" /* tools/package_release.sh's slug */

typedef struct updater updater_t;

/* Streaming install of an image of `total` bytes. After a failed write, call
 * updater_abort; updater_finish frees u whatever it returns. */
int updater_begin(updater_t **out, size_t total, char *err);
int updater_write(updater_t *u, const void *data, size_t len, char *err);
int updater_finish(updater_t *u, char *version, size_t version_len, char *err);
void updater_abort(updater_t *u);

size_t updater_max_size(void);

typedef struct {
    bool configured;
    char current[32];
    char latest[32];
    bool available;
    uint32_t size;
    char notes_url[200]; /* "" if none */
} updater_check_t;

/* Blocks while it reads the manifest (in a task of its own: TLS needs the stack). */
int updater_check(updater_check_t *out, char *err);

/* Online install, in the background. Checks the manifest first (blocking): it must still
 * offer `version`, newer than the running firmware. Then returns 202 and downloads,
 * checks and writes the image in a task of its own; follow it with
 * updater_install_progress. `done` runs in that task once the image is set to boot.
 * 409 while an install (online or uploaded) is running. */
int updater_install_start(const char *version, void (*done)(void), char *err);

enum { UPDATER_IDLE = 0, UPDATER_INSTALLING, UPDATER_INSTALLED, UPDATER_FAILED };
typedef struct {
    int state;
    char version[32];
    uint32_t received, total;
    int status; /* HTTP status of a finished install */
    char err[UPDATER_ERR_LEN];
} updater_progress_t;
void updater_install_progress(updater_progress_t *out);

/* Dotted versions compared as numbers ("0.10.0" is newer than "0.9.0"); a suffix after
 * '-' is ignored. */
bool updater_is_newer(const char *a, const char *b);

#ifdef __cplusplus
}
#endif
