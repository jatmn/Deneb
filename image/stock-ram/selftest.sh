#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
dir=$(cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cc -std=c11 -Wall -Wextra -Werror -O2 "$dir/test.c" -lcrypto -o "$tmp/test"
"$tmp/test"

# Independent omega2.bin digest from STOCK_RECOVERY_PREFLIGHT_2026-12-11.md.
# Changing both production pins together must still fail this check.
pin=064f8343140225303648b448c7c69475af84079a28fafc712a305a9717e7a2bc
if ! grep -Fq "deneb_stock_check(\"$pin\");" "$dir/deneb-stock.h" ||
    ! grep -Fq "21233843 $pin " "$dir/../../tools/check-stock-recovery.sh"; then
    echo 'FAIL: expected the recorded stock application SHA-256 in both verifiers' >&2
    exit 1
fi

# Reject target cache use before attempting a checkout or a build.
for mode in --incremental --build-cache; do
    args=("$mode")
    if [[ "$mode" == --build-cache ]]; then args+=("$tmp/tree"); fi
    if bash "$dir/../build.sh" --stock-ram-verifier "${args[@]}" --jobs 0 >"$tmp/log" 2>&1; then
        echo "FAIL: accepted $mode with the verifier" >&2
        exit 1
    fi
    grep -Fq 'needs a full build without a target cache' "$tmp/log"
done
echo 'PASS: verifier cannot reuse a target archive'

# Host only. Synthetic 7N1 calibration symbols in lowercase hex. Match an
# isolated reply, never the contents of a log or the state of a USB port.
stop_pattern=$(<"$dir/stop-reply.ere")
# These six message and four prompt forms occurred in synthetic
# calibration. Exercise each combination with both endings, including
# the shorter message followed by the idle prompt in attempt 21.
messages=(2e570b4125391d012a3525392e 2e570b4125391d013525392e
          2e570b4125391d2a3525392e 2e570b4125391d012a35252e
          2e570b4125391d0135252e 2e570b4125391d2a35252e)
prompts=(2a2b560549021a02 2a560549021a02 2a2b5605021a02 2a5605021a02)
for message in "${messages[@]}"; do
    for prompt in "${prompts[@]}"; do
        frame="${message}0a0d${prompt}"
        for ending in 0a0d 7e; do
            if [[ ! $frame$ending =~ $stop_pattern ]]; then
                echo "FAIL: unrecognized synthetic reply $frame$ending" >&2
                exit 1
            fi
            for damaged in "" "$frame" "$prompt$ending" "${message}0a0d" "${frame}7f" \
                "${frame}${ending}00" "00$frame$ending" "00${frame:2}$ending" \
                "${frame%??}00$ending" "${message}0d0a$prompt$ending" \
                "2e570b4125391d3525392e0a0d$prompt$ending"; do
                if [[ $damaged =~ $stop_pattern ]]; then
                    echo 'FAIL: damaged stop reply accepted' >&2
                    exit 1
                fi
            done
        done
    done
done
echo 'PASS: calibrated USB stop message and prompt variants with both endings'
