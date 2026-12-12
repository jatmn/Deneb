#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/check-install-layout.sh
source "$here/check-install-layout.sh"

be32() {
    local n=$1 shift byte
    for shift in 24 16 8 0; do
        printf -v byte '%03o' "$((n >> shift & 255))"
        printf '%b' "\\$byte"
    done
}
fixture() {
    local board=$1 crc
    printf 'fake' > kernel
    {
        be32 0x27051956; be32 0; be32 0; be32 4
        be32 0x80000000; be32 0x80000000; be32 "0x$(crc32 kernel)"
        be32 0x05050203; head -c32 /dev/zero
    } > header
    crc=$(crc32 header)
    be32 "0x$crc" | dd of=header bs=1 seek=4 conv=notrunc status=none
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
seal() {
    local crc
    crc=$(crc32 image)
    { printf FWx0; be32 "$((16#$crc ^ 0xffffffff))"; be32 0x01000000; be32 "$(($(stat -c %s info) + 16))"; } >> image
}
reject() {
    if bash "$here/rehearse-install.sh" image > log 2>&1; then fail "accepted $1"; fi
    grep -Fq "$1" log || { cat log >&2; fail "expected $1"; }
}
if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    tmp=$(mktemp -d)
    trap 'rm -rf -- "$tmp"' EXIT
    cd "$tmp"
    fixture ultimaker_um2-connect
    bash "$here/rehearse-install.sh" image
    printf x | dd of=image bs=1 seek=35 conv=notrunc status=none
    reject 'header CRC'
    fixture onion_omega2p
    reject 'printer profile'
    printf x | dd of=image bs=1 seek=64 conv=notrunc status=none
    reject 'fwtool CRC'
    truncate -s -16 image
    seal
    reject 'kernel CRC'
    fixture ultimaker_um2-connect
    truncate -s -16 image
    printf '\377' | dd of=image bs=1 seek=108 conv=notrunc status=none
    seal
    reject 'filesystem extent'
    truncate -s $((0x1f30000 + 1)) image
    reject 'outside firmware extent'
    echo 'PASS: reject damage, wrong board and partition overrun'
fi
