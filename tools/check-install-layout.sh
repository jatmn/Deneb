#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Inspect a private, immutable snapshot. No mounting, decompression or execution.
set -euo pipefail
export LC_ALL=C
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/check-stock-recovery.sh
source "$here/check-stock-recovery.sh"

hex_at() { od -An -v -tx1 -j "$1" -N "$2" "$image" | tr -d ' \n'; }
word() { printf '%d' "$((16#$(hex_at "$1" 4)))"; }
verify_layout() {
    local image=$1 scratch=$2 size trailer info kernel fs used crc
    size=$(stat -c %s -- "$image")
    ((size > 64 + 96 + 24 && size <= 0x1f30000)) || fail 'outside firmware extent'
    [[ $(hex_at 0 4) == 27051956 && $(hex_at 16 8) == 8000000080000000 &&
       $(hex_at 28 4) == 05050203 ]] || fail 'expected Linux MIPS LZMA uImage'
    head -c64 "$image" > "$scratch/header"
    printf '\0\0\0\0' | dd of="$scratch/header" bs=1 seek=4 conv=notrunc status=none
    [[ $(crc32 "$scratch/header") == "$(hex_at 4 4)" ]] || fail 'uImage header CRC'

    trailer=$((size - 16))
    [[ $(hex_at "$trailer" 4) == 46577830 && $(hex_at "$((trailer + 8))" 4) == 01000000 ]] ||
        fail 'missing OpenWrt information trailer'
    info=$((size - $(word "$((size - 4))")))
    (( info > 64 + 96 && info + 8 < trailer && trailer - info <= 65536 )) ||
        fail 'invalid information size'
    [[ $(hex_at "$info" 8) == 0000000000000000 ]] || fail 'unsupported information header'
    head -c "$trailer" "$image" > "$scratch/body"
    crc=$(crc32 "$scratch/body")
    (( (16#$crc ^ 0xffffffff) == $(word "$((trailer + 4))") )) || fail 'fwtool CRC'

    kernel=$(word 12)
    fs=$((64 + kernel))
    (( kernel > 0 && fs + 96 <= info )) || fail 'kernel extent'
    dd if="$image" of="$scratch/kernel" iflag=count_bytes,skip_bytes skip=64 count="$kernel" status=none
    [[ $(crc32 "$scratch/kernel") == "$(hex_at 24 4)" ]] || fail 'kernel CRC'
    [[ $(hex_at "$fs" 4) == 68737173 && $(hex_at "$((fs + 28))" 4) == 04000000 ]] ||
        fail 'expected SquashFS 4 directly after kernel'
    [[ $(hex_at "$((fs + 44))" 4) == 00000000 ]] || fail 'filesystem extent'
    used=$(od -An --endian=little -tu4 -j "$((fs + 40))" -N4 "$image")
    (( used >= 96 && used <= info - fs )) || fail 'filesystem extent'

    dd if="$image" iflag=count_bytes,skip_bytes skip=$((info + 8)) count=$((trailer - info - 8)) status=none |
        jq -se 'length == 1 and (.[0] |
            .metadata_version == "1.1" and .compat_version == "1.0" and
            .supported_devices == ["ultimaker,um2-connect"] and
            .version.target == "ramips/mt76x8" and .version.board == "ultimaker_um2-connect")' >/dev/null ||
        fail 'printer profile required'
    printf 'PASS: framing only, %d bytes, filesystem at %#x, exclusive flash end %#x\n' \
        "$size" "$fs" "$((0x50000 + size))"
}

if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    [[ $# == 1 && -f $1 && ! -L $1 ]] || fail 'supply one regular candidate file'
    umask 077
    tmp=$(mktemp -d)
    trap 'rm -rf -- "$tmp"' EXIT
    head -c $((0x1f30000 + 1)) -- "$1" > "$tmp/image"
    verify_layout "$tmp/image" "$tmp"
fi
