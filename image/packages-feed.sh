#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Fetch OpenWrt's packages feed at its pin into an OpenWrt directory.
set -euo pipefail

usage='usage: packages-feed.sh OPENWRT_DIR REPOSITORY COMMIT'
cd -- "${1:?$usage}"
repo=${2:?$usage} commit=${3:?$usage}

printf 'src-git packages %s^%s\n' "$repo" "$commit" > feeds.conf
updated=true
./scripts/feeds update packages || updated=false
# OpenWrt keeps a feed that it has once fetched from the same address, even if
# that fetch failed. Deneb also changes the lighttpd recipe in the feed, and
# the next build here can be one of a revision without that change. So forget
# the address: the next build fetches the feed again.
printf 'changed by Deneb\n' > feeds/packages.tmp/location
"$updated"
actual=$(git -C feeds/packages rev-parse HEAD)
if [[ $actual != "$commit" ]]; then
    printf 'FAIL: packages feed HEAD is %s, expected %s\n' "$actual" "$commit" >&2
    exit 1
fi
