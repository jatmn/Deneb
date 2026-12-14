#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Stage the in-tree package feed and its sources in a disposable OpenWrt tree.
set -euo pipefail

repo=$(cd -- "$(dirname -- "$0")/.." && pwd)
work=$(cd -- "${1:?OpenWrt work directory required}" && pwd)
[[ -f "$work/rules.mk" && -d "$work/package" && "$work" != "$repo" ]] || exit 1
cd "$repo"
if [[ ! -f ui/lib/lvgl/lvgl.h ]]; then
    echo 'Initialize the pinned UI dependency with git submodule update --init ui/lib/lvgl' >&2
    exit 1
fi

src="$work/deneb-src"
rm -rf -- "$src" "$work/package/deneb"
mkdir -p "$src/ui/lib/lvgl"
inputs=(ui web common dfsvc printsvc motion-controller/stock LICENSES/GPL-3.0-or-later.txt)
if [[ $# == 2 ]]; then
    # Only the private Git export already contains the pinned LVGL subset.
    [[ $2 =~ ^[a-f0-9]{12}$ && ! -e .git ]]
    cp -a --parents -- "${inputs[@]}" "$src/"
    printf '%s\n' "$2" > "$src/version"
else
    # Dirty development builds still stage tracked files from the checkout.
    lvgl=$(git rev-parse HEAD:ui/lib/lvgl)
    [[ $(git -C ui/lib/lvgl rev-parse HEAD) == "$lvgl" ]]
    git ls-files -z -- "${inputs[@]}" ':!ui/lib/lvgl' |
        rsync -a --from0 --files-from=- ./ "$src/"
    git -C ui/lib/lvgl archive "$lvgl" src '*.h' LICENCE.txt | tar -x -C "$src/ui/lib/lvgl"
    git rev-parse --short=12 HEAD > "$src/version"
fi
cp -a image/packages "$work/package/deneb"

# Build the lossless panel overlay before OpenWrt applies the fbtft patch.
bash image/splash/prepare.sh "$work/target/linux/ramips/files/drivers/staging/fbtft"

# OpenWrt hashes each package directory for its .prepared stamp. Include
# external source changes even after a build-tree cache restore.
digest=$(cd "$src" && find . -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum | sha256sum)
for package in "$work"/package/deneb/deneb-*; do
    printf '%s\n' "$digest" > "$package/deneb-source.sha256"
done
