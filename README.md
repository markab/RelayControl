# RelayControl

Garage door controller firmware for the **Waveshare ESP32-S3-Relay-6CH**. Two relays drive the opener's momentary inputs:
- CH1 → up/stop
- CH2 → down/stop

The door is controlled from:
- **Apple Home and Siri**, over native HomeKit
- **Alexa**, over Matter
- a local web page

The full plan is in [docs/PLAN.md](docs/PLAN.md).

## Status

**Phase 1, board bring-up.** The firmware has:
- the relay driver, with an interlock so CH1 and CH2 are never on together
- the garage door state machine
- the RGB LED and buzzer
- a serial console

Wi-Fi, HomeKit, Matter and OTA come next. The configuration page already runs on the simulator, and the release pipeline (signed firmware, GitHub Releases, web installer) is in place: see [docs/RELEASING.md](docs/RELEASING.md).

## Layout

| Path | What |
|---|---|
| `components/relay_driver/` | `relay_logic` (interlock, dead time, pulses; plain C) and `relay_driver` (GPIO) |
| `components/door_logic/` | Garage door state machine (plain C): timed travel, optional reed switches |
| `main/` | `control` (single owner of relays and door), console commands, LED and buzzer |
| `web/` | The configuration page (plain HTML/JS/CSS, about 13 KB gzipped). The firmware will embed it; the simulator serves it today |
| `docs/API.md` | The device web API the page uses: auth, CSRF, relays, Wi‑Fi, pairing, firmware |
| `tools/` | `flash.sh` (build, sign, flash over USB), `package_release.sh`, `make_signing_key.sh` |
| `installer/` | Web installer page for GitHub Pages (ESP Web Tools, flashes from Chrome or Edge) |
| `test/host/` | Unit tests for the plain-C logic; run on the Mac or in CI |
| `sim/` | Network simulator: a HomeKit garage door and a Matter device for Apple Home and Alexa, no board needed ([sim/README.md](sim/README.md)) |
| `partitions.csv` | 8 MB layout with two OTA slots and a factory NVS partition for per-device secrets |

## Build and flash

Requires ESP-IDF **v6.0.2**.

Load the ESP-IDF environment:

```bash
. ~/esp/esp-idf/export.sh
```

Build:

```bash
idf.py set-target esp32s3 build
```

Flash, signed, then open the serial monitor. Use `tools/flash.sh` rather than `idf.py flash`: a controller running unsigned firmware refuses every network update ([docs/RELEASING.md](docs/RELEASING.md#signed-firmware)). Before the signing key exists, `--unsigned` flashes anyway for bring-up:

```bash
tools/flash.sh -p /dev/cu.usbmodem*
```

```bash
idf.py -p /dev/cu.usbmodem* monitor
```

## Host tests (no toolchain needed)

```bash
make -C test/host
```

## Console commands (bring-up)

| Command | Does |
|---|---|
| `info` | Firmware version, chip, flash size, PSRAM, heap, MAC |
| `relay <1-6> on\|off\|pulse [ms]` | Drive one relay; door relays are interlocked and cut off after 2 s |
| `alloff` | Every relay off |
| `door open\|close\|stop\|status` | Drive the door through the state machine |
| `identify` | Blink the LED and beep |
| `beep [hz] [ms]`, `led r g b` | Test the buzzer and LED |

## Bring-up checklist

- [ ] `info`: flash size (the partition table assumes 8 MB) and PSRAM
- [ ] Relays click on `relay N on` and are off after reset or power-up (`RC_RELAY_ACTIVE_HIGH` in menuconfig)
- [ ] CH5 and CH6 (GPIO45/46, strapping pins) don't click during boot
- [ ] Console works over USB-C (otherwise switch the console to UART in `sdkconfig.defaults`)
- [ ] `relay 1 on` followed by `relay 2 on` is refused (interlock)
- [ ] Wired to the opener: `door open`, `door close` and `door stop` behave as expected
- [ ] Find out how the opener stops: does pressing the same direction again stop it, or the opposite one?
- [ ] Time a full open and a full close, to set the travel time
- [ ] Find free Pico-header GPIOs for the future reed switches
