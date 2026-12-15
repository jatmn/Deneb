#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Offline signed update and readback checks. Never mount, apply or execute an update.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/check-install-layout.sh
source "$here/check-install-layout.sh"
# shellcheck source=image/version.sh
source "$(dirname "${BASH_SOURCE[0]}")/../image/version.sh"

# Print upgrade or keep for an installed and an offered version.
decision() {
    local result
    result=$(install_file_check "$1" decision "$2" "$3") || fail "${result:-install file check failed}"
    printf '%s\n' "$result"
}

read_squashfs() (
    local image=$1 offset=$2 mode=$3 member=$4
    ulimit -v 262144
    timeout -k 2 15 unsquashfs -processors 1 -data-queue 4 -frag-queue 4 \
        -no-wildcards -offset "$offset" "$mode" "$image" "$member"
)
# The C rules check everything up to the filesystem start and return that
# offset. Reading the controller bytes inside SquashFS is the one check
# left to the host.
verify_controller() {
    local scratch=$2
    controller_digest=$(install_file_check "$scratch" controller-digest) || fail 'cannot read controller pin'
    read_squashfs "$1" "$squashfs_offset" -cat usr/share/deneb/motion-controller/stock/cygnus-marlin.hex |
        head -c 262145 > "$scratch/controller" || fail 'cannot read controller file'
    [[ $(sha256sum < "$scratch/controller" | cut -c1-64) == "$controller_digest" ]] ||
        fail 'unexpected controller content'
}
# Print the version the image's SquashFS at squashfs_offset reports.
image_version() {
    local version
    read_squashfs "$1" "$squashfs_offset" -cat "$deneb_version_file" | head -c 65 > "$2/version" ||
        fail "cannot read the image version file /$deneb_version_file"
    version=$(deneb_version_read "$2/version") || fail "invalid image version file /$deneb_version_file"
    printf '%s\n' "$version"
}
# The signed OS version must be the one the image itself reports.
verify_version() {
    local version
    version=$(image_version "$1" "$2") || exit 1
    deneb_version_agree "$version" "$3" 2> "$2/agree" || fail "$(cat "$2/agree")"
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
# uImage, fwtool trailer, SquashFS start and printer profile. Only the
# controller read is left.
verify_signed_update() {
    local tmp=$3 result key value payload=''
    [[ -f $1 && ! -L $1 ]] || fail 'expected a regular update file'
    head -c $((0x1f30000 + 1)) -- "$1" > "$tmp/update"
    [[ -f $2 && ! -L $2 ]] || fail 'missing trusted public key'
    read_update_key "$2" "$tmp/key"
    os_version='' controller_version='' squashfs_offset=''
    if ! result=$(install_file_check "$tmp" classify "$tmp/update" "$tmp/key" "$tmp"); then
        fail "$(sed -n 's/^reason=//p' <<< "$result" | grep . || echo 'install file check failed')"
    fi
    while IFS='=' read -r key value; do
        case $key in
            payload) payload=$value ;;
            squashfs) squashfs_offset=$value ;;
            os) os_version=$value ;;
            controller) controller_version=$value ;;
        esac
    done <<< "$result"
    [[ $payload =~ ^[1-9][0-9]*$ && $squashfs_offset =~ ^[1-9][0-9]*$ && -n $os_version &&
       -n $controller_version ]] ||
        fail 'install file check failed'
    head -c "$payload" "$tmp/update" > "$tmp/payload"
    verify_controller "$tmp/payload" "$tmp"
    verify_version "$tmp/payload" "$tmp" "$os_version"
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
os=$(decision "$tmp" "$3" "$os_version")
controller=$(decision "$tmp" "$4" "$controller_version")
printf 'HOST only. OS=%s controller=%s. No update applied.\n' "$os" "$controller"
