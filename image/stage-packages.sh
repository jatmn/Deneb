#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Stage the in-tree package feed and its sources in a disposable OpenWrt tree.
set -euo pipefail

repo=$(cd -- "$(dirname -- "$0")/.." && pwd)
work=$(cd -- "${1:?OpenWrt work directory required}" && pwd)
[[ -f "$work/rules.mk" && -d "$work/package" && "$work" != "$repo" ]] || exit 1
cd "$repo"
lvgl=$(git rev-parse HEAD:ui/lib/lvgl)
if [[ ! -f ui/lib/lvgl/lvgl.h || $(git -C ui/lib/lvgl rev-parse HEAD) != "$lvgl" ]]; then
    echo 'Initialize the pinned UI dependency with git submodule update --init ui/lib/lvgl' >&2
    exit 1
fi

src="$work/deneb-src"
rm -rf -- "$src" "$work/package/deneb"
mkdir -p "$src/ui/lib/lvgl"
# Keep local build outputs, keys and unrelated files out of the source tree.
git ls-files -z -- ui web common dfsvc printsvc motion-controller/stock LICENSES/GPL-3.0-or-later.txt ':!ui/lib/lvgl' |
    rsync -a --from0 --files-from=- ./ "$src/"
git -C ui/lib/lvgl archive "$lvgl" src '*.h' LICENCE.txt | tar -x -C "$src/ui/lib/lvgl"
git rev-parse --short=12 HEAD > "$src/version"
cp -a image/packages "$work/package/deneb"

# OpenWrt overlays these headers before applying the ILI9341 patch.
# Keep the inputs in archive_patches_sha256 in sync with this list.
panel="$work/target/linux/ramips/files/drivers/staging/fbtft"
mkdir -p "$panel"
cp "$src/ui/src/boot_frame.h" "$panel/"
cp "$src/ui/src/assets/deneb_logo_116.c" "$panel/deneb_logo_116.h"

# OpenWrt hashes each package directory for its .prepared stamp. Include
# external source changes even after a build-tree cache restore.
digest=$(cd "$src" && find . -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum | sha256sum)
for package in "$work"/package/deneb/deneb-*; do
    printf '%s\n' "$digest" > "$package/deneb-source.sha256"
done
