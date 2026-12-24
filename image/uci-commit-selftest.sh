#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Compile the uci source of an OpenWrt build for this computer, with the
# patches of that build, and make a commit run out of room.
set -euo pipefail

topdir=$(cd -- "${1:?usage: uci-commit-selftest.sh OPENWRT_DIR}" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }

revision=$(sed -n 's/^PKG_SOURCE_VERSION:=//p' "$topdir/package/system/uci/Makefile")
archives=("$topdir"/dl/uci-*"~${revision:0:8}.tar.zst")
[[ ${#archives[@]} -eq 1 && -f ${archives[0]} ]] || fail "expected one archive of uci $revision in $topdir/dl"
mkdir "$tmp/src"
tar --zstd -xf "${archives[0]}" -C "$tmp/src" --strip-components=1
for patch in "$topdir"/package/system/uci/patches/*.patch; do
    patch -s -d "$tmp/src" -p1 < "$patch"
done
: > "$tmp/src/uci_config.h"
# blob.c would need libubox and has no part in a commit.
(cd "$tmp/src" && "${CC:-cc}" -std=gnu99 -DUCI_PREFIX='""' -o "$tmp/uci" \
    cli.c libuci.c file.c util.c delta.c parse.c)

uci() { "$tmp/uci" -c "$tmp/config" -t "$tmp/staged" "$@"; }
# No file can grow past 1 KiB: "large" cannot be saved, "small" can.
limited() (
    trap '' XFSZ
    ulimit -f 1
    uci "$@"
)

for package in large ''; do
    rm -rf "$tmp/config" "$tmp/staged"
    mkdir "$tmp/config" "$tmp/staged"
    printf "\nconfig test 'a'\n\toption value 'old'\n" | tee "$tmp/config/small" > "$tmp/config/large"
    printf "\toption filler '%02000d'\n" 0 >> "$tmp/config/large"
    cp "$tmp/config/large" "$tmp/large"
    uci set large.a.value=new
    uci set small.a.value=new

    name="uci commit${package:+ $package}"
    status=0
    limited commit ${package:+"$package"} 2>/dev/null || status=$?
    [[ $status -eq 1 ]] || fail "$name exited with $status after a failed write"
    cmp "$tmp/large" "$tmp/config/large" || fail "$name changed a file that it could not save"
    [[ $(ls -A "$tmp/config") == $'large\nsmall' ]] || fail "$name left a temporary file"
    [[ -z $(uci changes large) ]] || fail "$name kept a change that it reported as not saved"

    # A full commit goes on with the other packages.
    [[ -n $package ]] || grep -q "option value 'new'" "$tmp/config/small" ||
        fail "$name did not save the package after the failed one"

    uci set large.a.value=new
    uci commit || fail "uci commit failed with enough room"
    for file in large small; do
        grep -q "option value 'new'" "$tmp/config/$file" || fail "$name lost the change to $file"
    done
done
echo 'PASS: uci commit reports a failed write and keeps the saved file'
