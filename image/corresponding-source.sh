#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Assemble the complete corresponding source of one image build into a new
# directory: every upstream archive the installed packages were built from,
# with its recorded SHA-256, the OpenWrt tree and packages feed at the
# pinned revisions, the Deneb source archive with its patches, recipes and
# build scripts, the LVGL sources it builds, the resolved OpenWrt and kernel
# configurations, and the offer from the image's notices.
#
# usage: image/corresponding-source.sh INVENTORY_DIR BUILD_DIR WORK_DIR NEW_DIR
#   INVENTORY_DIR  output of image/inventory.sh for the build
#   BUILD_DIR      output of image/build.sh
#   WORK_DIR       the OpenWrt work directory of that build
#
# Run it in a checkout that holds the build's LVGL revision in ui/lib/lvgl.
# The stock controller HEX is not part of it: Deneb does not have its source.

set -euo pipefail -o noglob
export LC_ALL=C
export GIT_NO_REPLACE_OBJECTS=1

die() {
    printf 'FAIL [corresponding-source]: %s\n' "$*" >&2
    exit 1
}
[[ $# == 4 ]] || {
    echo 'usage: image/corresponding-source.sh INVENTORY_DIR BUILD_DIR WORK_DIR NEW_DIR' >&2
    exit 2
}
root=$(cd -- "$(dirname -- "$0")/.." && pwd)
# shellcheck source=image/version.sh
source "$root/image/version.sh"
inventory=$(realpath -e -- "$1")
build=$(realpath -e -- "$2")
work=$(realpath -e -- "$3")
parent=$(realpath -e -- "$(dirname -- "$4")")
dest="$parent/$(basename -- "$4")"
[[ ! -e $dest && ! -L $dest ]] || die "destination exists: $dest"

# Both outputs must be complete and unchanged, and belong to one build.
for dir in "$inventory" "$build"; do
    [[ -f $dir/SHA256SUMS && ! -L $dir/SHA256SUMS ]] || die "missing $dir/SHA256SUMS"
    (cd "$dir" && sha256sum --strict --check --quiet SHA256SUMS) || die "checksums of $dir do not match"
done
sha() { sha256sum < "$1" | cut -c1-64; }
for name in openwrt.config sources.json packages.json notices.tar.gz kernel.config build-metadata.txt; do
    [[ -f $build/$name && ! -L $build/$name ]] || die "missing $name in $build"
    grep -Eq "^[0-9a-f]{64}  $name\$" "$build/SHA256SUMS" || die "$name is not checksummed in $build"
done
info=$(jq -er '[.revisions.deneb, .revisions.openwrt, .revisions.packages, .revisions.lvgl,
                .sha256.config, .sha256.sources] | @tsv' "$inventory/build.json") || die 'invalid build.json'
IFS=$'\t' read -r deneb openwrt feed lvgl config_sum sources_sum <<< "$info"
for rev in "$deneb" "$openwrt" "$feed" "$lvgl"; do
    [[ $rev =~ ^[0-9a-f]{40}$ ]] || die 'invalid revision in build.json'
done
[[ $(sha "$build/openwrt.config") == "$config_sum" && $(sha "$build/sources.json") == "$sources_sum" ]] ||
    die 'the build output does not match the inventory'
cmp -s "$build/sources.json" "$inventory/sources.json" || die 'the source records differ'
[[ $(git -C "$work" rev-parse --verify HEAD) == "$openwrt" ]] || die "OpenWrt work tree is not at $openwrt"
[[ $(git -C "$work/feeds/packages" rev-parse --verify HEAD) == "$feed" ]] ||
    die "packages feed is not at $feed"
git -C "$root/ui/lib/lvgl" cat-file -e "$lvgl^{commit}" 2>/dev/null || die "LVGL $lvgl is not in $root/ui/lib/lvgl"
# The version identity the inventory checked against this build.
[[ -f $inventory/build-info.json && ! -L $inventory/build-info.json &&
   $(sha "$inventory/build-info.json") == "$(jq -r .sha256.build_info "$inventory/build.json")" ]] ||
    die 'missing or unchecked build-info.json'
if ! version=$(jq -er 'select(.commit == $deneb) | .version' --arg deneb "$deneb" "$inventory/build-info.json") ||
   ! deneb_version_image "$version"; then
    die 'build-info.json names another build'
fi

out=$(mktemp -d -- "$parent/.corresponding-source.XXXXXXXX")
trap 'rm -rf -- "$out"' EXIT
mkdir "$out/dl"

# Upstream archives, each once, as the build recorded them.
jq -r '[.[] | select(.archive) | [.archive, .sha256]] | unique[] | @tsv' "$build/sources.json" > "$out/archives"
while IFS=$'\t' read -r archive digest; do
    [[ $archive =~ ^[A-Za-z0-9][A-Za-z0-9._+~-]*$ && $archive != *..* ]] || die "invalid archive name $archive"
    file="$work/dl/$archive"
    [[ -f $file && ! -L $file ]] || die "missing upstream archive $archive"
    cp -- "$file" "$out/dl/$archive"
    [[ $(sha "$out/dl/$archive") == "$digest" ]] || die "upstream archive $archive does not match its record"
done < "$out/archives"
rm -- "$out/archives"

tree() { git -C "$1" -c tar.umask=0022 archive --format=tar --prefix="$2/" "$3" "${@:4}" | gzip -9n; }
tree "$work" openwrt "$openwrt" > "$out/openwrt-$openwrt.tar.gz"
tree "$work/feeds/packages" packages "$feed" > "$out/openwrt-packages-$feed.tar.gz"
# The same LVGL subset that image/build.sh and image/stage-packages.sh use.
tree "$root/ui/lib/lvgl" lvgl "$lvgl" src '*.h' LICENCE.txt > "$out/lvgl-$lvgl.tar.gz"
cp -- "$inventory/deneb-source.tar.gz" "$out/deneb-$deneb.tar.gz"
cp -- "$inventory/controller-notice.md" "$inventory/SOURCES.txt" "$inventory/build-info.json" "$out/"
for name in openwrt.config kernel.config build-metadata.txt sources.json packages.json notices.tar.gz; do
    cp -- "$build/$name" "$out/$name"
done
tar -xzOf "$build/notices.tar.gz" deneb/SOURCE-OFFER.txt > "$out/SOURCE-OFFER.txt"
grep -Fxq "Deneb $deneb" "$out/SOURCE-OFFER.txt" || die 'the offer names another Deneb revision'

cat > "$out/README.txt" <<EOF
Complete corresponding source of Deneb $version, the image built from Deneb
revision $deneb.
SOURCE-OFFER.txt is the offer in the image, and notices.tar.gz holds the
licences and notices the image installs under /usr/share/doc/deneb.

dl/                          every upstream archive of an installed package,
                             as the build used it (sources.json names them
                             per package, SHA256SUMS verifies them)
openwrt-$openwrt.tar.gz
                             the OpenWrt tree at the pinned revision
openwrt-packages-$feed.tar.gz
                             the OpenWrt packages feed
deneb-$deneb.tar.gz
                             Deneb's sources, package recipes, patches to
                             OpenWrt (image/patches) and the build script
                             (image/build.sh) at that revision
lvgl-$lvgl.tar.gz
                             the LVGL sources the touchscreen builds, which
                             belong in ui/lib/lvgl
openwrt.config, kernel.config
                             the resolved OpenWrt and Linux configurations
build-metadata.txt           the build profile and options
build-info.json              the version identity: version, revisions and
                             source date epoch

image/build.sh describes the build: it checks out the OpenWrt tree, applies
the Deneb patches, installs the packages feed and the Deneb recipes, takes
the upstream archives from dl/ and builds with openwrt.config. The archive
excludes the stock controller firmware: UltiMaker built it and Deneb does
not have its source. See controller-notice.md.
EOF

sums=$(cd "$out" && find . -type f -printf '%P\n' | sort | xargs -d '\n' sha256sum --)
printf '%s\n' "$sums" > "$out/SHA256SUMS"
chmod -R u=rwX,go=rX -- "$out"
mv -nT -- "$out" "$dest"
[[ ! -e $out ]]
trap - EXIT
du -sh -- "$dest"
