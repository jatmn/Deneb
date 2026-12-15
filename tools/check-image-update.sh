#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Offline signed update and readback checks. Never mount, apply or execute an update.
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

# The package date follows PKG_VERSION of deneb-controller-firmware. Controller
# bytes are pinned independently of the package and the signing key.
controller_digest=84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5
read_squashfs() (
    local image=$1 mode=$2 member=$3 offset
    offset=$(word 12)
    ulimit -v 262144
    timeout -k 2 15 unsquashfs -processors 1 -data-queue 4 -frag-queue 4 \
        -no-wildcards -offset "$((64 + offset))" "$mode" "$image" "$member"
)
verify_controller() {
    local scratch=$2
    read_squashfs "$1" -cat usr/share/deneb/motion-controller/stock/cygnus-marlin.hex |
        head -c 262145 > "$scratch/controller" || fail 'cannot read controller file'
    [[ $(sha256sum < "$scratch/controller" | cut -c1-64) == "$controller_digest" ]] ||
        fail 'unexpected controller content'
}
metadata() {
    version_parts "$1" >/dev/null
    version_parts "$2" >/dev/null
    [[ $2 == 2022.4.4 ]] || fail "wrong controller package version"
    jq -cnS --arg os "$1" --arg controller "$2" --arg digest "$controller_digest" \
        '{board:"ultimaker,um2-connect",firmware_offset:327680,firmware_size:32702464,
          os:$os,controller:$controller,controller_sha256:$digest}'
}

read_update_key() {
    openssl pkey -pubin -in "$1" -outform DER -out "$2"
    [[ $(stat -c %s "$2") == 44 && $(od -An -N12 -tx1 "$2" | tr -d ' \n') == 302a300506032b6570032100 ]] ||
        fail 'expected Ed25519 key'
}

# Use the same authenticated snapshot for first-install wrapping and updates.
verify_signed_update() {
    local tmp=$3 size hex length
    [[ -f $1 && ! -L $1 ]] || fail 'expected a regular update file'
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
    read_update_key "$2" "$tmp/key"
    openssl pkeyutl -verify -keyform DER -pubin -inkey "$tmp/key" -rawin -in "$tmp/signed" \
        -sigfile "$tmp/signature" >/dev/null 2>&1 ||
        fail 'invalid signature or unsigned image (including raw OpenWrt and legacy packages)'
    [[ $(tail -c 8 "$tmp/signed" | od -An -tx1 | tr -d ' \n') == 44454e4542303032 ]] ||
        fail 'unsupported format'
    hex=$(tail -c 16 "$tmp/signed" | head -c 8 | od -An -tx1 | tr -d ' \n')
    [[ $hex =~ ^(3[0-9]){8}$ ]] || fail 'invalid metadata length'
    length=$(tail -c 16 "$tmp/signed" | head -c 8)
    length=$((10#$length))
    ((length > 0 && length <= 4096 && length < size - 80)) || fail 'invalid metadata extent'
    head -c "$((size - 80 - length))" "$tmp/signed" > "$tmp/payload"
    tail -c "$((length + 16))" "$tmp/signed" | head -c "$length" > "$tmp/metadata"
    os_version=$(jq -er '.os | strings' "$tmp/metadata")
    controller_version=$(jq -er '.controller | strings' "$tmp/metadata")
    metadata "$os_version" "$controller_version" > "$tmp/expected"
    cmp -s "$tmp/expected" "$tmp/metadata" || fail 'invalid update metadata'
    verify_layout "$tmp/payload" "$tmp"
    verify_controller "$tmp/payload" "$tmp"
}

if [[ ${BASH_SOURCE[0]} != "$0" ]]; then return 0; fi
compare=false
if [[ ${1-} == --compare-preboot ]]; then
    compare=true
    shift
fi
if [[ $# != 4 ]]; then
    echo 'usage: check-image-update.sh FILE PUBLIC_KEY INSTALLED_OS INSTALLED_CONTROLLER' >&2
    echo '       check-image-update.sh --compare-preboot FILE PUBLIC_KEY BEFORE.bin PREBOOT.bin' >&2
    exit 2
fi
umask 077
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
verify_signed_update "$1" "$2" "$tmp"
if [[ $compare == true ]]; then
    # Compare the authenticated payload only. Exclude the update envelope
    # and any separate stock handoff trailer.
    digest=$(sha256sum < "$tmp/payload")
    printf 'HOST only. Signed Deneb OS %s, payload SHA-256 %s. Firmware tail after payload unchecked.\n' \
        "$os_version" "${digest%% *}"
    compare_flash "$tmp" "$3" "$4" --compare-preboot Deneb
    exit 0
fi
os=$(decision "$3" "$os_version")
controller=$(decision "$4" "$controller_version")
printf 'HOST only. OS=%s controller=%s. No update applied.\n' "$os" "$controller"
