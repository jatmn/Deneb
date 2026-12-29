#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/check-install-layout.sh
source "$here/check-install-layout.sh"

# shellcheck source=tools/fwtool-trailer.sh
source "$here/fwtool-trailer.sh"
# Frame the four-byte rehearsal kernel and the packed install kernels alike.
seal_kernel() {
    local crc
    {
        be32 0x27051956; be32 0; be32 0; be32 "$(stat -c %s kernel)"
        be32 0x80000000; be32 0x80000000; be32 "0x$(crc32 kernel)"
        be32 0x05050203; head -c32 /dev/zero
    } > header
    crc=$(crc32 header)
    be32 "0x$crc" | dd of=header bs=1 seek=4 conv=notrunc status=none
}
fixture() {
    local board=$1
    printf 'fake' > kernel
    seal_kernel
    {
        cat header kernel
        printf hsqs; head -c24 /dev/zero; printf '\004'; head -c11 /dev/zero
        printf '\140'; head -c55 /dev/zero
    } > image
    {
        head -c8 /dev/zero
        printf '{"metadata_version":"1.1","compat_version":"1.0","supported_devices":["ultimaker,um2-connect"],"version":{"target":"ramips/mt76x8","board":"%s"}}\n' "$board"
    } > info
    cat info >> image
    seal
}
seal() { append_fwtool_trailer image info image; }

# Shared scratch and synthetic inputs for the update and install checks.
install_workspace() {
    tmp=$(mktemp -d)
    trap 'rm -rf -- "$tmp"' EXIT
    cd "$tmp"
}
fixture_keys() {
    openssl genpkey -algorithm ED25519 -out "$1"
    openssl pkey -in "$1" -pubout -out "$2"
}
controller_path=usr/share/deneb/motion-controller/stock/cygnus-marlin.hex
stage_controller() {
    mkdir -p "$1/$(dirname "$controller_path")" "${@:2}"
    cp "$here/../motion-controller/stock/cygnus-marlin.hex" "$1/$controller_path"
}
pack_update() {
    fixture "$1"
    mksquashfs tree fs -noappend -no-progress -processors 1 >/dev/null
    cat header kernel fs info > image
    seal
}
# The version and update suites supply different metadata to the same envelope.
sign_update_fixture() {
    cat image "$1" > "$2"
    printf '%08dDENEB002' "$(stat -c %s "$1")" >> "$2"
    openssl pkeyutl -sign -inkey private -rawin -in "$2" -out signature
    cat "$2" signature > update
}
reject() {
    local reason=$1
    shift
    if "$@" >log 2>&1; then fail "accepted $reason: $*"; fi
    grep -Fq -- "$reason" log || { cat log >&2; fail "expected $reason from: $*"; }
}
if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    install_workspace
    reject_rehearsal() { reject "$1" bash "$here/rehearse-install.sh" image; }
    fixture ultimaker_um2-connect
    bash "$here/rehearse-install.sh" image
    printf x | dd of=image bs=1 seek=35 conv=notrunc status=none
    reject_rehearsal 'header CRC'
    fixture onion_omega2p
    reject_rehearsal 'printer profile'
    printf x | dd of=image bs=1 seek=64 conv=notrunc status=none
    reject_rehearsal 'fwtool CRC'
    truncate -s -16 image
    seal
    reject_rehearsal 'kernel CRC'
    fixture ultimaker_um2-connect
    truncate -s -16 image
    printf '\377' | dd of=image bs=1 seek=108 conv=notrunc status=none
    seal
    reject_rehearsal 'filesystem extent'
    truncate -s $((0x1f30000 + 1)) image
    reject_rehearsal 'outside firmware extent'
    echo 'PASS: reject damage, wrong board and partition overrun'
fi
