#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Offline only. Never extract paths, execute archive members or access a device.
set -euo pipefail
export LC_ALL=C

fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
usage() {
    echo 'usage: check-stock-recovery.sh STOCK.img [STAGED_PAYLOAD [RAM_LENGTH_HEX RAM_CRC32_HEX]]' >&2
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
    local length=${1,,} crc=${2,,}
    [[ ${length#0x} == 14400b3 && ${crc#0x} == 458213e4 ]] ||
        fail 'expected an exact full-length RAM CRC, partial replies are insufficient'
}

main() {
    local scratch=$1
    shift
    [[ $# == 1 || $# == 2 || $# == 4 ]] || usage
    local archive=$1 payload="$scratch/payload"
    local raw_sha=064f8343140225303648b448c7c69475af84079a28fafc712a305a9717e7a2bc
    # Copy a bounded snapshot first. The bytes that passed the digest
    # must be exactly the bytes the tar reader sees.
    [[ -f $archive && ! -L $archive ]] || fail 'expected a regular archive'
    head -c 21263974 -- "$archive" > "$scratch/archive"
    check_file "$scratch/archive" 21263973 774632587fc8b434f78efdde01f040483d1eb4616ddb38bcf3f216e322c939c7
    tar --extract --gzip --to-stdout --file="$scratch/archive" -- ./omega2.bin > "$payload"
    check_file "$payload" 21233843 "$raw_sha"
    local sum bytes
    read -r sum bytes < <(cksum -a crc32b < "$payload")
    [[ $bytes == 21233843 && $bytes -le $((0x1f30000)) && $(printf '%08x' "$sum") == 458213e4 ]] ||
        fail 'payload length or CRC-32 differs'
    echo "PASS: stock archive and embedded omega2.bin ($bytes bytes, length 0x14400b3, CRC-32 458213e4)"
    if (( $# >= 2 )); then
        check_file "$2" "$bytes" "$raw_sha"
        echo 'PASS: staged file matches embedded recovery payload'
    fi
    if (( $# == 4 )); then
        check_ram "$3" "$4"
        echo 'PASS: supplied RAM length and CRC match'
    fi
    echo 'File checks only. No hardware action is authorized.'
}

if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    umask 077
    scratch=$(mktemp -d)
    trap 'rm -rf -- "$scratch"' EXIT
    main "$scratch" "$@"
fi
