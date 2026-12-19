# RelayControl simulator

A stand-in for the controller board that runs on your Mac and appears on the local network as:
- a native **HomeKit Garage Door Opener**, for Apple Home, Siri and CarPlay
- a **Matter** device, for Alexa (and Google / SmartThings)

It lets you check how Apple Home and Alexa present and control the door before the firmware's HomeKit and Matter stacks exist. Relay "clicks" are printed, and the door travels on a timer.

It is **not** the firmware. It doesn't test the relay wiring, memory limits or the ESP code. The door logic mirrors `components/door_logic`.

## Run

```bash
cd sim
npm install
npm start
```

The first time, macOS asks whether Node (or your terminal) may **find devices on your local network**. Click **Allow**. Without it, neither Apple Home nor Alexa can discover the simulator. To change it later: System Settings → Privacy & Security → Local Network.

The simulator prints:
- a HomeKit QR code and setup code
- a Matter QR code and manual code
- the configuration page URL, `http://<your-mac>:808N`, which also works from your phone

Keys while it runs: `o` open, `c` close, `s` stop, `i` identify, `q` quit.

## Configuration page

The simulator serves the board's real configuration page (`../web`) and implements its API (`../docs/API.md`). The first visit asks for an admin password. After that you can:
- drive the door and test each relay (interlock and dead time apply)
- assign relay roles
- change the Wi‑Fi, name and hostname
- see the HomeKit and Matter QR codes and reset the pairing
- try a firmware upload
- change the password
- create access keys for remotes, and try one with `../tools/remote_client.py 127.0.0.1:808N`

Settings are kept in `.state/N/settings.json`, as the board keeps them in NVS.

Simulated or not yet real here:
- Wi‑Fi scanning returns a fixed list, and saving doesn't reconnect anything.
- Firmware upload checks the image header and project name but not the signature, and installs nothing.
- Restart and factory reset log you out.
- Only the garage door is exposed to HomeKit and Matter, whatever the relay roles say.

Forgot the password: stop the simulator and remove `"admin"` from `.state/N/settings.json`.

Tests for the API, including login throttling, CSRF and validation:

```bash
npm test
```

## Options

| Option | Effect |
|---|---|
| `--name "Garage Left"` | Name shown in the apps; saved per instance |
| `--instance N` | Run several controllers side by side; each keeps its own identity, codes and pairings (`.state/N/`) |
| `--matter-type window` | Default. Matter Window Covering, which Alexa documents support for. Saved; also on the page |
| `--matter-type closure` | Matter 1.5 Closure tagged GarageDoor. The correct type, but app support is unconfirmed, so this is the test |
| `--close-only` | Refuse OPEN from Matter/Alexa, the firmware's "allow open" option switched off. Saved; also on the page |
| `--no-homekit` / `--no-matter` | Run only one side |
| `--travel 15` | Door travel time in seconds. Saved; also on the page |
| `--update-manifest M` | Release manifest for the Firmware tab's "Check for update": a URL, or a file such as `../dist/esp32s3-relay-6ch/manifest.json` from `tools/package_release.sh`. Without it, online updates show as not available, as on a controller built while the repository is private |
| `--interface en0` | Network interface to advertise on. Default: the one with the default route. `all` advertises on every interface (not recommended) |

Example, two controllers:

```bash
npm start -- --instance 1 --name "Garage Left"
npm start -- --instance 2 --name "Garage Right" --matter-type closure
```

## What to try

1. **Apple Home (HomeKit):** Add Accessory → scan the HomeKit code → Add Anyway.
   - Check for a garage tile.
   - Try "Hey Siri, open the garage door".
   - Check the CarPlay garage button.
   - Tap Identify during setup.
2. **Alexa (Matter):** Alexa app → Devices → + → Add Device → Matter → scan the Matter code.
   - Note what device type Alexa shows.
   - Try "Alexa, open/close the garage door".
   - Try `--close-only`.
3. **Closure test:** pair an instance started with `--matter-type closure` and note whether Alexa accepts it and what it shows. Apple Home needs a home hub (HomePod or Apple TV) to add Matter devices. Pairing the same instance to Apple through both HomeKit and Matter creates two tiles; use `--no-homekit` for that test.

## Troubleshooting

- **Apple Home shows "Updating…", then "No Response", and commands arrive 10 s or more late.** The phone is trying unreachable addresses. A Mac advertises every interface it has (VPN tunnels, AirDrop, Ethernet and Wi-Fi), so the simulator advertises on one interface only. The startup line `Network interface:` shows which one. If it's wrong, pass `--interface`: `en0` is usually Ethernet and `en1` Wi-Fi (`ifconfig` lists them).
- **Nothing finds the simulator.** Check that macOS allows the terminal on the local network (see Run), and that the phone and the home hub or Echo are on the same network or VLAN as the Mac.

## Reset

- Remove an instance's pairings and identity: delete `sim/.state/N/` and remove the accessory in the app.
- For Matter, also remove the device in the Alexa app before re-pairing.
- Matter log detail: `MATTER_LOG_LEVEL=info npm start`
