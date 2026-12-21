#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Exercise the patched helper from an OpenWrt build without touching its files.
set -euo pipefail

TOPDIR=$(cd -- "${1:?usage: package-epoch-selftest.sh OPENWRT_DIR}" && pwd)
export TOPDIR
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cp "$TOPDIR/scripts/get_source_date_epoch.sh" "$tmp/epoch"
tree_date=$(<"$TOPDIR/version.date")
git_date=$(git -C "$TOPDIR" log -1 --format=%ct -- package/base-files)

# Staged recipes have no date file. OpenWrt's default prepare step leaves
# an empty one for packages that copy local sources after unpacking.
mkdir "$tmp/staged" "$tmp/empty" "$tmp/dated"
: > "$tmp/empty/version.date"
echo 1700000000 > "$tmp/dated/version.date"

check_date() {
    local actual
    actual=$("$tmp/epoch" "$1")
    if [[ "$actual" != "$2" ]]; then
        printf 'FAIL: %s got epoch %s, expected %s\n' "$1" "$actual" "$2" >&2
        exit 1
    fi
}

for checkout in 1700000001 1700000002; do
    touch -d "@$checkout" "$tmp/epoch"
    check_date "$tmp/staged" "$tree_date"
    check_date "$tmp/empty" "$tree_date"
    check_date "$tmp/dated" 1700000000
    check_date "$TOPDIR/package/base-files" "$git_date"
done

# Without a usable tree date, keep OpenWrt's original last resort.
TOPDIR="$tmp" check_date "$tmp/staged" "$checkout"
echo invalid > "$tmp/version.date"
TOPDIR="$tmp" check_date "$tmp/staged" "$checkout"
echo 'PASS: package dates are independent of checkout time'
