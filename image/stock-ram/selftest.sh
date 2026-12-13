#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
dir=$(cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cc -std=c11 -Wall -Wextra -Werror -O2 "$dir/test.c" -lcrypto -o "$tmp/test"
"$tmp/test"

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
message=2e570b4125391d012a3525392e
prompt=2a2b560549021a02
frame="${message}0a0d${prompt}"
for ending in 0a0d 7e; do
    if [[ ! $frame$ending =~ $stop_pattern ]]; then
        echo "FAIL: unrecognized stop reply ending $ending" >&2
        exit 1
    fi
done
for damaged in "" "$frame" "${prompt}7e" "${message}0a0d" "${frame}7f" \
    "${frame}7e00" "00${frame}7e" "00${frame:2}7e" "${frame%??}007e" \
    "${message}0d0a${prompt}7e"; do
    if [[ $damaged =~ $stop_pattern ]]; then
        echo 'FAIL: damaged stop reply accepted' >&2
        exit 1
    fi
done
echo 'PASS: calibrated USB stop message with line-terminated and idle prompts'
