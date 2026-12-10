# Releasing

The same pipeline as SigenStorPanel's, in `.github/workflows/build.yml`, adapted for ESP-IDF and signed firmware.

| Event | What happens |
|---|---|
| Any push or pull request | Host tests, the configuration page's API tests, and a firmware build |
| A push to `main` | The firmware is also signed and packaged. Once Pages is switched on (below), the installer is published with the firmware and manifest beside it |
| A `v*` tag | A GitHub Release is also cut, with `firmware-esp32s3-relay-6ch.bin` and `merged-esp32s3-relay-6ch.bin` attached |

The installer and the controllers read the same file, `https://markab.github.io/RelayControl/esp32s3-relay-6ch/manifest.json` (format in [API.md](API.md#release-manifest)). Whatever `main` advertises there is what new installs get and what controllers are offered. A controller never installs an update by itself: the Firmware tab shows the new version and installs it only after you confirm.

## Signed firmware

Every image is signed with one RSA-3072 key. A controller accepts an update only if it is signed with the same key as the firmware it is already running, so:

- **Flash over USB with `tools/flash.sh`, not `idf.py flash`.** `idf.py` flashes the unsigned build. The controller runs it, but then refuses every update until a signed image is flashed over USB.
- **Keep the key safe.** If it's lost, every controller has to be re-flashed over USB with a new key. If it leaks, anyone on your network could install firmware.

This is "signed apps without secure boot": nothing is burned into the chip, so someone with physical access can still flash it over USB. Hardware Secure Boot closes that but burns eFuses permanently, so it's a separate decision (docs/PLAN.md).

### Making the key (once)

```bash
. ~/esp/esp-idf/export.sh
tools/make_signing_key.sh
```

This writes `~/.relaycontrol/signing_key.pem` (readable only by you) and refuses to overwrite an existing key. Then:

1. Save a copy in your password manager.
2. Add it to GitHub as the `RC_SIGNING_KEY` Actions secret:

   ```bash
   gh secret set RC_SIGNING_KEY --repo markab/RelayControl < ~/.relaycontrol/signing_key.pem
   ```

Until the secret exists, pushes to `main` still build, but nothing is packaged or published, and a tag fails.

## Switching on Pages and online updates (once the repository is public)

Pages on a private repository needs a paid GitHub plan. The published site is public either way, and has to be, because controllers fetch updates from it without a token. Before making the repository public, check that nothing private is committed: no keys (`*.pem` is gitignored), Wi‑Fi details or personal addresses.

1. **Settings → Pages → Build and deployment → Source: GitHub Actions.** If this is left on "Deploy from a branch", Pages serves the README through Jekyll and the installer never appears.
2. **Settings → Secrets and variables → Actions → Variables:** `PAGES_ENABLED` = `true`. The Pages job is skipped until this is set.

   With the GitHub CLI signed in, steps 1 and 2 are:

   ```bash
   gh api -X POST repos/markab/RelayControl/pages -f build_type=workflow
   gh variable set PAGES_ENABLED --body true --repo markab/RelayControl
   ```

3. `CONFIG_RC_UPDATE_MANIFEST_URL` in `main/Kconfig.projbuild` already points at `https://markab.github.io/RelayControl/esp32s3-relay-6ch/manifest.json`, so the Firmware tab checks there. A fork publishing elsewhere changes it.
4. Re-run the latest `build` workflow on `main`. The installer is then at <https://markab.github.io/RelayControl/>.

## Cutting a release

Each step that publishes something or reaches a controller is done only after you've said yes.

1. Bump `PROJECT_VER` in `CMakeLists.txt`. **This is the gate.** A push to `main` without a bump republishes the same version, which no controller will install.
2. Run the checks:

   ```bash
   make -C test/host
   (cd sim && npm test)
   idf.py build && tools/package_release.sh
   ```

3. Commit and push to `main`. Once Pages is on, it offers the new version to installs and to controllers.
4. Tag it to match, and push the tag:

   ```bash
   git tag v0.1.0
   git push origin v0.1.0
   ```

   Packaging refuses a tag that differs from `PROJECT_VER`, so a Release never advertises a version the firmware doesn't report.

5. Update each controller from its Firmware tab, one at a time, and check the door works before moving on.

Firmware work happens on `develop`, which builds in CI but publishes nothing. It reaches `main`, and so Pages, only when a release is ready.

## Checking a build locally

```bash
idf.py build && tools/package_release.sh
```

This writes `dist/esp32s3-relay-6ch/` with `firmware.bin` (signed), `bootloader.bin`, `partition-table.bin`, `otadata.bin`, `merged.bin` and `manifest.json`, with offsets taken from the build's `flasher_args.json` (bootloader 0x0, partition table 0x8000, OTA data 0x19000, app 0x30000).

The installer writes the four pieces separately. `merged.bin` is the whole flash from offset 0 with the gaps filled, so writing it erases the settings (nvs) and the per-device setup password and pairing codes (fctry) as well. It is attached to GitHub Releases for flashing with esptool by hand, as a clean start.

To try the installer, copy `installer/` and `dist/`'s contents into one folder and serve it from `localhost` (WebSerial needs HTTPS or localhost), in Chrome or Edge.

To try online updates on the simulator, point it at the packaged manifest. It offers an update only if the manifest's version is newer than the simulator's 0.0.1-sim:

```bash
cd sim && npm start -- --update-manifest ../dist/esp32s3-relay-6ch/manifest.json
```

To test with a throwaway key rather than the real one, set `RC_SIGNING_KEY_FILE` to its path.

ESP Web Tools is mirrored into `installer/vendor/` (version 10.4.0, as SigenStorPanel). `tools/vendor_installer_deps.sh <version>` updates it and checks the npm registry's integrity hash.
