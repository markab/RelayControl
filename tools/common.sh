# Shared by the tools/ scripts. Source it; don't run it.
#
# The signing key lives outside the repository: ~/.relaycontrol/signing_key.pem on
# the Mac (tools/make_signing_key.sh makes it), and the RC_SIGNING_KEY secret in
# GitHub Actions. RC_SIGNING_KEY_FILE points somewhere else, for example a test key.

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
signing_key="${RC_SIGNING_KEY_FILE:-${HOME}/.relaycontrol/signing_key.pem}"
build_dir="${RC_BUILD_DIR:-${repo_root}/build}"

# esptool and espsecure come with ESP-IDF: run `. ~/esp/esp-idf/export.sh` first.
need_tool() {
	if ! command -v "$1" >/dev/null 2>&1; then
		echo "$1 not found: run '. ~/esp/esp-idf/export.sh' first" >&2
		exit 1
	fi
}

# The version the firmware reports, from the build: PROJECT_VER in CMakeLists.txt.
build_version() {
	python3 -c 'import json,sys;print(json.load(open(sys.argv[1]))["project_version"])' \
		"${build_dir}/project_description.json"
}

# One flash file from flasher_args.json, by role: bootloader, partition-table, otadata, app.
flash_part() {
	python3 -c 'import json,sys;d=json.load(open(sys.argv[1]))[sys.argv[2]];print(d["offset"], d["file"])' \
		"${build_dir}/flasher_args.json" "$1"
}

# sign_app <unsigned in> <signed out>
#
# Always signs a fresh copy of the build's unsigned image. Signing an image that is
# already signed would add a second signature block, and the device only reads the
# first, so a second key's signature would be ignored.
sign_app() {
	need_tool espsecure
	if [[ ! -f "${signing_key}" ]]; then
		echo "no signing key at ${signing_key}" >&2
		echo "make one with tools/make_signing_key.sh, or set RC_SIGNING_KEY_FILE" >&2
		return 2
	fi
	espsecure sign-data --version 2 --keyfile "${signing_key}" --output "$2" "$1" >/dev/null
	espsecure verify-signature --version 2 --keyfile "${signing_key}" "$2" >/dev/null
}
