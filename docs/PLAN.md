# RelayControl: Garage Door Controller Firmware Plan

## Context
You want a garage-door controller built on the **Waveshare ESP32-S3-Relay-6CH**. Two of its relays drive the opener's momentary inputs, COM+CH1 for up/stop and COM+CH2 for down/stop. The opener holds those inputs at about 5 V, so the relay's dry contacts simply bridge them. The door must appear as a **garage door with open/close** in **Apple Home (Siri)** and **Alexa**. That means native HomeKit for Apple and Matter for Alexa (see decision 2). It also needs a secure configuration page for Wi‑Fi, relay roles and test controls, plus OTA updates. Bluetooth control is a later, optional item. Several controllers may share one network, so each must be clearly distinguishable. The repo is empty apart from `.gitattributes`, so everything here is new.

### Confirmed board facts (Waveshare docs)
| Function | GPIO |
|---|---|
| Relay CH1 / CH2 / CH3 / CH4 / CH5 / CH6 | 1 / 2 / 41 / 42 / 45 / 46 |
| WS2812 RGB LED | 38 |
| Buzzer (passive) | 21 |
| BOOT button | 0 |
| RS485 TX / RX | 17 / 18 |

- Relays are 10 A, with NO and NC contacts, behind optocouplers. Power is 7–36 V or 5 V over USB‑C. There is an SMA antenna connector.
- **GPIO45 and GPIO46 are strapping pins**, so CH5 and CH6 may glitch at boot. Default the garage door to CH1 and CH2.
- To check on the board tomorrow: flash size, PSRAM (esptool), relay polarity, boot glitches, and which Pico-header GPIOs are free for future reed switches.

## Key technical decisions
1. **Framework: ESP-IDF v5.x with Espressif `esp-matter`**, in C/C++. This is the most complete Matter stack and supports dynamic endpoints, signed OTA and rollback. Arduino's Matter layer is too limited for a closure device. CI builds use Espressif's Docker image.
2. **How the door appears in the home apps. Apple Home support has been checked, and it decides the design.**
   - **Apple Home does not show a Matter device as a garage door today.** Matter 1.5 (Nov 2025) added a *Closure* (0x0230) garage-door type, but I found no evidence that Apple Home accepts it. Users through Apr 2026 report Matter garage devices "still showing as a shade". One maintainer states that a garage tile and CarPlay are "not possible until Apple adds Matter 1.5 support". A Tasmota Closure PR (Sep 2026) lists SmartThings as the only tested controller. A Matter *Window Covering* does work in Apple Home, but it appears as a blind.
   - **Native HomeKit (HAP) is the only proven way to get a real Garage Door tile in Apple Home.** HomeKit has a dedicated Garage Door Opener service, with Siri ("Hey Siri, open the garage door") and CarPlay. For garage doors, Siri asks you to unlock your iPhone first, which is a useful security property.
   - **Alexa:** Amazon's Matter category list shows only *Window Covering* under closures, with no garage-door type. Alexa therefore controls it as an open/close cover ("Alexa, open the garage door").
   - **Design: the device runs two protocols in one firmware.**
     - **Apple Home and Siri** use **native HomeKit (HAP)** via Espressif's `esp-homekit-sdk`, presented as a true *Garage Door Opener*.
     - **Alexa (and Google)** use **Matter**. The door is a *Window Covering*, with a config switch to present it as a *Matter 1.5 Closure* once Alexa or Apple support it.
     - Pair Apple through HAP only, not through Matter, to avoid a duplicate tile.
   - **Risk:** both stacks must fit in RAM together, which is checked in Phase 3. If they don't fit, the fallback is a Matter-only build, where Apple shows the door as a shade. That fallback needs your decision.
   - **Alexa voice security:** because the door is a cover, Alexa won't ask for a voice PIN. Add a per-device option, **"Allow OPEN from Alexa/Matter"**, so you can make Alexa close-only if you want.
3. **Wi‑Fi and BLE together: yes.** The ESP32-S3 shares one radio between them. Matter already uses BLE to commission, which also hands over the Wi‑Fi credentials securely. Local BLE control is deferred to Phase 6, after a RAM check.
4. **Door state.** Sensors are designed in but optional. v1 runs without sensors and assumes the state from the last command plus a configurable travel time. Reed-switch inputs (closed limit, optional open limit) can be enabled in config later, and the reported state then becomes real.

## Architecture (ESP-IDF components)
```
main/                  app_main: boot order, safe relay init first
components/
  relay_driver/        GPIO control, pulse timing, interlock (never CH-up and CH-down together),
                       all relays forced off at boot and on crash
  device_model/        relay "roles" → logical devices (see below); persisted in NVS
  door_logic/          garage-door state machine (opening/open/closing/closed/stopped/unknown),
                       travel-time estimate, optional sensor inputs, debounce
  matter_bridge/       builds Matter endpoints from device_model; Identify cluster → LED/buzzer
  homekit_bridge/      HAP accessories from device_model (Garage Door Opener, Switch, Lightbulb);
                       per-device random setup code + QR; Identify → LED/buzzer
  net/                 Wi‑Fi STA, setup SoftAP, mDNS, SNTP
  web_ui/              esp_http_server, auth, REST API, embedded gzipped static UI (no CDN)
  ota/                 HTTPS/upload OTA, signature check, rollback self-test
  status_led/          WS2812 + buzzer patterns
web/                   source for the config UI (plain HTML/JS/CSS, bundled at build)
.github/workflows/     build.yml: every push builds; main and v* tags sign, package, release, publish to Pages
tools/                 flash.sh, package_release.sh, make_signing_key.sh (docs/RELEASING.md)
installer/             ESP Web Tools page for GitHub Pages
```

### Relay roles (assignable per channel on the config page)
| Role | Uses | Presented as |
|---|---|---|
| Garage door | Open relay and Close relay (two channels), or a single-button mode; optional sensor GPIOs | HomeKit: Garage Door Opener. Matter: Window Covering (or Closure) |
| Momentary button | 1 relay, configurable pulse length | HomeKit: Switch that turns off after the pulse. Matter: On/Off with auto-off |
| Switch (latching) | 1 relay | HomeKit: Switch. Matter: On/Off plug-in unit |
| Light | 1 relay | HomeKit: Lightbulb. Matter: On/Off light |
| Unused | none | not exposed |

Defaults: Garage door uses Open = CH1 and Close = CH2, with a 500 ms pulse, a minimum gap between pulses, and the interlock. Changing roles changes the Matter endpoints. The UI will warn that Apple Home and Alexa may need the device removed and re-paired.

### How it works with Apple Home (HomeKit)
- **Pairing**: in the Home app, choose Add Accessory and scan the HomeKit QR code on the config page. Tap "Add Anyway" at the uncertified prompt, then pick a room and name. The device is found on the LAN by Bonjour, and no cloud or bridge is involved.
- **Tile mapping**: tapping Open sets the HomeKit target to open, and the device pulses the **Open relay (CH1)**. Close pulses the **Close relay (CH2)**. The tile shows Opening, Open, Closing and Closed. Without sensors this state comes from the timed estimate; with reed switches it comes from the switches. *Obstruction* is flagged if a sensor-equipped door doesn't reach its end position in time. HomeKit has no Stop button: tapping while the door is moving sends the opposite command, which your opener treats as stop. Stop is also on the web page.
- **Siri, Watch and CarPlay**: "Hey Siri, open the garage door". iOS requires an unlocked iPhone or Face ID for garage doors. CarPlay shows a garage button.
- **Remote access and automations** need an Apple home hub (HomePod or Apple TV). The hub relays commands end to end encrypted, and the controller itself never talks to the internet.
- Several controllers appear as separate accessories, each with its own name. Identify during setup blinks that board's LED.

### Multiple controllers on one network
- **Unique identity per board**, derived from the MAC: hostname `relaycontrol-XXXX.local`, setup AP `RelayControl-XXXX`, and a Matter serial number.
- **User-set device name** (for example "Garage Left"), shown in the web UI, mDNS and the Matter NodeLabel or BasicInformation, so the apps show it.
- **Unique onboarding per board**: the Matter passcode and discriminator, and the HomeKit setup code and setup ID, are generated randomly on first boot and stored in the NVS factory partition. Defaults such as Matter's 20202021 are never used. Both QR codes and both manual codes are shown on the config page.
- **Identify**: an "Identify" button in the web UI, and Matter Identify from the apps, blink the RGB LED and beep so you can find the right box.
- The web UI header always shows the name, hostname, IP and firmware version.

### Config web page (minimal and functional)
- **Status**: name, IP, RSSI, uptime, firmware version, door state, relay states.
- **Control**: Open, Close and Stop buttons, plus a per-relay pulse or toggle for testing.
- **Relays**: role assignment, pulse length, travel time, sensor GPIOs (optional).
- **Wi‑Fi**: scan and choose an SSID, password, hostname, device name.
- **Apple Home**: HomeKit QR code and setup code, paired status, reset HomeKit pairing.
- **Matter (Alexa)**: QR code and pairing code, list of paired fabrics, remove fabrics, "allow open" toggle, presentation (Window Covering or Closure).
- **Security**: change admin password.
- **Firmware**: upload a signed `.bin`, check for a release (after the repo goes public), reboot, factory reset.

## Security (unit in a secure area, on the home LAN)
- **No default credentials.** On first visit, setting an admin password is mandatory. It is stored as a salted PBKDF2 hash in NVS.
- **Setup AP** runs only when unconfigured, or after holding BOOT for 5 s, and closes after 15 minutes. It uses WPA2 with a per-device random password, printed on the USB serial log and on the Identify LED/serial at first boot. Matter BLE commissioning can be used instead.
- **Web sessions**: random session token, HttpOnly and SameSite=Strict cookie, CSRF token on every POST, login rate-limit and lockout, idle timeout.
- **HTTPS** with a per-device self-signed certificate (browser shows a one-time warning). HTTP redirects to HTTPS. If RAM is too tight alongside Matter, fall back to HTTP on the LAN only, behind auth, and tell you.
- **Signed firmware**: OTA images are signed (`CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT`, ECDSA). The private key stays off the device and lives in a GitHub Actions secret and on your Mac. The device rejects unsigned images.
- **Rollback**: a new image must pass a self-test (Wi‑Fi up, web server up, relays safe) and mark itself valid, or the bootloader reverts it.
- **Matter and HomeKit**: both pair with a per-device secret and encrypt all traffic (Matter PASE/CASE, HomeKit SRP and ChaCha20). Because the device is uncertified, Apple Home and Alexa each show an "uncertified accessory" prompt, which you accept once per device. The HomeKit open-source SDK is licensed for personal, non-commercial use, which fits this project.
- **Alexa caution**: a Window-Covering fallback would let anyone within earshot say "open" with no voice PIN. Alexa's PIN only applies to its native garage-door category. This is noted at the Phase 3 decision.
- **Optional later hardening**: flash encryption and hardware Secure Boot v2. These burn eFuses irreversibly, so they need a separate decision.
- **Physical safety**: relays are off at boot, the up/down interlock is enforced in the driver, there is a maximum pulse length, and a watchdog. The door's own safety beam and limits remain the authority.

## Phases (commit often; main until the first release)
**Phase 0, today (no board needed)**
- Install ESP-IDF and esp-matter on the Mac (about 3 GB).
- Project skeleton, `.gitignore`, README, partition table: nvs, fctry, otadata, ota_0, ota_1, sized once flash is confirmed.
- `build.yml` CI that compiles on every push.

**Phase 1, board bring-up (tomorrow)**
- Read the chip and flash info, then flash a blink, buzzer and relay test over USB.
- Confirm relay polarity and the GPIO45/46 boot behaviour.
- `relay_driver` with interlock, plus a serial console for test commands.
- Wire to the opener and confirm that a 500 ms pulse moves the door.

**Phase 2, Wi‑Fi, config store and web UI v1**
- Setup AP, STA, mDNS name, admin password, Control page and Relays page.
- The page (`web/`) and its API contract (`docs/API.md`) were built first against the simulator. The firmware serves the same files gzipped (`EMBED_FILES`) and implements the same API. The simulator's API tests (`sim/test/`) describe the expected behaviour.

**Phase 3, HomeKit and Matter**
- 3a: HomeKit Garage Door Opener. Pair with Apple Home and test the tile, Siri and CarPlay.
- 3b: Matter Window Covering for Alexa, with the "allow open" option. Also try the Closure type against Alexa and Apple and record what each shows.
- 3c: **RAM and coexistence check with both stacks running.** If they don't fit, stop and decide the fallback with you.
- 3d: other relay roles, Identify, and unique setup codes for both stacks.

**Release and OTA pipeline: mirror `~/GitHub/SigenStorPanel`**
- Use its `build.yml`, `tools/package_release.sh` and `docs/RELEASING.md`, adapted from PlatformIO to ESP-IDF.
- Every push builds.
- A push to main publishes `manifest.json`, the firmware and a web installer to GitHub Pages. Devices read the manifest without a token.
- A `v*` tag must match the firmware version and cuts a GitHub Release.
- The ELF is kept so crashes can be decoded.

**Phase 4, OTA**
- Done ahead of the board (Dec 2026): signed-app config (RSA-3072, verified on update, no eFuses), signing tools, release packaging and Pages manifest, web installer, and the update check and install API, page and simulator (docs/RELEASING.md, docs/API.md).
- Firmware side written on `develop` (Dec 2026): upload and online install (`components/updater`, HTTPS with the certificate bundle, size and SHA-256 checked, signature checked by `esp_ota_end`), and the rollback self-test. Still to do on the board: a real update and a deliberate bad-update test.
- Repo public, Pages on and `CONFIG_RC_UPDATE_MANIFEST_URL` pointing at it (Dec 2026). Updates always need a **confirm before apply** on each device.

**Phase 5, release v0.1.0**
- Security review pass.
- Tag `v0.1.0`: `build.yml` signs and attaches the firmware to the GitHub Release (pipeline already built).
- I ask you before each tag, push and device update.
- Then create the **`develop`** branch. Work continues there and merges to `main` via PR for each release.

**Phase 6, optional**
- Reed-switch sensors.
- Local BLE control: a GATT service with LE Secure Connections bonding and a passkey, added only if RAM allows next to Matter.
- Optional: RS485 or other I/O.

## Sources for the Apple Home and Alexa findings
- [home-assistant-matter-hub discussion #55](https://github.com/RiDDiX/home-assistant-matter-hub/discussions/55): Matter garage shows as a shade in Apple Home, Jan–Apr 2026.
- [Tasmota PR #25080](https://github.com/arendst/Tasmota/pull/25080): Matter Closure garage door, tested with SmartThings only, Sep 2026.
- [Shelly Matter issue #45](https://github.com/automatous-io/shelly-1-gen4-matter-thread/issues/45): Closure support still a request, Sep 2026.
- [homekit.reviews, Aug 2026](https://homekit.reviews/blog/matter-homekit-device-types-supported-apple-home/): the garage door appears as a HomeKit category, not as a Matter one.
- [Amazon: Alexa-supported Matter categories](https://developer.amazon.com/docs/alexa/smarthome/supported-matter-device-categories.html): Window Covering is the only closure type listed.
- [CSA: Matter 1.5 announcement](https://csa-iot.org/newsroom/matter-1-5-introduces-cameras-closures-and-enhanced-energy-management-capabilities/)
- [Waveshare ESP32-S3-Relay-6CH docs](https://docs.waveshare.com/ESP32-S3-Relay-6CH): pin map.

## Verification
- **Host unit tests** (ESP-IDF `linux` target with Unity) for the door state machine, interlock, pulse timing and role-to-endpoint mapping, run in CI.
- **On-board checklist** in each phase ([BRINGUP.md](BRINGUP.md) is the full one for the first board):
  - Relays stay off through reset and power-cycle, including the GPIO45/46 check.
  - Both relays can never close together, even with rapid commands.
  - The door opens, closes and stops from the web page, the Apple Home Garage Door tile, Siri, CarPlay, the Alexa app and Alexa voice.
  - The "allow open" toggle blocks open from Alexa.
  - Two boards on the LAN show distinct names, hostnames and QR codes, and Identify blinks the right one.
  - The web UI rejects bad login, missing CSRF token and an unsigned OTA image.
  - A deliberately bad OTA rolls back.
  - Behaviour is checked after a Wi‑Fi drop and router reboot.
