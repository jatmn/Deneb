#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Stage the in-tree package feed and its sources in a disposable OpenWrt tree.
# deneb-src/version holds the image version (image/version.sh) that every
# Deneb program is built with.
set -euo pipefail

repo=$(cd -- "$(dirname -- "$0")/.." && pwd)
# shellcheck source=image/version.sh
source "$repo/image/version.sh"
if [[ ! -f "$repo/ui/lib/lvgl/lvgl.h" ]]; then
    echo 'Initialize the pinned UI dependency with git submodule update --init ui/lib/lvgl' >&2
    exit 1
fi

inputs=(ui web common dfsvc printsvc motion-controller/stock LICENSES/GPL-3.0-or-later.txt)
# The trusted update key, in the PEM form the host checkers take. Without
# DENEB_UPDATE_KEY the image gets the test-only key, whose private half was
# discarded, so it refuses every Deneb file. Public keys only, never a
# private key. The written file is checked again in the finished image.
if [[ -n ${DENEB_UPDATE_KEY:-} ]]; then
    update_key=$(realpath -e -- "$DENEB_UPDATE_KEY")
    update_key_comment='Deneb update key'
else
    update_key=$repo/image/keys/test-only-update-key.pub
    update_key_comment='Deneb TEST-ONLY update key, never for release'
fi
update_key_text=$(bash "$repo/image/update-key.sh" "$update_key" "$update_key_comment")
if [[ $# == 1 ]]; then
    # Local builds use tracked working files and the pinned LVGL revision.
    # Check before the OpenWrt build and again before replacing staged files.
    untracked=$(git -C "$repo" ls-files --others --exclude-standard -- \
        "${inputs[@]}" image/packages ':!ui/lib/lvgl')
    if [[ -n $untracked ]]; then
        printf 'Add new package inputs to Git or move them outside the source tree:\n%s\n' "$untracked" >&2
        exit 1
    fi
    lvgl=$(git -C "$repo" rev-parse HEAD:ui/lib/lvgl)
    current=$(git -C "$repo/ui/lib/lvgl" rev-parse HEAD)
    changes=$(git -C "$repo/ui/lib/lvgl" status --porcelain --untracked-files=all --ignore-submodules=none)
    if [[ $current != "$lvgl" || -n $changes ]]; then
        echo 'Local builds require a clean ui/lib/lvgl at the pinned commit. Save your changes before updating the submodule.' >&2
        exit 1
    fi
    if [[ $1 == --check-local ]]; then exit 0; fi
elif [[ $# == 2 && $1 != --check-local ]]; then
    # Only the private Git export already contains the pinned LVGL subset.
    if ! deneb_version_image "$2" || [[ -e $repo/.git ]]; then exit 1; fi
else
    exit 2
fi

work=$(cd -- "${1:?OpenWrt work directory required}" && pwd)
[[ -f "$work/rules.mk" && -d "$work/package" && "$work" != "$repo" ]] || exit 1
cd "$repo"
src="$work/deneb-src"
rm -rf -- "$src" "$work/package/deneb"
mkdir -p "$src/ui/lib/lvgl"
if [[ $# == 2 ]]; then
    cp -a --parents -- "${inputs[@]}" "$src/"
    cp -a image/packages "$work/package/deneb"
    printf '%s\n' "$2" > "$src/version"
else
    git ls-files -z -- "${inputs[@]}" ':!ui/lib/lvgl' |
        rsync -a --from0 --files-from=- ./ "$src/"
    git -C image/packages ls-files -z -- . |
        rsync -a --from0 --files-from=- image/packages/ "$work/package/deneb/"
    git -C ui/lib/lvgl archive "$lvgl" src '*.h' LICENCE.txt | tar -x -C "$src/ui/lib/lvgl"
    # Only a checkout with changes stages from the working tree: a test build.
    deneb_version_resolve '' "$(git rev-parse --verify HEAD)" true > "$src/version"
fi
printf '%s\n' "$update_key_text" > "$src/update-key.pub"

# Build the lossless panel overlay before OpenWrt applies the fbtft patch.
bash image/splash/prepare.sh "$work/target/linux/ramips/files/drivers/staging/fbtft"

# OpenWrt hashes each package directory for its .prepared stamp. Include
# external source changes even after a build-tree cache restore.
digest=$(cd "$src" && find . -type f -print0 | LC_ALL=C sort -z | xargs -0 sha256sum | sha256sum)
for package in "$work"/package/deneb/deneb-*; do
    printf '%s\n' "$digest" > "$package/deneb-source.sha256"
done

# The working tree has the modes its checkout's umask gave, and the files
# written above have the caller's. Packages copy some of these files into
# the image as they are.
chmod -R u+rwX,go=rX -- "$src" "$work/package/deneb"
