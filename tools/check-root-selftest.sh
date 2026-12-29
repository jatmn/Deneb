#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Shared by the dependency notice and security model --selftest modes.
# Keep the scratch path global so the EXIT trap sees it after selftest returns.
checker=$1
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT

# Each case starts with the same snapshot and can apply one initial edit.
seed() {
    fixture="$scratch/$1"
    mkdir "$fixture"
    tar -xf "$scratch/inputs.tar" -C "$fixture"
    if (( $# > 1 )); then
        sed -i "$3" "$fixture/$2"
    fi
}

# Run once per fixture and check every label/diagnostic pair against that run.
expect_check() {
    local log="$scratch/${fixture##*/}.log" status=0
    "$checker" --root "$fixture" > "$log" 2>&1 || status=$?
    while (( $# )); do
        if [[ ${2:?expected diagnostic or success} == success && $status == 0 ]]; then
            printf 'PASS: selftest accepts %s\n' "$1"
        elif [[ $2 != success && $status != 0 ]] && grep -Fq -- "$2" "$log"; then
            printf 'PASS: selftest rejects %s\n' "$1"
        else
            cat "$log" >&2
            printf 'FAIL: selftest %s: expected %s, got exit %s\n' "$1" "$2" "$status" >&2
            exit 1
        fi
        shift 2
    done
}
