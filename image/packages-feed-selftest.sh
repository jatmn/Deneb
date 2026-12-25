#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Fetch a small packages feed with the feed scripts of an OpenWrt build. A
# second run in the same directory must recover from a pin that could not be
# fetched, and must drop what a build changed in the feed.
set -euo pipefail

topdir=$(cd -- "${1:?usage: packages-feed-selftest.sh OPENWRT_DIR}" && pwd)
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
fail() {
    printf 'FAIL: %s\n' "$*" >&2
    cat "$tmp/log" >&2
    exit 1
}
export GIT_CONFIG_GLOBAL=/dev/null GIT_CONFIG_NOSYSTEM=1
export GIT_AUTHOR_NAME=test GIT_AUTHOR_EMAIL=test@example.invalid
export GIT_COMMITTER_NAME=test GIT_COMMITTER_EMAIL=test@example.invalid

mkdir "$tmp/openwrt"
git -C "$topdir" archive HEAD | tar -x -C "$tmp/openwrt"
feed=$tmp/openwrt/feeds/packages
commit_recipe() {
    printf '%s\n' "$2" > "$1/recipe"
    git -C "$1" add recipe
    git -C "$1" commit -q -m "$2"
}
git init -q "$tmp/remote"
commit_recipe "$tmp/remote" other
git clone -q "$tmp/remote" "$tmp/later"
commit_recipe "$tmp/later" pinned
pin=$(git -C "$tmp/later" rev-parse HEAD)
fetch() { bash "$here/packages-feed.sh" "$tmp/openwrt" "file://$tmp/remote" "$pin" > "$tmp/log" 2>&1; }

# The remote does not have the pinned commit yet, so only the clone succeeds.
! fetch || fail 'a feed without the pinned commit was accepted'
[[ $(< "$feed/recipe") == other ]] || fail 'the clone before the pinned commit did not run'
git -C "$tmp/remote" fetch -q "$tmp/later" HEAD:refs/heads/later
fetch || fail 'no recovery after the pinned commit could not be fetched'
[[ $(git -C "$feed" rev-parse HEAD) == "$pin" ]] || fail 'the feed is not at its pin'

printf 'changed by a build\n' > "$feed/recipe"
printf 'added by a build\n' > "$feed/patch"
fetch || fail 'no second fetch after a build changed the feed'
[[ -z $(git -C "$feed" status --porcelain) ]] || fail 'a change of the last build stayed in the feed'
printf 'PASS: packages feed self-test\n'
