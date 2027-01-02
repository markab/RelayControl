# Device web API

The configuration page (`web/`) talks to the controller only through this API. The firmware and the simulator (`sim/src/web.js`) implement the same contract, so the page can be built and tested on a Mac before the board runs it.

## Conventions

- JSON in and out, under `/api/`. Every change is a `POST` (`esp_http_server` handles that most simply).
- Errors: an HTTP status code with `{"error": "message"}`.
  - 400: bad input
  - 401: not logged in
  - 403: bad or missing CSRF token
  - 404: unknown
  - 409: not possible in the current state
  - 413: too large
  - 429: too many attempts (with `retry_after_s`)
- Every response sets:
  - `X-Content-Type-Options: nosniff`
  - `Referrer-Policy: no-referrer`
  - `X-Frame-Options: DENY`
  - `Content-Security-Policy: default-src 'self'; img-src 'self' data:; frame-ancestors 'none'; form-action 'self'`
- API responses also send `Cache-Control: no-store`.

## Authentication

| Rule | Value |
|---|---|
| Admin password | 8–64 characters. Stored as PBKDF2-HMAC-SHA256 with a 16-byte random salt, 10 000 iterations. Never stored or returned in clear. |
| Session | 128-bit random token in cookie `rc_session`, `HttpOnly; SameSite=Strict; Path=/` (plus `Secure` over HTTPS). Expires after 30 min idle. At most 4 sessions; the oldest is dropped. |
| CSRF | Every `POST` except `/api/setup` and `/api/login` needs header `X-CSRF-Token` equal to the session's token. JSON bodies must be sent as `Content-Type: application/json`. |
| Login throttling | Counted per client address, so wrong guesses from one device don't lock out another. After 5 failed logins from an address, its logins are refused for 30 s. Each further failure doubles the wait, up to 15 min. A success resets that address's count. The controller tracks the 8 most recent addresses. |
| First run | With no admin password set, only `/api/session` and `/api/setup` work. On the board `/api/setup` is accepted only from a client of the setup access point, where the password and Wi‑Fi are set together (403 from anywhere else). The simulator accepts it from anywhere. |

| Method and path | Body | Returns |
|---|---|---|
| `GET /api/session` | | `{"state": "setup" \| "login" \| "ok", "name", "csrf"?}`. `csrf` is present only when `state` is `ok`. |
| `POST /api/setup` | `{"password"}` | Sets the first admin password and logs in: `{"csrf"}` and the cookie. 409 once a password exists; 403 on the board if the request didn't come over the setup network. |
| `POST /api/login` | `{"password"}` | `{"csrf"}` and the cookie, or 401/429. |
| `POST /api/logout` | | `{}` |
| `POST /api/password` | `{"current", "new"}` | `{}`. Logs out every other session. |

Everything below requires a session, except the remote routes in [Remotes](#remotes).

## Remotes

A remote (a wall panel, say) controls the door without the admin password. An admin creates an **access key** for it. The key reaches only the two `/api/remote/` routes below, and can be removed on its own.

| Rule | Value |
|---|---|
| Keys | At most 4. Each has an `id` (8 hex characters), a name of 1–24 bytes and a 256-bit random secret. Stored in clear with the settings, because signing needs the secret. A factory reset removes them; a password change doesn't. |
| Access code | `rc1-<id>-<secret as 64 hex characters>`. Returned once, by `POST /api/remotes/add`, and never again. |
| Signature | The page is plain HTTP, so the secret is never sent. Each remote request carries `X-RC-Key: <id>`, `X-RC-Seq: <number>` and `X-RC-Sig: <hex>`, where the signature is HMAC-SHA256, keyed with the secret, over `nonce \n seq \n METHOD \n path \n body`. `path` is the full path without a query (`/api/remote/door`), `body` is the request body exactly as sent (empty for `GET`), and `seq` is written exactly as in the header. |
| Nonce | 128-bit random, new each time the controller starts. `POST /api/remote/hello` returns it. |
| Sequence | A decimal number from 1 to 4294967295 with no leading zero. Each must be higher than the last one accepted for that key since the controller started, so a captured request can't be sent again. A refused request doesn't use its number up. Send one request at a time per key. |
| Failure | Any fault (unknown key, bad signature, repeated number) is `401`. The remote should call `hello` again and retry once: the controller has restarted, or the key has been removed. |

For remotes:

| Method and path | Body | Returns |
|---|---|---|
| `POST /api/remote/hello` | `{"key": id}` | `{"nonce", "seq", "name"}`: the nonce to sign with, the last sequence number accepted, and the controller's name. Not signed. 401 for an unknown key. |
| `GET /api/remote/status` | | `{"name", "version", "door"}`, with `door` as in `GET /api/status`. Signed. |
| `POST /api/remote/door` | `{"cmd": "open" \| "close" \| "stop"}` | As `POST /api/door`. Signed. |

For the admin (session and CSRF token, like everything else):

| Method and path | Body | Returns |
|---|---|---|
| `GET /api/remotes` | | `{"remotes": [{"id", "name"}], "max": 4}`. Never the secrets. |
| `POST /api/remotes/add` | `{"name"}` | `{"id", "name", "code"}`. 409 when there are already 4. |
| `POST /api/remotes/remove` | `{"id"}` | `{}`. The key stops working at once. 404 for an unknown id. |

`tools/remote_client.py` is a small client that does all of this.

## Status and control

`GET /api/status`

```json
{
  "device": { "name": "Garage Door", "hostname": "relaycontrol-5d73", "ip": "192.168.1.50", "mac": "AA:BB:CC:DD:5D:73",
              "version": "0.1.0", "uptime_s": 5231, "rssi": -58, "free_heap": 81234, "simulated": false },
  "door":   { "enabled": true, "state": "closed", "target": "closed", "position": 0, "obstruction": false,
              "sensors": false, "closed_sensor_contact": null, "open_sensor_contact": null,
              "travel_s": 20, "open_travel_s": 20, "close_travel_s": 18 },
  "relays": [ { "ch": 1, "role": "door_open", "name": "", "on": false }, "... 6 entries" ],
  "homekit": { "paired": true },
  "matter":  { "commissioned": false }
}
```

- Door `state`: `closed`, `opening`, `open`, `closing` or `stopped`.
- `position` is percent open. Without sensors it is estimated from the travel time for that direction.
- `closed_sensor_contact` and `open_sensor_contact` are the reed switches themselves, after debounce (0.1.8 and later): `true` while the switch's contact is closed, `false` while it is open, `null` if it isn't fitted. The magnet setting (`present` or `absent`) doesn't change them.
- `open_travel_s` and `close_travel_s` are the full travel times each way (0.1.7 and later). `travel_s` is the longer of the two.

| Method and path | Body | Effect |
|---|---|---|
| `POST /api/door` | `{"cmd": "open" \| "close" \| "stop"}` | Drives the door state machine. 409 if no door is configured. |
| `POST /api/relay` | `{"ch": 1-6, "action": "on" \| "off" \| "pulse", "ms"?}` | Test a relay. Door relays accept only `pulse`, at most 2000 ms. Interlock and dead time apply: 409 with the reason. |
| `POST /api/identify` | | Blinks the LED and beeps. |

## Relay roles

`GET /api/relays/config` returns, and `POST /api/relays/config` takes (whole object):

```json
{
  "channels": [
    { "ch": 1, "role": "door_open",  "name": "",            "pulse_ms": 500 },
    { "ch": 2, "role": "door_close", "name": "",            "pulse_ms": 500 },
    { "ch": 3, "role": "momentary",  "name": "Gate",        "pulse_ms": 1000 },
    { "ch": 4, "role": "light",      "name": "Garage light", "pulse_ms": 500 },
    { "ch": 5, "role": "unused",     "name": "",            "pulse_ms": 500 },
    { "ch": 6, "role": "unused",     "name": "",            "pulse_ms": 500 }
  ],
  "door": { "pulse_ms": 500, "travel_s": 20, "open_travel_s": 20, "close_travel_s": 18, "stop_mode": "same",
            "closed_sensor_gpio": null, "open_sensor_gpio": null,
            "closed_sensor_active": "present", "open_sensor_active": "present",
            "closed_sensor_travel": "stops", "open_sensor_travel": "stops",
            "sensor_debounce_ms": 50 }
}
```

`GET` adds read-only `"sensor_gpio_options": [..]`, the GPIOs free for reed switches on this board: 4, 5, 6 and 7 on header H1 (pins 15, 14, 12 and 10), 15 and 16 on header H2 (pins 6 and 7).

A sensor connects its GPIO to GND; the controller pulls the input up. `closed_sensor_active` and `open_sensor_active` say when the door is at that end: with the magnet `present` (a normally open switch) or `absent` (a normally closed one). With `absent`, a broken wire reads as the door being at that end.

`closed_sensor_travel` and `open_sensor_travel` say whether the door `stops` at the switch, which then stays active, or `passes` it and stops just beyond. With `passes`, going by means the door has reached that end, and going by again means it is leaving. A switch that stays active for 3 s or more is treated as one the door stops at. A `passes` switch can't confirm the position after a restart: the controller uses the last position it saved.

### Roles

| Role | Relay use | HomeKit | Matter |
|---|---|---|---|
| `door_open` + `door_close` | One pulse per command | Garage Door Opener | Window Covering (or Closure) |
| `momentary` | Pulse of `pulse_ms` | Switch that turns itself off | On/Off, auto-off |
| `switch` | Latching | Switch | On/Off plug-in unit |
| `light` | Latching | Lightbulb | On/Off light |
| `unused` | Never energised | Not shown | Not shown |

### Validation

- `door_open` and `door_close` both appear exactly once, or neither appears.
- `name` is 0–32 characters. It is required for `momentary`, `switch` and `light`.
- Momentary `pulse_ms` is 100–10000.
- `door.pulse_ms` is 100–2000.
- `door.open_travel_s` and `door.close_travel_s` are 3–120. Either one left out: `door.travel_s` is used for it, as sent by a client from before 0.1.7. Otherwise `travel_s` is ignored.
- `door.stop_mode` is `same` or `opposite`: which input stops a moving door.
- A sensor GPIO is `null` or one of `sensor_gpio_options`, and the two differ.
- `closed_sensor_active` and `open_sensor_active` are `present` or `absent`. Left out: `present`.
- `closed_sensor_travel` and `open_sensor_travel` are `stops` or `passes`. Left out: `stops`.
- `sensor_debounce_ms` is 10–500. Left out: 50. The controller reads the sensors every 10 ms, and rounds up to that.

### Response

`POST` returns `{"repair_hint": bool}`. It is `true` when the set of exposed devices changed. Apple Home and Alexa may then need the controller removed and added again. The controller then also returns `"reboot": true` and restarts, because it builds its HomeKit and Matter devices at start-up (the simulator doesn't). Renaming a momentary, switch or light relay also restarts it (`"reboot": true` with `repair_hint` false), so Apple Home gets the new name without re-pairing; names set in the Home app itself stay.

## Wi‑Fi and device

| Method and path | Body | Returns |
|---|---|---|
| `GET /api/wifi` | | `{"ssid", "connected", "ip", "rssi", "error", "hostname", "name"}`. `error` says why joining the network failed ("Wrong password?"), or is null. The password is never returned. |
| `GET /api/wifi/scan` | | `{"networks": [{"ssid", "rssi", "secure"}]}`, strongest first. 409 if the radio couldn't scan just then. |
| `POST /api/wifi` | `{"ssid", "password"?}` | Saves and reconnects: `{"reconnecting": true}`. `ssid` is used exactly as sent, without trimming, since a network name can start or end with a space. If `password` is omitted and the SSID is unchanged, the stored one is kept. |
| `POST /api/device` | `{"name"?, "hostname"?}` | Name 1–32 characters. Hostname is 1–32 of `a-z 0-9 -`, not starting or ending with `-`. |

## Apple Home and Matter

`GET /api/pairing`

```json
{
  "homekit": { "setup_code": "292-74-726", "setup_uri": "X-HM://...", "qr": { "size": 25, "rows": ["1111111010..."] },
               "paired": true, "controllers": 2 },
  "matter":  { "manual_code": "11673851856", "qr_payload": "MT:...", "qr": { "size": 25, "rows": ["..."] },
               "commissioned": false, "window_open": true,
               "fabrics": [ { "index": 1, "label": "", "vendor_id": 4631 } ],
               "allow_open": true, "type": "window" }
}
```

`qr` is the QR code module matrix: `rows[y][x] == "1"` is dark. The device builds it (firmware: `espressif/qrcode`), so the page needs no QR library.

An unpaired controller stops advertising to Apple Home 10 minutes after it starts (HAP spec). A `GET /api/pairing`, which the Apple Home tab makes, reopens HomeKit pairing for another 10 minutes.

| Method and path | Body | Effect |
|---|---|---|
| `POST /api/homekit/reset` | | Removes all HomeKit pairings; the device can be added again. The controller returns `{"reboot": true}` and restarts a second later (the HomeKit SDK does). |
| `POST /api/matter` | `{"allow_open"?, "type"?: "window" \| "closure"}` | `allow_open` applies immediately. `type` applies after a restart and needs re-pairing. `closure` is the Matter 1.5 Closure device tagged as a garage door; Alexa pairs it but doesn't show the door (tested 2026-12-08), so `window` stays the default. |
| `POST /api/matter/window` | | Opens a 15-minute pairing window, to add a second app (multi-admin). |
| `POST /api/matter/remove` | `{"fabric_index"}` | Removes one paired app. Answers `{"reboot": true}` when it was the last one: the controller restarts in 3 s so it can be paired again over Bluetooth. Removing the last app from Alexa itself restarts it too. |

## Firmware and maintenance

| Method and path | Body | Returns |
|---|---|---|
| `GET /api/firmware` | | `{"version", "project", "build_date", "idf", "partition", "max_size"}` |
| `POST /api/firmware` | Raw image, `Content-Type: application/octet-stream` | Checks the ESP image header and project name, and verifies the signature (`CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT`). Writes to the other OTA slot, then `{"version", "reboot": true}` and restarts. The new image must pass its self-test or the bootloader rolls back. |
| `GET /api/update/check` | | `{"configured": false}` if no manifest address is built in (`CONFIG_RC_UPDATE_MANIFEST_URL`, the Pages manifest by default). Then reads the release manifest and returns `{"configured": true, "current", "latest", "available", "size", "notes_url"}`. `502` with `error` if the update site can't be reached, no release is published yet, or the manifest is invalid or for another board. |
| `POST /api/update/install` | `{"version"}` | Installs the version the person confirmed. First re-reads the manifest: `409` if its version has changed since the check or isn't newer than the running one, or if an install is already running. Then answers `202` `{"installing": true, "version"}` and works in the background, so the door and the page keep working: it downloads `ota.path` from beside the manifest (HTTPS, certificate checked), checks its size and SHA-256, and writes it to the other OTA slot, which also verifies its signature. |
| `GET /api/update/status` | | `{"state": "idle"}`, or while and after an install `{"state": "installing" \| "installed" \| "failed", "version", "received", "total"}`. `"installed"` adds `"reboot": true`: the controller restarts 3 s later, and the new image must pass its self-test or the bootloader rolls back. `"failed"` adds `"status"` (the HTTP status the failure maps to, such as 502) and `"error"`; nothing was installed. |
| `POST /api/reboot` | | `{}`, then restarts. |
| `POST /api/factory-reset` | `{"confirm": "factory reset"}` | Erases settings, Wi‑Fi, the admin password and all HomeKit and Matter pairings. Keeps the per-device codes in `fctry`. Then restarts into setup. |

## Release manifest

Published on GitHub Pages by `tools/package_release.sh` and CI, at `https://markab.github.io/RelayControl/<board>/manifest.json`, with the firmware pieces beside it: `bootloader.bin`, `partition-table.bin`, `otadata.bin` and `firmware.bin`, plus `merged.bin`. The web installer reads `builds`; the controller reads the rest.

```json
{
  "name": "RelayControl for Waveshare ESP32-S3-Relay-6CH",
  "version": "0.1.0",
  "board": "esp32s3-relay-6ch",
  "new_install_prompt_erase": true,
  "builds": [{ "chipFamily": "ESP32-S3", "parts": [
    { "path": "bootloader.bin", "offset": 0 }, { "path": "partition-table.bin", "offset": 32768 },
    { "path": "otadata.bin", "offset": 102400 }, { "path": "firmware.bin", "offset": 196608 } ] }],
  "ota": { "path": "firmware.bin", "size": 331776, "sha256": "…" },
  "notes_url": "https://github.com/markab/RelayControl/releases/tag/v0.1.0"
}
```

- `version` is the firmware's `PROJECT_VER`. Versions compare as dotted numbers, so 0.10.0 is newer than 0.9.0.
- `builds` lists the pieces separately, not `merged.bin`: the gaps between them hold the settings and the per-device pairing codes, and an install without "Erase device" must leave those alone.
- `board` must equal the controller's own board slug, so a manifest for another board is never acted on.
- `ota.path` is a plain file name beside the manifest; the controller refuses anything else.
- `ota.sha256` catches a damaged download before anything is written. The signature check decides whether the image is genuine.
