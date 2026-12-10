#!/usr/bin/env bash
#
# Builds the release files into dist/, from a finished `idf.py build`:
#
#   dist/<slug>/firmware.bin   the signed app image, for a controller updating itself
#   dist/<slug>/bootloader.bin, partition-table.bin, otadata.bin
#                              the other pieces the web installer writes, each at
#                              its own offset, with firmware.bin
#   dist/<slug>/merged.bin     the whole flash in one file (fills the gaps, so it
#                              erases the settings and pairing codes too)
#   dist/<slug>/manifest.json  what the installer flashes and what a controller
#                              reads to find out whether there is a newer version
#   dist/firmware-<slug>.bin   distinctly-named copies for the GitHub Release,
#   dist/merged-<slug>.bin     whose asset namespace is flat
#
# SigenStorPanel's packager, for ESP-IDF on the ESP32-S3: offsets come from the
# build's flasher_args.json rather than being written here, and the app is signed
# (tools/common.sh says why every image must be).
#
# One manifest serves both readers. The installer (ESP Web Tools) uses `builds`;
# the controller uses `version`, `board` and `ota`. Per board slug, so another
# board can be added without moving anything a controller already polls.
#
# Usage: idf.py build && tools/package_release.sh

set -euo pipefail
source "$(dirname "${BASH_SOURCE[0]}")/common.sh"
need_tool esptool

slug="esp32s3-relay-6ch"
board_name="Waveshare ESP32-S3-Relay-6CH"
dist="${repo_root}/dist"

if [[ ! -f "${build_dir}/flasher_args.json" ]]; then
	echo "no build in ${build_dir}: run 'idf.py build' first" >&2
	exit 1
fi

# The version is the one the firmware reports (PROJECT_VER), never the tag's.
# Taking it from the tag could publish a manifest advertising a version the binary
# doesn't report; controllers compare against what they report, so they would
# either update in a loop or never update.
version="$(build_version)"
if [[ -n "${GITHUB_REF_NAME:-}" && "${GITHUB_REF_NAME}" == v* ]]; then
	if [[ "${GITHUB_REF_NAME#v}" != "${version}" ]]; then
		echo "tag ${GITHUB_REF_NAME} does not match PROJECT_VER ${version} in CMakeLists.txt" >&2
		echo "bump CMakeLists.txt or retag; a release must not advertise a version" >&2
		echo "different from the one the firmware reports" >&2
		exit 1
	fi
fi

rm -rf "${dist}"
out="${dist}/${slug}"
mkdir -p "${out}"

read -r app_off app_file < <(flash_part app)
sign_app "${build_dir}/${app_file}" "${out}/firmware.bin"

# The installer writes these pieces separately, never one image from offset 0:
# merged.bin fills the gaps between them with 0xFF, and the gaps hold the nvs and
# fctry partitions (Wi-Fi, admin password, pairings, and the per-device setup
# password and pairing codes). Written as pieces, an install with "Erase device"
# unticked keeps all of that. otadata is written too, so the board boots the new
# app in ota_0 even if it was last running an update from ota_1.
parts=()
manifest_parts=""
for role in bootloader partition-table otadata; do
	read -r off file < <(flash_part "${role}")
	parts+=("${off}" "${build_dir}/${file}")
	cp "${build_dir}/${file}" "${out}/${role}.bin"
	manifest_parts+="{ \"path\": \"${role}.bin\", \"offset\": $((off)) }, "
done
parts+=("${app_off}" "${out}/firmware.bin")
manifest_parts+="{ \"path\": \"firmware.bin\", \"offset\": $((app_off)) }"

# keep: the bootloader header the build wrote is already right for this flash.
esptool --chip esp32s3 merge-bin -o "${out}/merged.bin" \
	--flash-mode keep --flash-freq keep --flash-size keep "${parts[@]}" >/dev/null

size="$(wc -c <"${out}/firmware.bin" | tr -d ' ')"
sha256="$(python3 -c 'import hashlib,sys;print(hashlib.sha256(open(sys.argv[1],"rb").read()).hexdigest())' "${out}/firmware.bin")"

# `path`s are relative on purpose. GitHub release assets send no CORS header, so the
# installer page can only fetch a binary from its own origin; Pages publishes the
# manifest with both binaries under <slug>/. `board` is the cross-flash guard.
# `ota.sha256` lets a controller reject a damaged download before it restarts; the
# signature check then decides whether it is genuine.
cat >"${out}/manifest.json" <<JSON
{
  "name": "RelayControl for ${board_name}",
  "version": "${version}",
  "board": "${slug}",
  "new_install_prompt_erase": true,
  "builds": [
    {
      "chipFamily": "ESP32-S3",
      "parts": [${manifest_parts}]
    }
  ],
  "ota": { "path": "firmware.bin", "size": ${size}, "sha256": "${sha256}" },
  "notes_url": "https://github.com/markab/RelayControl/releases/tag/v${version}"
}
JSON

cp "${out}/firmware.bin" "${dist}/firmware-${slug}.bin"
cp "${out}/merged.bin" "${dist}/merged-${slug}.bin"

echo "packaged ${slug} ${version} (app ${size} bytes, sha256 ${sha256:0:12}…)"
find "${dist}" -type f | sort
