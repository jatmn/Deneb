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
