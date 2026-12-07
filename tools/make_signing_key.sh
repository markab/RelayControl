#!/usr/bin/env bash
#
# Makes the firmware signing key, once. Every RelayControl image is signed with it,
# and a controller only accepts an update signed with the same key as the firmware
# it is running. Lose it and every controller needs re-flashing over USB with a
# new key; leak it and anyone on your network could install firmware. So:
#
#   - keep a copy in your password manager;
#   - put it in GitHub as the RC_SIGNING_KEY Actions secret, so releases are signed:
#       gh secret set RC_SIGNING_KEY --repo markab/RelayControl < ~/.relaycontrol/signing_key.pem
#   - never commit it (*.pem is gitignored).
#
# Usage: tools/make_signing_key.sh

set -euo pipefail
source "$(dirname "${BASH_SOURCE[0]}")/common.sh"
need_tool espsecure

if [[ -e "${signing_key}" ]]; then
	echo "${signing_key} already exists; not replacing it" >&2
	echo "replacing it would stop every controller accepting updates" >&2
	exit 1
fi

mkdir -p "$(dirname "${signing_key}")"
chmod 700 "$(dirname "${signing_key}")"
umask 077
espsecure generate-signing-key --version 2 --scheme rsa3072 "${signing_key}"
chmod 600 "${signing_key}"

digest="$(mktemp)"
espsecure digest-sbv2-public-key --keyfile "${signing_key}" --output "${digest}" >/dev/null
echo
echo "Signing key: ${signing_key}"
echo "Public key fingerprint: $(xxd -p -c 64 "${digest}" | cut -c1-16)"
rm -f "${digest}"
echo
echo "Next: save a copy in your password manager, then add it to GitHub:"
echo "  gh secret set RC_SIGNING_KEY --repo markab/RelayControl < ${signing_key}"
