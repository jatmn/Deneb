#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Offline only. Never extract paths, execute archive members or access a device.
set -euo pipefail
export LC_ALL=C

fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
usage() {
    echo 'usage: check-stock-recovery.sh STOCK.img [STAGED_PAYLOAD [RAM_LENGTH_HEX RAM_CRC32_HEX RAM_SHA256_HEX]]' >&2
    exit 2
}

check_file() {
    local file=$1 length=$2 sha=$3 actual
    [[ -f $file && ! -L $file ]] || fail 'expected a regular file'
    [[ $(stat -c %s -- "$file") == "$length" ]] || fail 'wrong file length'
    actual=$(sha256sum < "$file")
    [[ ${actual%% *} == "$sha" ]] || fail 'SHA-256 mismatch'
}

check_ram() {
    local length=${1,,} crc=${2,,} sha=${3,,}
    [[ ${length#0x} == "$4" && ${crc#0x} == "$5" ]] ||
        fail 'expected an exact full-length RAM CRC, partial replies are insufficient'
    [[ $sha == "$6" ]] || fail 'RAM SHA-256 mismatch'
}

# gzip's trailer stores the IEEE CRC in little-endian byte order.
crc32() {
    gzip -1n < "$1" | tail -c 8 | od -An -tx1 -N4 |
        awk '{print $4 $3 $2 $1}'
}

verify_archive() {
    local scratch=$1 outer_length=$2 outer_sha=$3 bytes=$4 raw_sha=$5 crc=$6
    shift 6
    [[ $# == 1 || $# == 2 || $# == 5 ]] || usage
    local archive=$1 payload="$scratch/payload"
    # Copy a bounded snapshot first. The bytes that passed the digest
    # must be exactly the bytes the tar reader sees.
    [[ -f $archive && ! -L $archive ]] || fail 'expected a regular archive'
    head -c "$((outer_length + 1))" -- "$archive" > "$scratch/archive"
    check_file "$scratch/archive" "$outer_length" "$outer_sha"
    tar --extract --gzip --to-stdout --file="$scratch/archive" -- ./omega2.bin > "$payload"
    check_file "$payload" "$bytes" "$raw_sha"
    [[ $bytes -le $((0x1f30000)) && $(crc32 "$payload") == "$crc" ]] ||
        fail 'payload length or CRC-32 differs'
    printf 'PASS: archive and embedded omega2.bin (%d bytes, length 0x%x, CRC-32 %s)\n' "$bytes" "$bytes" "$crc"
    if (( $# >= 2 )); then
        check_file "$2" "$bytes" "$raw_sha"
        echo 'PASS: staged file matches embedded recovery payload'
    fi
    if (( $# == 5 )); then
        check_ram "$3" "$4" "$5" "$(printf '%x' "$bytes")" "$crc" "$raw_sha"
        echo 'PASS: supplied RAM length, CRC-32 and SHA-256 match'
    fi
    echo 'File checks only. No hardware action is authorized.'
}

if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    umask 077
    scratch=$(mktemp -d)
    trap 'rm -rf -- "$scratch"' EXIT
    verify_archive "$scratch" 21263973 \
        774632587fc8b434f78efdde01f040483d1eb4616ddb38bcf3f216e322c939c7 \
        21233843 064f8343140225303648b448c7c69475af84079a28fafc712a305a9717e7a2bc \
        458213e4 "$@"
fi
