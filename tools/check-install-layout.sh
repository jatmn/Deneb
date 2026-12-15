#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Inspect a private, immutable snapshot. No mounting, decompression or execution.
set -euo pipefail
export LC_ALL=C
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/check-stock-recovery.sh
source "$here/check-stock-recovery.sh"
install_file_source=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)

hex_at() { od -An -v -tx1 -j "$1" -N "$2" "$image" | tr -d ' \n'; }
word() { printf '%d' "$((16#$(hex_at "$1" 4)))"; }

# The C rules in common/print/install_file*.c are the only copy of the
# signed package format. Build the host driver once per scratch directory.
install_file_check() {
    local scratch=$1 tool=$1/install-file-check
    shift
    if [[ ! -x $tool ]]; then
        command -v cc >/dev/null || fail 'install file checks need a host C compiler (cc)'
        cc -std=gnu11 -O2 -I"$install_file_source/common/print" -o "$tool" \
            "$install_file_source/tools/install-file-check.c" \
            "$install_file_source/common/print/"{install_file,install_file_verify,sha256}.c ||
            fail 'cannot build the install file checker'
    fi
    "$tool" "$@"
}

verify_layout() {
    local image=$1 scratch=$2 size kernel
    size=$(stat -c %s -- "$image")
    kernel=$(install_file_check "$scratch" layout "$image") || fail "${kernel:-install file check failed}"
    dd if="$image" of="$scratch/kernel" iflag=count_bytes,skip_bytes skip=64 count="$kernel" status=none
    printf 'PASS: framing only, %d bytes, filesystem at %#x, exclusive flash end %#x\n' \
        "$size" "$((64 + kernel))" "$((0x50000 + size))"
}

if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
    [[ $# == 1 && -f $1 && ! -L $1 ]] || fail 'supply one regular candidate file'
    umask 077
    tmp=$(mktemp -d)
    trap 'rm -rf -- "$tmp"' EXIT
    head -c $((0x1f30000 + 1)) -- "$1" > "$tmp/image"
    verify_layout "$tmp/image" "$tmp"
fi
