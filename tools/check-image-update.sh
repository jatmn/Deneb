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

read_squashfs() (
    local image=$1 mode=$2 member=$3 offset
    offset=$(word 12)
    ulimit -v 262144
    timeout -k 2 15 unsquashfs -processors 1 -data-queue 4 -frag-queue 4 \
        -no-wildcards -offset "$((64 + offset))" "$mode" "$image" "$member"
)
# The C rules check everything up to the filesystem start. Reading the
# controller bytes inside SquashFS is the one check left to the host.
verify_controller() {
    local scratch=$2
    controller_digest=$(install_file_check "$scratch" controller-digest) || fail 'cannot read controller pin'
    read_squashfs "$1" -cat usr/share/deneb/motion-controller/stock/cygnus-marlin.hex |
        head -c 262145 > "$scratch/controller" || fail 'cannot read controller file'
    [[ $(sha256sum < "$scratch/controller" | cut -c1-64) == "$controller_digest" ]] ||
        fail 'unexpected controller content'
}
# Print the canonical signed metadata record for OS and controller versions.
metadata() {
    local record
    record=$(install_file_check "$1" metadata "$2" "$3") || fail "${record:-install file check failed}"
    printf '%s\n' "$record"
}

read_update_key() {
    openssl pkey -pubin -in "$1" -outform DER -out "$2"
    [[ $(stat -c %s "$2") == 44 && $(od -An -N12 -tx1 "$2" | tr -d ' \n') == 302a300506032b6570032100 ]] ||
        fail 'expected Ed25519 key'
}

# Use the same authenticated snapshot for first-install wrapping and updates.
# The C classifier authenticates first, then checks the metadata record,
# uImage, fwtool trailer, SquashFS start and printer profile.
verify_signed_update() {
    local tmp=$3 result key value payload='' size
    [[ -f $1 && ! -L $1 ]] || fail 'expected a regular update file'
    head -c $((0x1f30000 + 1)) -- "$1" > "$tmp/update"
    [[ -f $2 && ! -L $2 ]] || fail 'missing trusted public key'
    read_update_key "$2" "$tmp/key"
    os_version='' controller_version=''
    if ! result=$(install_file_check "$tmp" classify "$tmp/update" "$tmp/key" "$tmp"); then
        fail "$(sed -n 's/^reason=//p' <<< "$result" | grep . || echo 'install file check failed')"
    fi
    while IFS='=' read -r key value; do
        case $key in
            payload) payload=$value ;;
            os) os_version=$value ;;
            controller) controller_version=$value ;;
        esac
    done <<< "$result"
    [[ $payload =~ ^[1-9][0-9]*$ && -n $os_version && -n $controller_version ]] ||
        fail 'install file check failed'
    size=$(stat -c %s "$tmp/update")
    head -c "$payload" "$tmp/update" > "$tmp/payload"
    dd if="$tmp/update" of="$tmp/metadata" iflag=count_bytes,skip_bytes skip="$payload" \
        count="$((size - 80 - payload))" status=none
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
