#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Compare local build products only. The companion RAM audit checks this DTB.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/check-image-update.sh
source "$here/check-image-update.sh"
[[ $# == 3 ]] || fail 'usage: check-install-candidate.sh SYSUPGRADE RAW_KERNEL AUDITED_DTB'
for file in "$@"; do
    [[ -f $file && -s $file && ! -L $file ]] || fail 'missing regular build product'
done
umask 077
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
head -c $((0x1f30000 + 1)) -- "$1" > "$tmp/image"
verify_layout "$tmp/image" "$tmp"
verify_controller "$tmp/image" "$tmp"
cat -- "$2" "$3" > "$tmp/expected"
timeout 30 xz --memlimit-decompress=64MiB --format=lzma -dc "$tmp/kernel" |
    cmp - "$tmp/expected" || fail 'unexpected kernel or DTB'
echo 'PASS: printer SquashFS contains the pinned controller file and matches the kernel and audited DTB'
