#!/usr/bin/env bash
#
# Builds, signs and flashes a controller over USB. Use this rather than
# `idf.py flash`, which would flash the unsigned image: the controller would run
# it, but refuse every later update, because it trusts updates signed by the same
# key as the firmware it is running, and an unsigned one has none.
#
# Usage: tools/flash.sh [-p PORT] [--unsigned]
#   --unsigned   for bring-up before the signing key exists; updates over the
#                network will be refused until a signed image is flashed

set -euo pipefail
source "$(dirname "${BASH_SOURCE[0]}")/common.sh"

port=()
unsigned=0
while [[ $# -gt 0 ]]; do
	case "$1" in
		-p) port=(-p "$2"); shift 2 ;;
		--unsigned) unsigned=1; shift ;;
		*) echo "usage: $0 [-p PORT] [--unsigned]" >&2; exit 1 ;;
	esac
done

need_tool idf.py
need_tool esptool
(cd "${repo_root}" && idf.py -B "${build_dir}" build)

read -r app_off app_file < <(flash_part app)
app="${build_dir}/${app_file}"
if [[ ${unsigned} == 0 ]]; then
	sign_app "${app}" "${build_dir}/relaycontrol-signed.bin"
	app="${build_dir}/relaycontrol-signed.bin"
	echo "signed with ${signing_key}"
else
	echo "WARNING: flashing unsigned; this controller will refuse network updates" >&2
fi

args=()
for role in bootloader partition-table otadata; do
	read -r off file < <(flash_part "${role}")
	args+=("${off}" "${build_dir}/${file}")
done
args+=("${app_off}" "${app}")

read -r -a settings < <(python3 -c 'import json,sys;print(" ".join(json.load(open(sys.argv[1]))["write_flash_args"]))' "${build_dir}/flasher_args.json")
esptool --chip esp32s3 ${port[@]+"${port[@]}"} -b 460800 --before default-reset --after hard-reset \
	write-flash "${settings[@]}" "${args[@]}"
