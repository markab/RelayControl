# Board bring-up

A step-by-step checklist for the first time the firmware runs on a Waveshare ESP32-S3-Relay-6CH. Work through it in order: each stage relies on the one before. Tick each box, and write what you see in the **Results** table at the end. Anything that doesn't match is a bug to fix on `develop` before the first release.

The release, merging to `main` and tagging, comes after this. Each of those is asked about separately ([RELEASING.md](RELEASING.md)).

**You need:**

- the board and a USB-C data cable;
- the Mac with ESP-IDF v6.0.2 and the signing key at `~/.relaycontrol/signing_key.pem`;
- an iPhone with the Home app, and an Echo with the Alexa app;
- for stage 4 only, access to the opener's wall-button terminals, and a screwdriver.

Every shell command runs from the repository root, on `develop`, after:

```bash
. ~/esp/esp-idf/export.sh
```

## 1. First connection

Nothing is wired to the relays yet.

1. Plug the board into the Mac and find its port:

   ```bash
   ls /dev/cu.usb*
   ```

   The board's USB-C goes straight to the ESP32-S3, so expect `/dev/cu.usbmodem…`. A `/dev/cu.wchusbserial…` or `/dev/cu.usbserial…` port means a USB-serial chip is in between: the console then needs `CONFIG_ESP_CONSOLE_UART_DEFAULT=y` in place of `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y` in `sdkconfig.defaults`.

2. Read the chip and flash size, without writing anything:

   ```bash
   esptool --chip esp32s3 -p /dev/cu.usbmodem* flash-id
   ```

   - [ ] The chip is an ESP32-S3. Note its revision and any embedded PSRAM.
   - [ ] **Detected flash size is 8 MB.** `partitions.csv` assumes 8 MB. A 4 MB chip needs the two update slots made smaller; a 16 MB one works as it is.

3. Erase the whole flash once, so nothing from Waveshare's demo firmware is left in the settings or factory partitions:

   ```bash
   esptool --chip esp32s3 -p /dev/cu.usbmodem* erase-flash
   ```

   Only do this on the first flash. Later, erasing would throw away the controller's setup codes, and it would have to be removed from Apple Home and Alexa and paired again.

## 2. Flash and the console

1. Build, sign and flash:

   ```bash
   tools/flash.sh -p /dev/cu.usbmodem*
   ```

   It should print `signed with …/signing_key.pem`. Don't use `idf.py flash`, or `--unsigned`: a controller running an unsigned image refuses every later update.

2. Open the serial monitor:

   ```bash
   idf.py -p /dev/cu.usbmodem* monitor
   ```

   Leave it open for the rest of the session. `Ctrl+]` leaves it, and `Ctrl+T Ctrl+R` resets the board.

   - [ ] The board beeps once and the LED lights white for a moment, then blinks blue (setup network on).
   - [ ] The log shows the setup block, starting `RelayControl` and the version. It gives the web page name, the setup network `RelayControl-XXXX` with its password, the HomeKit code and the Matter passcode. **Copy the setup network password.**
   - [ ] `no Wi-Fi network set`, then `setup network "RelayControl-XXXX" is on`.
   - [ ] No `Matter is off`, no `HomeKit is off`, no crash and no reboot loop.
   - [ ] The `relay>` prompt appears. Typing `help` lists the commands.

3. Run `info`:

   - [ ] The flash size agrees with step 1.
   - [ ] Write down **free heap** and **min**. This is the baseline before anything is paired.

## 3. Relays on the bench

Still nothing wired. Listen for the relay clicks and watch each channel's LED.

1. **Power-up state**
   - [ ] Unplug the board and plug it back in. **No relay clicks or stays on.** Watch CH5 and CH6 in particular: GPIO45 and GPIO46 are strapping pins and may blip during boot. A blip there is acceptable as long as those relays stay unused. A blip on CH1 or CH2 is not acceptable.
   - [ ] Reset with `Ctrl+T Ctrl+R`: still nothing clicks.

2. **Polarity**
   - [ ] `relay 3 on` clicks CH3 on, and `relay 3 off` clicks it off. If it works backwards, with every relay on at boot and off when commanded on, switch off `RC_RELAY_ACTIVE_HIGH` with `idf.py menuconfig` → RelayControl, and flash again.
   - [ ] `relay N pulse 500` clicks each of CH1 to CH6 for half a second.

3. **Interlock and safety cut-off**
   - [ ] `relay 1 on`, then `relay 2 on`: the second is refused with `interlocked relay is on`.
   - [ ] `relay 1 on` turns itself off after about 2 s, the safety cut-off for door relays.
   - [ ] `relay 1 pulse 500`, then `relay 2 pulse 500` within about 0.8 s: refused (`interlocked relay is on`, or `interlock dead time not elapsed` in the 300 ms after CH1 releases). CH1 and CH2 never overlap.
   - [ ] `alloff` turns everything off.

4. **LED and buzzer**
   - [ ] `led 255 0 0`, `led 0 255 0` and `led 0 0 255` show red, green and blue (the WS2812's colour order is right).
   - [ ] `beep` and `identify` make sounds; `identify` blinks the LED.

## 4. The opener

**Disconnect the opener's power before wiring.** The opener's safety beam and force limits stay in charge.

1. Wire it as in the README ([Wiring](../README.md#wiring)): opener common to COM of CH1 and CH2; up/open to NO of CH1; down/close to NO of CH2. Restore the opener's power.
   - [ ] Nothing moves when the board powers up or resets with the opener connected.

2. With the door closed and clear:
   - [ ] `door open`: the door opens. `door status` shows `opening`.
   - [ ] `door close`: the door closes.
   - [ ] While the door is moving, `door stop`: it stops.

3. Learn how this opener stops. Start the door moving, then:
   - [ ] press the **same** direction again (`relay 1 pulse 500` while opening): does it stop?
   - [ ] press the **opposite** direction (`relay 2 pulse 500` while opening): does it stop, or reverse?

   The answer becomes the **How a moving door is stopped** setting on the Relays tab (`same` or `opposite`).

4. Time the travel with a stopwatch, from the press until the motor stops:
   - [ ] full open: ___ s;
   - [ ] full close: ___ s.

   Set them as **Time to open** and **Time to close** on the Relays tab, each rounded up.

5. Try the pulse length. 500 ms is the default.
   - [ ] Each press is seen once. If a press is sometimes missed, try 700 ms; if one press counts as two, try 300 ms.

## 5. Wi‑Fi and the web page

1. On the iPhone or Mac, join `RelayControl-XXXX` with the password from the log, and open `http://192.168.4.1`.
   - [ ] The page asks you to choose an admin password. Choose one and keep it in 1Password.

2. On the **Wi‑Fi** tab, scan, choose the home network and save. Set the device name, for example "Garage".
   - [ ] The log shows `Wi-Fi connected: <address> (http://relaycontrol-xxxx.local)`.
   - [ ] The setup network stays on for 15 minutes, so the page can follow, then closes (`setup network closing (time limit)`), and the LED turns dim green.
   - [ ] If it doesn't join, the Wi‑Fi tab and the log say why (for example `Network not found`), and the console's `wifi` command lists each network the board hears, with its signal, channel and security.
   - [ ] `http://relaycontrol-xxxx.local` opens from the Mac and the iPhone on the home Wi‑Fi. If only the address works, mDNS isn't crossing between network segments: see the note under stage 6.

3. **Control** tab:
   - [ ] Open, Stop and Close move the door. The state and position follow it, and match `door status` on the console.
   - [ ] Each relay's test button works.
   - [ ] **Identify** at the top blinks the LED and beeps.

4. **Relays** tab: set the stop mode, travel time and pulse length found in stage 4, and save.
   - [ ] They are kept after `restart`.

5. **Login:**
   - [ ] A wrong password 5 times locks login on that device for 30 s; another device can still log in meanwhile.
   - [ ] Log out and in again.

6. Take `info` again and write down free heap and min.

## 6. Apple Home

1. On the iPhone: Home app → **Add Accessory** → scan the QR code on the **Apple Home** tab → **Add Anyway** → choose a room and name.
   - [ ] It appears as a **Garage Door** tile, not a switch or a blind.
   - [ ] The Apple Home tab shows it as paired.

2. Control:
   - [ ] Tap to open, and the tile shows Opening, then Open after the travel time. Tap to close, and it shows Closing, then Closed.
   - [ ] Opening the door from the web page or the console updates the tile within a second or two.
   - [ ] "Hey Siri, open the garage door" asks you to unlock the iPhone, then opens it.
   - [ ] CarPlay, if available, shows the garage button.
   - [ ] Away from home (Wi‑Fi off on the phone), the tile still works through the Apple home hub.

3. If any relays are set to a momentary button, switch or light, they appear as their own tiles and work.

4. **Rename:** rename a relay on the Relays tab.
   - [ ] The controller restarts, and Apple Home shows the new name, unless that tile was renamed in the Home app itself.

**If the tile is slow or shows "No Response":** the iPhone, the Apple home hub and the controller must be able to reach each other, including Bonjour (mDNS) and the HomeKit port, 51826. On a network split into segments, check that the firewall allows this between the segment the controller is on and the hub's segment.

## 7. Alexa

1. In the Alexa app: **Devices** → **+** → **Add Device** → **Matter**, and scan the QR code on the **Alexa / Matter** tab. Accept the uncertified-device prompt if one appears.
   - [ ] Pairing completes. This firmware uses Matter's test vendor ID and test device certificate, and whether Alexa accepts those is one of the things this stage finds out. If it refuses, write down the exact message.
   - [ ] The Alexa / Matter tab lists Alexa as a paired app.
   - [ ] It appears as an open/close device under the name set on the Wi‑Fi tab.

2. Control:
   - [ ] "Alexa, open the garage door" and "Alexa, close the garage door" work, as do the buttons in the Alexa app.
   - [ ] Opening it from Apple Home or the web page updates the state in the Alexa app.

3. **Allow open from Alexa:** switch it off on the Alexa / Matter tab.
   - [ ] "Alexa, close the garage door" still works.
   - [ ] "Alexa, open the garage door" doesn't move the door, and **Alexa says it didn't work** rather than "OK". Write down what Alexa actually says.
   - [ ] The log shows the refused open.

   Switch it back on if you want Alexa to open the door.

4. Apple Home and Alexa together:
   - [ ] Both keep working after a `restart`, and after unplugging the power for 10 s.

## 8. Memory

Memory is the biggest open risk, with HomeKit, Matter and the web page all running. With both apps paired:

1. Use everything for a few minutes: open and close the door from Apple Home, Alexa and the web page, and keep the web page open on two devices.
2. Also hold BOOT for 5 s and join the setup network from a phone for a minute, and press **Check for update** on the Firmware tab: these are the heaviest moments.
3. Run `info`:
   - [ ] free heap: ___ KB, min: ___ KB, largest block: ___ KB.
   - [ ] **Pass: min above 40 KB and largest block above 24 KB.** Below about 20 KB, failures get likely (a TLS update check, a second login, a Matter re-pair) and something needs to change before a release.
   - [ ] The log has no `mem: couldn't allocate` line. Each `mem: new low` line shows what ran just before it.
4. Leave it running overnight and run `info` again in the morning.
   - [ ] No unexpected restarts (`uptime` on the Control tab), and min hasn't kept falling.

`tasks` lists each task's least free stack since start-up, for sizing stacks.

Matter turns Bluetooth off and gives its memory back once Alexa (or any Matter app) has paired, so free memory rises by about 60 KB after pairing. Measure both before and after.

## 9. Updates and rollback

Use temporary version numbers for these tests, so it's clear which image is running. Change `PROJECT_VER` in `CMakeLists.txt` for each build, and put it back with `git checkout CMakeLists.txt` at the end: none of this is committed.

Make a signed update file:

```bash
idf.py build && tools/package_release.sh
```

The image is `dist/esp32s3-relay-6ch/firmware.bin`. `dist/` is ignored by git.

1. **A good update.** Set `PROJECT_VER` to `0.1.1-test`, build and package. On the **Firmware** tab, **Install from file** → `firmware.bin`.
   - [ ] The progress bar fills, the controller restarts, and the page comes back showing 0.1.1-test.
   - [ ] The log shows `new firmware: self-test`, then `self-test passed: this firmware is kept`.
   - [ ] The door still works from Apple Home and Alexa without pairing again.

2. **Unsigned.** Upload `build/relaycontrol.bin`, the unsigned build output.
   - [ ] It's refused: "isn't signed with this controller's key". The version doesn't change.

3. **Signed with another key.**

   ```bash
   openssl genrsa -out /private/tmp/other_key.pem 3072
   RC_SIGNING_KEY_FILE=/private/tmp/other_key.pem tools/package_release.sh
   ```

   Upload the new `firmware.bin`.
   - [ ] It's refused in the same way. Delete `/private/tmp/other_key.pem` afterwards, and run `tools/package_release.sh` again to sign `dist/` with the real key.

4. **Not RelayControl.** Upload any other ESP32-S3 `.bin`, for example an ESP-IDF example build.
   - [ ] It's refused, naming the other project.

5. **Rollback after a crash.** Set `PROJECT_VER` to `0.1.2-crash`, and add `abort();` as the first line of `app_main()` in `main/app_main.c`. Build, package and upload it.
   - [ ] The controller restarts, crashes once, and comes back running **0.1.1-test** by itself.
   - [ ] Remove the `abort();` line.

6. **Rollback after a failed self-test.** Set `PROJECT_VER` to `0.1.3-test`, build, package and upload it. As soon as the controller restarts, switch off the Wi‑Fi network it uses (or block it at the router) for 3 minutes.
   - [ ] After 2 minutes the log shows `self-test failed: going back to the previous firmware`, and once Wi‑Fi is back it is running 0.1.1-test.

   Skip this one if switching off the Wi‑Fi isn't convenient: test 5 exercises the same rollback.

7. Put `CMakeLists.txt` back, and flash the real build again over USB with `tools/flash.sh`.
   - [ ] `info` shows the released version again.

**Check for update** needs a release on the Pages site. A controller already on the latest release says it's up to date; one on an older version offers the update.

## 10. Recovery and failures

1. **Wi‑Fi drop:** restart the router, or switch off the access point for a minute.
   - [ ] The controller reconnects by itself, and Apple Home, Alexa and the web page work again within a minute or two.
   - [ ] Leave the access point off for more than 2 minutes: the log shows `Wi-Fi down for 2 minutes` and the setup network comes on (LED blinks blue). When the access point is back, the controller rejoins and the setup network goes off (`setup network off`), unless a phone is on it.
2. **Power cut:** unplug the board for 10 s.
   - [ ] No relay clicks during start-up.
   - [ ] The door state comes back as closed (without sensors it assumes closed), and both apps work.
3. **BOOT button:** hold it for 5 s.
   - [ ] One beep, the LED blinks blue, and the setup network comes on for 15 minutes while the home Wi‑Fi stays connected.
   - [ ] Hold it again, on to 10 s: one beep at 5 s, then two lower beeps at 10 s. The home Wi‑Fi is forgotten and the LED keeps blinking blue; the setup network stays on until a network is saved and joins. Log in with the existing admin password: it, the relay roles and the HomeKit and Matter pairings are all kept. Save the home Wi‑Fi again.
4. **Reset HomeKit pairing**, on the Apple Home tab:
   - [ ] The accessory disappears from Apple Home's control and can be added again with the same QR code. Remove the old tile from the Home app first.
5. **Factory reset**, on the Firmware tab, last, as it erases everything:
   - [ ] The controller restarts as new: setup network on, no admin password, no Wi‑Fi, and both apps have to pair again.
   - [ ] The HomeKit and Matter setup codes are unchanged (they belong to the controller, not its settings).

## 11. Reed switches (optional, later)

Only if sensors are being fitted now.

- [x] Which header GPIOs are free: 4, 5, 6 and 7 on H1, 15 and 16 on H2 (from Waveshare's schematic).
- [ ] Which end of H1 is pin 1: pins 4, 5 and 11 read 3.3 V against GND.
- [ ] Each switch, with its magnet by hand: the state on the Control tab follows it.
- [ ] Closed sensor: the state follows the switch, and Apple Home shows an obstruction if the door doesn't close within the travel time.
- [ ] A switch set to **goes past the switch**, with its magnet swept by at door speed: Closed, then Opening on the next sweep, with one change each time.

## Results

Fill this in as you go. It decides what's fixed before the release.

| Check | Result |
|---|---|
| Serial port name | `/dev/cu.usbmodem*`: native USB Serial/JTAG (needs a data cable) |
| Chip revision, flash size, PSRAM | ESP32-S3 rev 0.2, 16 MB flash (8 MB used), no PSRAM |
| Relays active-high? | Yes |
| CH5 and CH6 blip at boot? | |
| Opener stops with the same or the opposite button | |
| Travel time open / close (s) | |
| Pulse length that works (ms) | |
| Free heap / min: baseline (stage 2) | 57 / 52 KB, before the memory settings |
| Free heap / min: on Wi‑Fi (stage 5) | 60 / 48 KB before the memory settings (3196970); 95 / 72 KB after, with Apple Home and web page use |
| Free heap / min: both apps paired (stage 8) | 153 / 130 KB after start-up, with Apple Home connected (ee39a46). Not yet measured with an update check, which took about 40 KB for its TLS connection at f73f2b5. The earlier 157 / 108 KB (f73f2b5) was taken with HomeKit not running: it failed to start once Matter was paired, fixed in ee39a46 |
| Free heap / min: next morning | |
| Alexa pairing with the test certificate | Pairs |
| Alexa with the door as a Matter 1.5 Closure (garage door tag) | Pairs, but Alexa shows no door, only the other relays (2026-12-08, 781abe5). Alexa doesn't support Closure yet: keep Window Covering |
| Alexa after a relay role change | Doesn't pick up the new endpoint, even with "discover devices": remove it in Alexa, restart the board, add it again |
| What Alexa says when open is blocked | |
| Updates and rollback (stage 9) | |
| Anything else that went wrong | Home Wi‑Fi didn't join: its name ended in a space, which the page trimmed (fixed in 3a3f56a). Apple TV hub on another VLAN needed TCP 51826 allowed to the controller |
