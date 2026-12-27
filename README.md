# RelayControl

Garage door controller firmware for the **Waveshare ESP32-S3-Relay-6CH**, a six-relay ESP32-S3 board. Two of its relays press the door opener's up and down buttons, and the door appears as a real garage door in:

- **Apple Home**, with Siri, Apple Watch and CarPlay, over native HomeKit;
- **Alexa** (and Google Home or SmartThings), over Matter;
- its own **web page** on your network, for setup and testing.

It needs no cloud service or account of its own. Commands stay on your home network, except when Apple Home or Alexa relays them from outside through your Apple home hub or Echo.

> **Status: early releases.** Wi‑Fi, the web page, Apple Home, Alexa (Matter) and signed updates over the network run on a real board, tested on the bench ([bring-up results](docs/BRINGUP.md#results)). Not yet tested with a real opener: the wiring, travel time and pulse length, door sensors, Alexa voice control, rolling back from a faulty update, and recovery from power cuts. Check those before relying on it. The [simulator](sim/README.md) runs the same web page and pairs with Apple Home on a Mac.

The [installation and user manual](docs/manual/RelayControl-manual.pdf) (PDF) covers wiring, setup, the touchscreen remote, testing and troubleshooting.

## Contents

- [How it works](#how-it-works)
- [In Apple Home](#in-apple-home)
- [In Alexa](#in-alexa)
- [Wiring](#wiring)
- [Installing](#installing)
- [First setup](#first-setup)
- [The web page](#the-web-page)
- [Several controllers](#several-controllers)
- [Updates](#updates)
- [Security](#security)
- [Door position without sensors](#door-position-without-sensors)
- [Hardware](#hardware)
- [Building it yourself](#building-it-yourself)
- [The simulator](#the-simulator)
- [Repository layout](#repository-layout)

## How it works

Most garage door openers have terminals for wall buttons: a common terminal plus **up/stop** and **down/stop** inputs. Bridging an input to common for half a second is a button press. RelayControl does that with the board's relays:

| Relay | Default use | Press means |
|---|---|---|
| CH1 | Door **open** | up, or stop while moving |
| CH2 | Door **close** | down, or stop while moving |
| CH3–CH6 | Unused | can be set to a momentary button, switch or light |

The relays are interlocked: open and close can never be pressed together, with a short gap between them. They only ever pulse, and they are all off at power-up and after a crash.

## In Apple Home

The door is a **Garage Door Opener** tile, the same as a certified opener:

- Tap to open or close. The tile shows Opening, Open, Closing and Closed.
- "Hey Siri, open the garage door." iPhone asks you to unlock first, as it does for every garage door.
- CarPlay shows a garage button as you arrive home.
- Away from home, and for automations, you need an Apple home hub (HomePod or Apple TV).

Apple Home has no Stop button for garage doors. Tapping while the door is moving reverses it: the controller stops the door, waits a second, then sends it the other way. To stop it and leave it stopped, use the web page.

To add it: in the Home app, **Add Accessory**, then scan the HomeKit QR code on the controller's **Apple Home** tab. It isn't certified by Apple, so tap **Add Anyway** when asked.

## In Alexa

Alexa has no Matter garage door type, so the door appears as an **open/close cover** (Matter Window Covering): "Alexa, open the garage door" and "Alexa, close the garage door" work, as do routines.

Alexa doesn't ask for a voice PIN for covers. Anyone within earshot of an Echo could say "open". If that matters to you, switch off **Allow open from Alexa** on the controller's Alexa tab: Alexa can then close the door but not open it, and tells you an open didn't work.

To add it: in the Alexa app, **Devices → + → Add Device → Matter**, and scan the Matter QR code on the controller's **Alexa / Matter** tab. One controller can be added to Alexa and Google Home at the same time.

Add it to Apple Home through HomeKit only, not through Matter as well, or it appears twice.

## Wiring

**Disconnect the opener's power before wiring.** The opener's own safety beam and force limits stay in charge: RelayControl only presses its buttons.

1. Opener **common** to **COM** of both CH1 and CH2.
2. Opener **up/open** input to **NO** of CH1.
3. Opener **down/close** input to **NO** of CH2.

The relays are dry contacts, so they work with low-voltage button inputs such as 5 V or 24 V. Check your opener's manual for its terminals. Openers with a single button input that cycles open-stop-close aren't supported yet.

Power the board from 7–36 V DC on its screw terminals, or 5 V over USB-C.

## Installing

Use Chrome or Edge on a desktop, and the **[web installer](https://markab.github.io/RelayControl/)**. Plug the board in by USB-C, press **Install** and choose its serial port. No software to download.

The installer is for the first flash and for recovery. After that, the controller updates itself from its web page.

To build and flash it yourself instead, see [Building it yourself](#building-it-yourself).

## First setup

How the full firmware sets up (not yet tried on a board).

1. The controller starts its own Wi‑Fi network, `RelayControl-XXXX`. Its password is shown on the USB console at first start, which the web installer can display (**Logs & console**).
2. Join that network and open `http://192.168.4.1`. Choose an admin password, then pick your home Wi‑Fi on the **Wi‑Fi** tab.
3. The controller joins your Wi‑Fi and is then at `http://relaycontrol-xxxx.local` (or its IP address from your router).
4. Add it to Apple Home and Alexa as above.

Adding it to Alexa or Google first also works: Matter pairing over Bluetooth gives the controller your Wi‑Fi details. The admin password can still only be set from the setup network, so hold **BOOT** for 5 seconds, join `RelayControl-XXXX` and open `http://192.168.4.1` to set it.

Holding the board's **BOOT** button for 5 seconds (one beep) starts the setup network again, for 15 minutes, and keeps the saved Wi‑Fi. Holding it on to 10 seconds (two lower beeps) also forgets the saved Wi‑Fi, and the setup network then stays on until a new network joins. Either way the admin password, relay roles and Apple Home and Matter pairings are kept; a full reset is on the Firmware tab.

If the controller can't reach its Wi‑Fi for 2 minutes, for example after switching it to a network that doesn't work, it turns the setup network on by itself and keeps it on until Wi‑Fi is back. It keeps trying the saved network meanwhile, and closes the setup network as soon as it rejoins, unless someone is using it.

## The web page

Minimal and quick, served by the controller itself with nothing loaded from the internet.

| Tab | What it does |
|---|---|
| **Control** | Open, Stop and Close, with the door's position. A test button for every relay, and the controller's details |
| **Relays** | Each relay's role (door open, door close, momentary button, switch, light or unused), pulse length, the door's opening and closing times, how a moving door is stopped, and door sensors |
| **Wi‑Fi** | Change network, device name and hostname |
| **Apple Home** | HomeKit QR code and setup code, pairing status, reset pairing |
| **Alexa / Matter** | Matter QR code and code, paired apps, allow-open switch, device type |
| **Firmware** | Version, check for and install updates, install from a file, restart, factory reset |
| **Security** | Change the admin password; create and remove access keys for remotes |

**Identify**, at the top, flashes the controller's LED and beeps, to find the right box.

## Several controllers

Each controller has its own identity, from its chip's MAC address:

- hostname `relaycontrol-xxxx.local`, and setup network `RelayControl-XXXX`;
- its own HomeKit and Matter setup codes, generated on first start and never the published defaults;
- a name you choose ("Garage Left"), shown in its web page and offered to the apps.

## Updates

New versions are published on this repository's [Pages site](https://markab.github.io/RelayControl/). On a controller's **Firmware** tab, **Check for update** shows whether a newer version exists, with a link to what's new. Nothing installs until you press **Install** and confirm. The door keeps working while it downloads; the controller restarts once the update is written.

Every image is signed. A controller only installs one signed with the same key as the firmware it's running, checks the download first, and goes back to the previous version by itself if the new one fails to start properly.

Until the first release is published, **Check for update** says there isn't one yet; **Install from file** takes any signed `firmware.bin`.

## Security

- **No default password.** The first visit to the web page must set one, and only from the controller's own setup network, so nobody else on your home network can claim it first. It's stored as a salted PBKDF2 hash.
- **Sessions** use a cookie that scripts can't read and other sites can't send. Every change also needs a per-session token, so another web page can't act on your behalf.
- **Wrong passwords** lock login out after 5 attempts from the same device, for 30 seconds at first, doubling up to 15 minutes. Other devices can still log in.
- **Remotes**, such as a wall panel, don't get the admin password. Each gets its own access key, created on the Security tab, which can only open, close and stop the door and read its state. The key itself is never sent over the network: every request is signed with it, and a recorded request can't be sent again. Remove a key and that remote stops working. Anyone who has a key's code can work the door, so treat it like a door key.
- **Firmware** must be signed with the project's key ([docs/RELEASING.md](docs/RELEASING.md)).
- **HomeKit and Matter** pair with a per-controller secret and encrypt all their traffic.
- The **setup network** only runs when the controller isn't set up, after a BOOT press, or after its Wi‑Fi has been down for 2 minutes. A 5-second press closes it after 15 minutes; otherwise it closes once Wi‑Fi is back. It uses WPA2 with a per-controller password.

The web page is plain HTTP on your home network. Keep the controller on a network you trust, and keep its box somewhere secure: anyone with physical access can re-flash it over USB.

## Door position without sensors

The controller has no sensor on the door by default, so it works out the position from what it was told: after **open**, it says Opening for the time the door takes to open, then Open. Time a full open and a full close, and set both on the Relays tab.

It can't know about the door being moved some other way: the wall button, a remote, the opener reversing on an obstacle, or a press the opener missed. After a power cut it assumes the door is where it last came to rest (open or closed).

For a true position, fit a **reed switch** at the closed position (and optionally the open one) and enable it on the Relays tab. The state then comes from the switch, and Apple Home is told about an obstruction if the door doesn't arrive in time.

- **Wiring:** each switch goes between its GPIO and any GND pin on the board's headers: GPIO4 (H1 pin 15) for the closed sensor and GPIO5 (H1 pin 14) for the open one, say. Never connect a sensor input to 5 V or to the opener's terminals.
- **Switch type:** use a normally open switch, or COM and NO of a three-wire one, and leave the magnet setting on **present**. A normally closed switch works with **absent**, but then a broken wire looks like the door being at that end, so it could show as closed when it isn't.
- **If the door goes past the switch:** a switch should stay operated while the door rests at that end. If the door stops a little beyond it, set **At full travel, the door** to **goes past the switch**, separately for each switch: the door then counts as closed (or open) as it passes, and as leaving when it passes again. That can't confirm the door is still closed, so at the closed end a longer or second magnet is better.
- **Debounce:** a sensor must hold a new reading for 50 ms before it counts. Raise it, up to 500 ms, if the state flickers.

## Hardware

**Waveshare ESP32-S3-Relay-6CH**: ESP32-S3, six 10 A relays with NO and NC contacts, an RGB LED, a buzzer, RS485, a USB-C port and an SMA antenna connector.

| Function | GPIO |
|---|---|
| Relays CH1–CH6 | 1, 2, 41, 42, 45, 46 |
| RGB LED (WS2812) | 38 |
| Buzzer | 21 |
| BOOT button | 0 |

CH5 and CH6 are on the chip's strapping pins and may click briefly at power-up, so the door uses CH1 and CH2.

## Building it yourself

Requires **ESP-IDF v6.0.2** (`~/esp/esp-idf`).

```bash
. ~/esp/esp-idf/export.sh
idf.py set-target esp32s3 build
```

Flash with `tools/flash.sh`, not `idf.py flash`. It signs the image first: a controller running unsigned firmware refuses every network update ([why](docs/RELEASING.md#signed-firmware)). Without the project's signing key, make your own with `tools/make_signing_key.sh`; your controllers then only take updates you sign.

```bash
tools/flash.sh -p /dev/cu.usbmodem*
```

```bash
idf.py -p /dev/cu.usbmodem* monitor
```

Unit tests for the relay and door logic, with no ESP toolchain:

```bash
make -C test/host
```

### Bring-up console (the build on `main`)

| Command | Does |
|---|---|
| `info` | Firmware version, chip, flash size, PSRAM, free memory (now, lowest, largest block), MAC |
| `tasks` | Each task's least free stack since start-up, to size stacks |
| `relay <1-6> on\|off\|pulse [ms]` | Drive one relay; door relays are interlocked and cut off after 2 s |
| `alloff` | Every relay off |
| `door open\|close\|stop\|status` | Drive the door through the state machine |
| `wifi` | The saved network, why joining it last failed, and every network a scan hears: signal, channel, security, access point |
| `identify` | Blink the LED and beep |
| `beep [hz] [ms]`, `led r g b` | Test the buzzer and LED |

The log also shows each new low of free memory (`mem: new low`), 2 KB at a time after start-up, with Apple Home sessions and page loads logged beside it, and any allocation that fails.

### Bring-up checklist

The first run on a board, from the first flash to pairing, memory and update tests: [docs/BRINGUP.md](docs/BRINGUP.md).

Releases and the Pages site: [docs/RELEASING.md](docs/RELEASING.md). The full design: [docs/PLAN.md](docs/PLAN.md).

## The simulator

`sim/` runs on a Mac (Node.js) and appears on your network as a HomeKit garage door and a Matter device, with the real web page. It's for trying Apple Home, Alexa and the page without a board. See [sim/README.md](sim/README.md).

```bash
cd sim && npm install && npm start
```

## Repository layout

| Path | What |
|---|---|
| `main/` | Start-up order, update self-test, status LED and BOOT button, console commands |
| `components/control/` | The single owner of relays and door: roles, sensors, position; LED and buzzer |
| `components/relay_driver/` | Relay interlock, dead time and pulses (`relay_logic`, plain C) and the GPIO driver |
| `components/door_logic/` | Garage door state machine (plain C): timed travel, optional reed switches |
| `components/settings/` | Saved settings (NVS) and the per-device identity: setup codes, setup network password |
| `components/net/` | Wi‑Fi, the setup network, `relaycontrol-xxxx.local` and network time |
| `components/web_ui/` | Web server: the page, login and the API in `docs/API.md` |
| `components/updater/` | Firmware install from an upload or from the Pages release |
| `components/homekit_bridge/` | Apple Home (esp-homekit-sdk, in `third_party/`) |
| `components/matter_bridge/` | Matter for Alexa and Google (esp-matter) |
| `web/` | The web page (plain HTML, JavaScript and CSS, about 13 KB gzipped) |
| `docs/API.md` | The controller's web API and the release manifest format |
| `installer/` | The web installer page published on Pages |
| `tools/` | `flash.sh`, `package_release.sh`, `make_signing_key.sh`, `remote_client.py` (works the door with a remote access key) |
| `test/host/` | Unit tests for the plain-C logic |
| `sim/` | Network simulator |
| `partitions.csv` | 8 MB layout: two OTA slots and a factory partition for per-device codes |

## License

[MIT](LICENSE), except for code from others, which keeps its own license:

| Where | What | License |
|---|---|---|
| `third_party/esp-homekit-sdk` | Espressif's HomeKit SDK (a submodule) | [Espressif MIT](https://github.com/espressif/esp-homekit-sdk): for use on Espressif chips only |
| `installer/vendor/esp-web-tools` | [ESP Web Tools](https://github.com/esphome/esp-web-tools) | Apache 2.0 |

ESP-IDF, esp-matter and the other components are downloaded when building, under their own licenses.

Apple Home, HomeKit, Siri and CarPlay are trademarks of Apple Inc. Alexa is a trademark of Amazon. RelayControl isn't certified by or affiliated with either.
