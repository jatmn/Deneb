#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Offline format and version rehearsal. Never unpack, apply or execute an update.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/check-install-layout.sh
source "$here/check-install-layout.sh"

version_parts() {
    local n='(0|[1-9][0-9]{0,5})'
    [[ $1 =~ ^$n\.$n\.$n$ ]] || fail 'expected three bounded decimal version components'
    printf '%s\n' "${BASH_REMATCH[@]:1}"
}
decision() {
    local old new i
    old=$(version_parts "$1") || return 1
    new=$(version_parts "$2") || return 1
    mapfile -t old <<< "$old"
    mapfile -t new <<< "$new"
    for i in 0 1 2; do
        if ((new[i] > old[i])); then echo upgrade; return; fi
        if ((new[i] < old[i])); then break; fi
    done
    echo keep
}

[[ $# == 4 ]] || fail 'usage: check-image-update.sh FILE PUBLIC_KEY INSTALLED_OS INSTALLED_CONTROLLER'
[[ -f $1 && ! -L $1 ]] || fail 'expected a regular update file'
umask 077
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
head -c $((0x1f30000 + 1)) -- "$1" > "$tmp/update"
size=$(stat -c %s "$tmp/update")
((size > 80 && size <= 0x1f30000)) || fail 'invalid update size'
if ((size == 21263973)) &&
    [[ $(sha256sum < "$tmp/update" | cut -c1-64) == 774632587fc8b434f78efdde01f040483d1eb4616ddb38bcf3f216e322c939c7 ]]; then
    fail 'UltiMaker stock archive identified. Return to stock requires separate confirmation.'
fi
[[ -f $2 && ! -L $2 ]] || fail 'missing trusted public key'
# Sign the complete payload, metadata, length and magic. Authenticate before
# parsing any supplied board, version, layout or filesystem information.
head -c -64 "$tmp/update" > "$tmp/signed"
tail -c 64 "$tmp/update" > "$tmp/signature"
openssl pkeyutl -verify -pubin -inkey "$2" -rawin -in "$tmp/signed" \
    -sigfile "$tmp/signature" >/dev/null 2>&1 ||
    fail 'invalid signature or unsigned image (including raw OpenWrt and legacy packages)'
[[ $(tail -c 8 "$tmp/signed" | od -An -tx1 | tr -d ' \n') == 44454e4542303031 ]] ||
    fail 'unsupported format'
hex=$(tail -c 16 "$tmp/signed" | head -c 8 | od -An -tx1 | tr -d ' \n')
[[ $hex =~ ^(3[0-9]){8}$ ]] || fail 'invalid metadata length'
length=$(tail -c 16 "$tmp/signed" | head -c 8)
length=$((10#$length))
((length > 0 && length <= 4096 && length < size - 80)) || fail 'invalid metadata extent'
head -c "$((size - 80 - length))" "$tmp/signed" > "$tmp/payload"
tail -c "$((length + 16))" "$tmp/signed" | head -c "$length" > "$tmp/metadata"
jq -se 'length == 1 and (.[0] |
    keys == ["board","controller","firmware_offset","firmware_size","os"] and
    .board == "ultimaker,um2-connect" and .firmware_offset == 327680 and
    .firmware_size == 32702464 and
    ([.os,.controller] | all(type == "string" and test("^[0-9.]{5,20}\\z"))))' \
    "$tmp/metadata" >/dev/null || fail 'invalid update metadata'
verify_layout "$tmp/payload" "$tmp"
os=$(decision "$3" "$(jq -r .os "$tmp/metadata")")
controller=$(decision "$4" "$(jq -r .controller "$tmp/metadata")")
printf 'HOST only. OS=%s controller=%s. No update applied.\n' "$os" "$controller"
