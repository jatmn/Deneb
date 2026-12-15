#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Offline only. Never extract paths, execute archive members or access a device.
set -euo pipefail
export LC_ALL=C

fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
usage() {
    echo 'usage: check-stock-recovery.sh STOCK.img [STAGED_PAYLOAD [RAM_LENGTH_HEX RAM_CRC32_HEX RAM_SHA256_HEX]]' >&2
    echo '       check-stock-recovery.sh --compare-flash STOCK.img BEFORE.bin AFTER.bin' >&2
    echo '       check-stock-recovery.sh --compare-preboot STOCK.img BEFORE.bin PREBOOT.bin' >&2
    echo '       check-stock-recovery.sh --compare-sequence STOCK.img BEFORE.bin PREBOOT.bin AFTER.bin' >&2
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

# Compare saved full-chip dumps only. For UM2C_00100503, the last 179
# application bytes overlap the writable overlay once Linux has booted.
compare_flash() {
    local scratch=$1 before=$2 after=$3 mode=$4 file label
    local size=$((0x2000000)) firmware=$((0x50000)) user=$((0x1f80000))
    local stock_prefix=$((0x1440000)) region=prefix target=${5:-stock}
    local span=$stock_prefix readback=after preboot=${6-}
    local -a captures=(before after)
    if [[ $mode == --compare-sequence ]]; then
        [[ $target == stock ]] || fail 'only stock supports a post-boot prefix comparison'
        [[ ! $preboot -ef $before && ! $preboot -ef $after ]] || fail 'supply a separate preboot dump'
        captures=(before preboot after)
        readback=preboot
    fi
    if [[ $mode == --compare-preboot || $mode == --compare-sequence ]]; then
        # Use the verified payload length, without rounding to an erase block.
        span=$(stat -c %s "$scratch/payload")
        ((span > 0 && span <= user - firmware)) || fail 'payload outside firmware partition'
        region=payload
    elif [[ $mode != --compare-flash || $target != stock ]]; then
        fail 'only stock supports a post-boot prefix comparison'
    fi
    [[ ! $before -ef $after ]] || fail 'supply separate before and after dumps'
    for label in "${captures[@]}"; do
        file=${!label}
        [[ -f $file && ! -L $file ]] || fail "expected a regular $label dump"
        head -c "$((size + 1))" < "$file" > "$scratch/$label" || fail "cannot copy $label dump"
        [[ $(stat -c %s "$scratch/$label") == "$size" ]] || fail "expected a 32 MiB $label dump"
        [[ $label != before ]] || continue
        cmp -s -n "$firmware" "$scratch/before" "$scratch/$label" ||
            fail "$label dump bootloader, environment or factory data differs"
        cmp -s -i "$user" "$scratch/before" "$scratch/$label" ||
            fail "$label dump user partition differs"
    done
    cmp -s -n "$span" -i "0:$firmware" "$scratch/payload" "$scratch/$readback" ||
        fail "readback firmware $region differs from $target ($readback dump)"
    if [[ $mode == --compare-sequence ]]; then
        cmp -s -n "$stock_prefix" -i "0:$firmware" "$scratch/payload" "$scratch/after" ||
            fail 'after dump firmware prefix differs from stock'
        # Split the writable overlay at the exact end of the verified payload.
        local start=$((firmware + stock_prefix)) end=$((firmware + span)) part
        local -a changes=()
        for part in trailer overlay_tail; do
            if cmp -s -n "$((end - start))" -i "$start" "$scratch/preboot" "$scratch/after"; then
                changes+=("$part=unchanged")
            else
                [[ $? == 1 ]] || fail "cannot compare $part"
                changes+=("$part=changed")
            fi
            start=$end
            end=$user
        done
        echo 'PREBOOT and AFTER match the stock prefix. Boot and capture order unverified.'
        echo "PREBOOT to AFTER  ${changes[*]}"
        echo 'BEFORE to PREBOOT'
    fi
    if [[ $region == payload ]]; then
        echo "Protected regions unchanged. All $span payload bytes match $target. Capture time unverified."
    else
        echo 'Protected regions unchanged. First 324 firmware blocks match stock. Writable overlay excluded.'
    fi
    if cmp -s -n "$span" -i "$firmware" "$scratch/before" "$scratch/$readback"; then
        echo "$region=unchanged ${target^} already matched. No write shown."
        return
    else
        [[ $? == 1 ]] || fail "cannot compare the previous firmware $region"
    fi
    # The earlier dump may already contain stock up to the overlay. In
    # that case a payload change can come from the trailer alone.
    if [[ $target == stock && $region == payload ]]; then
        if cmp -s -n "$stock_prefix" -i "$firmware" "$scratch/before" "$scratch/$readback"; then
            echo 'payload=trailer_only Stock prefix already matched. Payload changes confined to the 179-byte trailer. Boot unverified.'
            return
        else
            [[ $? == 1 ]] || fail 'cannot compare the previous firmware prefix'
        fi
    fi
    echo "$region=changed_to_${target,,} Previous firmware $region differed. Boot unverified."
}

verify_archive() {
    local scratch=$1 outer_length=$2 outer_sha=$3 bytes=$4 raw_sha=$5 crc=$6
    shift 6
    local compare=''
    if [[ ${1-} == --compare-sequence ]]; then
        [[ $# == 5 ]] || usage
        compare=$1
        shift
    elif [[ ${1-} == --compare-flash || ${1-} == --compare-preboot ]]; then
        [[ $# == 4 ]] || usage
        compare=$1
        shift
    else
        [[ $# == 1 || $# == 2 || $# == 5 ]] || usage
    fi
    local archive=$1 payload="$scratch/payload"
    # Copy a bounded snapshot first. The bytes that passed the digest
    # must be exactly the bytes the tar reader sees.
    [[ -f $archive && ! -L $archive ]] || fail 'expected a regular archive'
    head -c "$((outer_length + 1))" < "$archive" > "$scratch/archive"
    check_file "$scratch/archive" "$outer_length" "$outer_sha"
    tar --extract --gzip --to-stdout --file="$scratch/archive" -- ./omega2.bin > "$payload"
    check_file "$payload" "$bytes" "$raw_sha"
    [[ $bytes -le $((0x1f30000)) && $(crc32 "$payload") == "$crc" ]] ||
        fail 'payload length or CRC-32 differs'
    printf 'PASS: archive and embedded omega2.bin (%d bytes, length 0x%x, CRC-32 %s)\n' "$bytes" "$bytes" "$crc"
    if [[ -n $compare ]]; then
        echo 'File checks only. No hardware action is authorized.'
        if [[ $compare == --compare-sequence ]]; then
            local before=$2 preboot=$3 after=$4
            compare_flash "$scratch" "$before" "$after" "$compare" stock "$preboot"
        else
            compare_flash "$scratch" "$2" "$3" "$compare"
        fi
        return
    elif (( $# >= 2 )); then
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
