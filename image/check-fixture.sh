#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Image checker self-tests keep the last report for case-specific assertions.

check_pass() {
    local label=$1 out="${tmp:?}/out.log"
    shift
    if ! "$@" > "$out" 2>&1; then
        cat "$out" >&2
        printf 'FAIL: expected PASS for %s\n' "$label" >&2
        exit 1
    fi
    printf 'PASS: %s\n' "$label"
}

check_rejection() {
    local label=$1 pattern=$2 out="${tmp:?}/out.log"
    shift 2
    if "$@" > "$out" 2>&1; then
        cat "$out" >&2
        printf 'FAIL: expected failure for %s, but check passed\n' "$label" >&2
        exit 1
    fi
    if ! grep -Fq -- "$pattern" "$out"; then
        cat "$out" >&2
        printf 'FAIL: %s failed without expected diagnostic: %s\n' "$label" "$pattern" >&2
        exit 1
    fi
    printf 'PASS: rejects %s\n' "$label"
}
