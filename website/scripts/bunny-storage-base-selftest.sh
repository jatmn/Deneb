#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0

set -euo pipefail

root="$(cd -- "$(dirname -- "$0")/.." && pwd)"
helper="${root}/scripts/bunny-storage-base.sh"

check() {
    local base="$1" want="$1/deneb3d" suffix got
    for suffix in "${@:2}"; do
        got="$(bash "$helper" "$base$suffix" "deneb3d")"
        if [[ "$got" != "$want" ]]; then
            echo "bunny-storage-base.sh '$base$suffix' 'deneb3d' => '$got' (want '$want')" >&2
            exit 1
        fi
    done
}

check "https://storage.bunnycdn.com" "" "/" "/deneb3d" "/deneb3d/"
check "https://ny.storage.bunnycdn.com" "" "/deneb3d"

echo "Bunny storage base self-test: PASS"
