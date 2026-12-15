#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Offline development format only. Never install, publish or provision a key.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/check-image-update.sh
source "$here/check-image-update.sh"
[[ $# == 5 ]] || fail 'usage: prepare-image-update.sh IMAGE TEST_PRIVATE_KEY OS_VERSION CONTROLLER_VERSION NEW_DIRECTORY'
[[ -f $1 && ! -L $1 && -f $2 && ! -L $2 ]] || fail 'expected regular image and key'
umask 077
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
head -c $((0x1f30000 + 1)) -- "$1" > "$tmp/input"
verify_layout "$tmp/input" "$tmp"
verify_controller "$tmp/input" "$tmp"
# Sign only the version the image reports: image/version.sh metadata.
verify_version "$tmp/input" "$tmp" "$3"
metadata "$tmp" "$3" "$4" > "$tmp/metadata"
cat "$tmp/input" "$tmp/metadata" > "$tmp/signed"
printf '%08dDENEB002' "$(stat -c %s "$tmp/metadata")" >> "$tmp/signed"
openssl pkey -in "$2" -pubout -out "$tmp/public"
openssl pkeyutl -sign -rawin -inkey "$2" -in "$tmp/signed" -out "$tmp/signature"
cat "$tmp/signed" "$tmp/signature" > "$tmp/package"
bash "$here/check-image-update.sh" "$tmp/package" "$tmp/public" "$3" "$4"
# Refuse existing files, including device nodes and dangling symlinks.
mkdir -- "$5"
cp -- "$tmp/package" "$5/test.deneb"
