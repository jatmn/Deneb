#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# Check each event separately so a source-only change always gets an inventory.
for event in push pull_request; do
    filters=$(awk -v event="$event" '
        /^  [a-z_]+:/ { selected = ($1 == event ":"); paths = 0 }
        selected && /^    paths:/ { paths = 1; next }
        paths && /^      - "/ { split($0, field, "\""); print field[2] }
    ' "$here/../.github/workflows/image.yml")
    while IFS= read -r path; do
        if [[ -d $here/../$path ]]; then
            path+="/**"
        elif [[ $path == */* ]] && grep -Fxq "${path%/*}/**" <<< "$filters"; then
            continue
        fi
        if ! grep -Fxq "$path" <<< "$filters"; then
            echo "Missing $event image workflow filter for $path" >&2
            exit 1
        fi
    done < "$here/source-paths.txt"
done
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
# CI may have one shallow commit. Give the fixture a real parent, a
# different current tree and a valid but unrelated commit with the same pins.
repo="$tmp/deneb"
original_commit=$(git -C "$here" rev-parse HEAD)
bash "$here/source-tree.sh" snapshot "$here/.." "$original_commit" | tar -xf -
# The source archive omits the Git attributes that govern its text files.
cp "$here/../.gitattributes" "$repo/"
cp "$here"/{inventory,source-tree,build,stage-packages,ram-profile,version}.sh "$repo/image/"
here="$repo/image"
export GIT_AUTHOR_NAME=Inventory GIT_AUTHOR_EMAIL=inventory@example.invalid
export GIT_COMMITTER_NAME=$GIT_AUTHOR_NAME GIT_COMMITTER_EMAIL=$GIT_AUTHOR_EMAIL
git init -q "$repo"
git -C "$repo" config core.eol lf
git -C "$repo" add -f .
lvgl="$repo/ui/lib/lvgl"
git init -q "$lvgl"
mkdir "$lvgl/src"
echo fixture > "$lvgl/src/module.c"
touch "$lvgl/lvgl.h" "$lvgl/LICENCE.txt"
git -C "$lvgl" add -f .
git -C "$lvgl" commit -qm lvgl
git -C "$repo" update-index --add --cacheinfo "160000,$(git -C "$lvgl" rev-parse HEAD),ui/lib/lvgl"
git -C "$repo" rm -q --cached image/ethernet-ram.dtsi
git -C "$repo" commit -qm before-ethernet
before_ethernet=$(git -C "$repo" rev-parse HEAD)
git -C "$repo" add -f image/ethernet-ram.dtsi
git -C "$repo" commit -qm original
commit=$(git -C "$repo" rev-parse HEAD)
unrelated=$(git -C "$repo" commit-tree 'HEAD^{tree}' -m unrelated)
[[ -z $(bash "$here/source-tree.sh" status "$repo" "$commit") ]]
# Stop the actual build just after version selection, before any fetch.
mkdir interrupted
touch interrupted/.deneb-archive-extract-unfinished
preflight() {
    if GIT_ALLOW_PROTOCOL='' DENEB_RELEASE_VERSION=$1 bash "$here/build.sh" \
        --work-dir "$tmp/interrupted" --output-dir "$tmp/output" > preflight.log 2>&1; then
        exit 1
    fi
    grep -Fxq "$2" preflight.log || { cat preflight.log >&2; exit 1; }
}
tag_error="version: expected refs/tags/v1.2.3 at $commit"
git -C "$repo" branch v1.2.3
preflight 1.2.3 "$tag_error"
git -C "$repo" -c tag.gpgSign=false tag v1.2.3 "$unrelated"
preflight 1.2.3 "$tag_error"
git -C "$repo" -c tag.gpgSign=false tag -fa -m rehearsal v1.2.3 "$commit"
preflight 1.2.3 '==> Deneb version 1.2.3'
preflight '' "==> Deneb version 0.0.0-test+${commit:0:12}"
# Exercise local preflight and direct staging with a real submodule worktree.
mkdir local-work local-work/package
touch local-work/rules.mk
reject_local() {
    for arg in --check-local local-work; do
        if bash "$here/stage-packages.sh" "$arg" >local.log 2>&1; then
            echo "Unexpectedly accepted $1" >&2
            exit 1
        fi
        grep -Fq "$1" local.log
    done
}
echo local > "$repo/printsvc/new file.c"
reject_local 'printsvc/new file.c'
git -C "$repo" add -f 'printsvc/new file.c'
echo edit >> "$repo/printsvc/new file.c"
recipe=image/packages/deneb-fixture/Makefile
mkdir "$repo/image/packages/deneb-fixture"
echo local > "$repo/$recipe"
reject_local "$recipe"
git -C "$repo" add -f "$recipe"
echo edit >> "$repo/$recipe"
echo changed >> "$lvgl/src/module.c"
reject_local 'clean ui/lib/lvgl'
git -C "$lvgl" add src/module.c
reject_local 'clean ui/lib/lvgl'
git -C "$lvgl" restore --source=HEAD --staged --worktree src/module.c
touch "$lvgl/src/extra.c"
reject_local 'clean ui/lib/lvgl'
rm "$lvgl/src/extra.c"
printf '%s\n' 'printsvc/ignored.o' 'image/packages/ignored.mk' >> "$repo/.git/info/exclude"
touch "$repo/printsvc/ignored.o" "$repo/image/packages/ignored.mk"
bash "$here/stage-packages.sh" --check-local
# The staged files do not keep the modes of the checkout.
chmod 664 "$repo/printsvc/new file.c"
chmod 600 "$repo/$recipe"
chmod 775 "$repo/printsvc"
bash "$here/stage-packages.sh" local-work
[[ $(stat -c %a 'local-work/deneb-src/printsvc/new file.c') == 644 ]]
[[ $(stat -c %a local-work/package/deneb/deneb-fixture/Makefile) == 644 ]]
[[ -z $(find local-work/deneb-src local-work/package/deneb ! -type l \( -perm /022 -o ! -perm -444 \) -print -quit) ]]
# A checkout with changes is always a test build.
[[ $(cat local-work/deneb-src/version) == "0.0.0-test+$(git -C "$repo" rev-parse --short=12 HEAD).dirty" ]]
cmp "$repo/printsvc/new file.c" 'local-work/deneb-src/printsvc/new file.c'
cmp "$repo/$recipe" local-work/package/deneb/deneb-fixture/Makefile
[[ ! -e local-work/package/deneb/ignored.mk ]]
[[ ! -e local-work/deneb-src/printsvc/ignored.o ]]
git -C "$repo" rm -qf 'printsvc/new file.c' "$recipe"
for file in LICENSE THIRD_PARTY_NOTICES.md COMPLIANCE.md notices/MPL-2.0.txt \
            docs/SOURCE_PROVENANCE.md motion-controller/stock/README.md \
            image/config.seed LICENSES/GPL-3.0-or-later.txt; do
    echo changed >> "$repo/$file"
    bash "$here/source-tree.sh" status "$repo" "$commit" | grep -Fx " M $file" >/dev/null
done
# A newer checkout omits a notice and a package tree from its path list.
# The old build and inventory must still include both.
sed -i -e '/^THIRD_PARTY_NOTICES.md$/d' -e '/^printsvc$/d' "$here/source-paths.txt"
# The later revision also disagrees about the stock archive. It must
# neither change the earlier inventory nor pass its own recovery check.
sed -i '/^#define STOCK_ARCHIVE_SHA256 /s/"77/"00/' "$repo/common/print/install_file.c"
git -C "$repo" commit -qam newer
bad_recovery=$(git -C "$repo" rev-parse HEAD)
[[ $(git -C "$repo" rev-parse HEAD) != "$commit" ]]
# Materialize the build side after HEAD moved. Only the build gets the HEX
# and the pinned LVGL files. Stage the packages without fetching OpenWrt.
mkdir snapshot work work/package
touch work/rules.mk
bash "$here/source-tree.sh" snapshot "$repo" "$commit" | tar -xf - -C snapshot
mkdir -p snapshot/deneb/ui/lib/lvgl
git -C "$lvgl" archive "$(git -C "$repo" rev-parse "$commit:ui/lib/lvgl")" src '*.h' LICENCE.txt |
    tar -xf - -C snapshot/deneb/ui/lib/lvgl
# The private export stages only a valid image version.
for bad in "${commit:0:12}" 1.2 01.2.3 0.0.0 "0.0.0-test+${commit:0:11}"; do
    if bash snapshot/deneb/image/stage-packages.sh work "$bad" 2>/dev/null; then exit 1; fi
done
version="0.0.0-test+${commit:0:12}"
bash snapshot/deneb/image/stage-packages.sh work "$version"
[[ $(cat work/deneb-src/version) == "$version" ]]
cmp snapshot/deneb/image/packages/deneb-ui/Makefile work/package/deneb/deneb-ui/Makefile
cmp "$lvgl/src/module.c" work/deneb-src/ui/lib/lvgl/src/module.c
cmp "$repo/motion-controller/stock/cygnus-marlin.hex" work/deneb-src/motion-controller/stock/cygnus-marlin.hex
for file in LICENSES/GPL-3.0-or-later.txt motion-controller/stock/README.md; do
    git -C "$repo" cat-file blob "$commit:$file" | cmp "work/deneb-src/$file" -
done
mkdir build
stem=openwrt-ramips-mt76x8-ultimaker_um2-connect
manifest=$stem.manifest
{
    printf 'deneb_commit=%s\n' "$commit"
    printf '%s\n' deneb_worktree_dirty=false device=ultimaker_um2-connect target_build_source=built
    printf '%s\n' stock_ram_verifier=0 avr_probe=0 avr_program=0 interactive_ram=0 ethernet_ram=0 install_candidate=0
    git -C "$here" show "$commit:image/openwrt-pin.sh" |
        sed -n -e 's/^OPENWRT_COMMIT=/openwrt_commit=/p' \
               -e 's/^OPENWRT_PACKAGES_FEED_COMMIT=/openwrt_packages_feed_commit=/p'
    printf 'deneb_version=%s\n' "$version"
    printf 'lvgl_commit=%s\n' "$(git -C "$here" rev-parse "$commit:ui/lib/lvgl")"
} > metadata
# The version identity build.sh writes, with a fixed epoch.
info() {
    git -C "$here" show "$1:image/openwrt-pin.sh" > pins
    bash "$here/version.sh" record "$2" "$1" "$(sed -n 's/^OPENWRT_TAG=//p' pins)" \
        "$(sed -n 's/^OPENWRT_COMMIT=//p' pins)" "$(sed -n 's/^OPENWRT_PACKAGES_FEED_COMMIT=//p' pins)" 1700000000
}
info "$commit" "$version" > build/build-info.json
profile() {
    local flag
    rm -f build/*.bin
    ram="$stem-initramfs-ramboot$1.bin"
    shift
    echo example > "build/$ram"
    cp metadata build/build-metadata.txt
    printf 'ramboot_image=%s\nramboot_bytes=%s\n' "$ram" "$(stat -c %s "build/$ram")" >> build/build-metadata.txt
    for flag in "$@"; do
        sed -i "s/^${flag}=0$/${flag}=1/" build/build-metadata.txt
    done
}
profile ''
printf '%s\n' 'busybox - 1.1-r1' 'libstdcpp6 - 3~git' > "build/$manifest"
printf '%s\n' CONFIG_TARGET_ramips_mt76x8_DEVICE_ultimaker_um2-connect=y \
    CONFIG_TARGET_ROOTFS_INITRAMFS=y > build/openwrt.config
cat > apk <<'APK'
#!/usr/bin/env bash
set -eu
expected=(--root installed-root --no-network --no-logfile --repositories-file /dev/null
          query --from installed --installed --format json --fields "${FIELDS:-name,version,arch,license}" '*')
[[ $# == "${#expected[@]}" ]]
for arg in "${expected[@]}"; do
    [[ $1 == "$arg" ]]
    shift
done
cat "${QUERY:-query.json}"
exit "$result"
APK
chmod +x apk
cat > query.json <<'JSON'
[
 {"name":"libstdcpp6","version":"3~git","arch":"mipsel_24kc","license":"MIT Zlib","origin":"/private/src"},
 {"name":"busybox","version":"1.1-r1","arch":"mipsel_24kc","license":"GPL-2.0-only","maintainer":"private"}
]
JSON
collect() { result="$1" bash "$here/inventory.sh" --collect ./apk installed-root "build/$manifest"; }
collect 0 > build/packages.json
cp query.json original
if collect 1 >/dev/null; then exit 1; fi
for filter in '[]' '{}' '.,.' '.[0].name="bad name"' '.[0].version="bad version"' \
              '.[1:]' '. + [.[0]]' '.[0].version="2"' '.[0].arch=null' \
              '. + [{name:"extra",version:"1",arch:"all"}]'; do
    jq "$filter" original > query.json
    if collect 0 >/dev/null 2>&1; then exit 1; fi
done
# A missing or empty license label stops the build.
for filter in 'del(.[0].license)' '.[0].license=""' '.[0].license=null'; do
    jq "$filter" original > query.json
    if collect 0 >/dev/null 2>collect.log; then exit 1; fi
    grep -Fq 'missing license for libstdcpp6' collect.log
done
cp original query.json
# Source records: recipes that answer OpenWrt's var.NAME query, upstream
# archives and the feed link, laid out as in an OpenWrt 25.12 work
# directory. The OpenWrt tree and the packages feed are Git checkouts.
mkdir -p srcwork/dl srcwork/feeds/packages srcwork/package/feeds/packages
cat > srcwork/rules.mk <<'MAKE'
.RECIPEPREFIX = >
var.%:
> @$(if $(filter undefined,$(origin $*)),echo "$* undefined" >&2,echo "$*='$($*)'")
MAKE
for archive in busybox-1.1.tar.bz2 fstools-2026.05.23~16718b6e.tar.zst gcc-3.tar.xz musl-1.2.tar.gz \
               linux-6.1.tar.xz lighttpd-1.4.tar.xz mbedtls-4.tar.bz2; do
    echo "$archive" > "srcwork/dl/$archive"
done
digest() { sha256sum < "srcwork/dl/$1" | cut -c1-64; }
recipe() {
    local dir=srcwork/$1
    shift
    mkdir -p "$dir"
    printf '%s\n' "include \$(TOPDIR)/rules.mk" "$@" > "$dir/Makefile"
}
recipe package/utils/busybox PKG_SOURCE:=busybox-1.1.tar.bz2 "PKG_HASH:=$(digest busybox-1.1.tar.bz2)"
# A git snapshot: the package scan names the full commit, the download the
# abbreviated one. The recipe pins the snapshot with its mirror hash.
recipe package/system/fstools PKG_SOURCE_PROTO:=git \
    PKG_SOURCE_VERSION:=16718b6e3c0fc7db7be6ae5848db0eae88ac8a8b \
    'PKG_SOURCE:=fstools-2026.05.23~16718b6e.tar.zst' \
    "PKG_MIRROR_HASH:=$(digest 'fstools-2026.05.23~16718b6e.tar.zst')"
recipe package/kernel/linux LINUX_SOURCE:=linux-6.1.tar.xz "LINUX_KERNEL_HASH:=$(digest linux-6.1.tar.xz)"
recipe package/base-files LINUX_SOURCE:=linux-6.1.tar.xz "LINUX_KERNEL_HASH:=$(digest linux-6.1.tar.xz)"
recipe package/libs/toolchain
recipe toolchain/musl PKG_SOURCE:=musl-1.2.tar.gz "PKG_HASH:=$(digest musl-1.2.tar.gz)"
recipe toolchain/gcc/final PKG_SOURCE:=gcc-3.tar.xz "PKG_HASH:=$(digest gcc-3.tar.xz)"
recipe target/linux/generic
recipe package/deneb/deneb-ui
recipe package/deneb/deneb-controller-firmware
recipe package/deneb/deneb-dfsvc PKG_SOURCE:=mbedtls-4.tar.bz2 "PKG_HASH:=$(digest mbedtls-4.tar.bz2)"
recipe feeds/packages/net/lighttpd PKG_SOURCE:=lighttpd-1.4.tar.xz "PKG_HASH:=$(digest lighttpd-1.4.tar.xz)"
ln -s ../../../feeds/packages/net/lighttpd srcwork/package/feeds/packages/lighttpd
printf '%s\n' /dl/ /feeds/ /package/feeds/ /package/deneb/ > srcwork/.gitignore
for checkout in srcwork srcwork/feeds/packages; do
    git init -q "$checkout"
    git -C "$checkout" add -A
    git -C "$checkout" commit -qm pinned
done
# Deneb patches the kernel tree and edits the lighttpd recipe in place.
echo device > srcwork/target/linux/generic/added.dts
echo '# changed' >> srcwork/feeds/packages/net/lighttpd/Makefile
sources_for() { result=0 FIELDS=name,origin QUERY="$1" bash "$here/inventory.sh" --sources ./apk installed-root "$PWD/srcwork" "$2"; }
cat > all-query.json <<'JSON'
[
 {"name":"lighttpd","origin":"feeds/packages/feeds/packages/net/lighttpd"},
 {"name":"busybox","origin":"feeds/base/utils/busybox"},
 {"name":"base-files","origin":"feeds/base/base-files"},
 {"name":"deneb-controller-firmware","origin":"feeds/base/deneb/deneb-controller-firmware"},
 {"name":"deneb-dfsvc","origin":"feeds/base/deneb/deneb-dfsvc"},
 {"name":"deneb-ui","origin":"feeds/base/deneb/deneb-ui"},
 {"name":"fstools","origin":"feeds/base/system/fstools"},
 {"name":"kernel","origin":"feeds/base/kernel/linux"},
 {"name":"kmod-x","origin":"feeds/base/kernel/linux"},
 {"name":"libc","origin":"feeds/base/libs/toolchain"},
 {"name":"libstdcpp6","origin":"feeds/base/libs/toolchain"}
]
JSON
jq -S '[.[] | {name, version:"1-r1", arch:"mipsel_24kc", license:"MIT"}] | sort_by(.name)' \
    all-query.json > all-packages.json
sources_for all-query.json all-packages.json > all-sources.json
jq -e --arg busybox "$(digest busybox-1.1.tar.bz2)" --arg linux "$(digest linux-6.1.tar.xz)" \
      --arg musl "$(digest musl-1.2.tar.gz)" --arg gcc "$(digest gcc-3.tar.xz)" \
      --arg fstools "$(digest 'fstools-2026.05.23~16718b6e.tar.zst')" \
      --arg lighttpd "$(digest lighttpd-1.4.tar.xz)" --arg mbedtls "$(digest mbedtls-4.tar.bz2)" '. == [
    {name:"base-files",recipe:"openwrt:package/base-files",archive:null,sha256:null,changed:false},
    {name:"busybox",recipe:"openwrt:package/utils/busybox",archive:"busybox-1.1.tar.bz2",sha256:$busybox,changed:false},
    {name:"deneb-controller-firmware",recipe:"deneb:image/packages/deneb-controller-firmware",
     archive:null,sha256:null,changed:false},
    {name:"deneb-dfsvc",recipe:"deneb:image/packages/deneb-dfsvc",archive:"mbedtls-4.tar.bz2",sha256:$mbedtls,changed:false},
    {name:"deneb-ui",recipe:"deneb:image/packages/deneb-ui",archive:null,sha256:null,changed:false},
    {name:"fstools",recipe:"openwrt:package/system/fstools",archive:"fstools-2026.05.23~16718b6e.tar.zst",
     sha256:$fstools,changed:false},
    {name:"kernel",recipe:"openwrt:target/linux",archive:"linux-6.1.tar.xz",sha256:$linux,changed:true},
    {name:"kmod-x",recipe:"openwrt:target/linux",archive:"linux-6.1.tar.xz",sha256:$linux,changed:true},
    {name:"libc",recipe:"openwrt:toolchain/musl",archive:"musl-1.2.tar.gz",sha256:$musl,changed:false},
    {name:"libstdcpp6",recipe:"openwrt:toolchain/gcc",archive:"gcc-3.tar.xz",sha256:$gcc,changed:false},
    {name:"lighttpd",recipe:"packages:net/lighttpd",archive:"lighttpd-1.4.tar.xz",sha256:$lighttpd,changed:true}]' \
    all-sources.json >/dev/null
reject_sources() {
    if sources_for "${3:-bad-query.json}" "${4:-all-packages.json}" >/dev/null 2>sources.log ||
       ! grep -Fq -- "$2" sources.log; then
        echo "Expected source rejection: $1, $2" >&2
        cat sources.log >&2
        exit 1
    fi
}
for case in 'del(.[1].origin)|missing origin' '.[1].origin="/private/src"|private origin' \
            '.[1].origin="feeds/base/../x"|parent origin' '.[1:]|missing package' \
            '. + [{name:"extra",origin:"feeds/base/x"}]|extra package'; do
    jq "${case%|*}" all-query.json > bad-query.json
    reject_sources "${case#*|}" 'installed origins disagree with packages.json'
done
jq '.[1].origin="feeds/other/utils/busybox"' all-query.json > bad-query.json
reject_sources 'unknown feed' 'unknown origin for busybox'
jq '.[1].origin="feeds/base/utils/absent"' all-query.json > bad-query.json
reject_sources 'absent recipe' 'no recipe for busybox'
recipe package/utils/broken "include \$(TOPDIR)/absent.mk"
jq '.[1].origin="feeds/base/utils/broken"' all-query.json > bad-query.json
reject_sources 'broken recipe' 'cannot read the recipe of busybox'
jq '.[9].name="libfoo"' all-query.json > bad-query.json
jq '(.[] | select(.name == "libc")).name = "libfoo"' all-packages.json > bad-packages.json
reject_sources 'unknown toolchain package' 'no toolchain recipe for libfoo' bad-query.json bad-packages.json
mv srcwork/dl/linux-6.1.tar.xz saved-archive
reject_sources 'missing archive' 'missing upstream archive linux-6.1.tar.xz for kernel' all-query.json
ln -s ../../saved-archive srcwork/dl/linux-6.1.tar.xz
reject_sources 'linked archive' 'missing upstream archive linux-6.1.tar.xz for kernel' all-query.json
rm srcwork/dl/linux-6.1.tar.xz
mv saved-archive srcwork/dl/linux-6.1.tar.xz
cp srcwork/dl/busybox-1.1.tar.bz2 saved-archive
echo changed > srcwork/dl/busybox-1.1.tar.bz2
reject_sources 'changed archive' 'upstream archive busybox-1.1.tar.bz2 for busybox does not match its recipe hash' all-query.json
mv saved-archive srcwork/dl/busybox-1.1.tar.bz2
cp srcwork/package/system/fstools/Makefile saved-recipe
sed -i 's/^PKG_MIRROR_HASH:=.*/PKG_MIRROR_HASH:=skip/' srcwork/package/system/fstools/Makefile
reject_sources 'unpinned snapshot' 'for fstools does not match its recipe hash' all-query.json
mv saved-recipe srcwork/package/system/fstools/Makefile
mkdir srcwork/feeds/packages/net/other
ln -sfn ../../../feeds/packages/net/other srcwork/package/feeds/packages/lighttpd
reject_sources 'moved feed link' 'feed recipe for lighttpd does not resolve' all-query.json
ln -sfn ../../../feeds/packages/net/lighttpd srcwork/package/feeds/packages/lighttpd
sources_for all-query.json all-packages.json | cmp all-sources.json -
# The build artifact records the two fixture packages.
jq '[.[] | select(.name == "busybox" or .name == "libstdcpp6")]' all-query.json > build-query.json
sources_for build-query.json build/packages.json > build/sources.json
run() { bash "$here/inventory.sh" build "$1"; }
seal_build() {
    (cd build && rm -f SHA256SUMS && sha256sum -- * > ../sums && mv ../sums SHA256SUMS)
}
reject_new() {
    if run "$1" 2>rejection.log || [[ -e $1 || -L $1 ]] || compgen -G '.inventory.*' >/dev/null; then
        echo "Expected rejection without output or staging files: $1" >&2
        exit 1
    fi
    if [[ $# == 2 ]] && ! grep -Fxq -- "$2" rejection.log; then
        echo "Wrong rejection for $1, expected: $2" >&2
        cat rejection.log >&2
        exit 1
    fi
}
reject_new no_sums
sed -i "s/^deneb_commit=.*/deneb_commit=$unrelated/" build/build-metadata.txt
seal_build
reject_new unrelated
sed -i "s/^deneb_commit=.*/deneb_commit=$commit/" build/build-metadata.txt
seal_build
cp build/SHA256SUMS original.sums
# A later helper must not silently change the archive or run on mismatch.
printf '%s\n' 'touch ../unexpected-helper' >> "$here/source-tree.sh"
git -C "$repo" commit -qam changed-helper
reject_new changed-helper
grep -Fq 'Source archive helper differs from the build revision' rejection.log
[[ ! -e unexpected-helper ]]
git -C "$repo" restore --source="$commit" image/source-tree.sh
git -C "$repo" commit -qam restored-helper
sed -i '/  packages.json$/d' build/SHA256SUMS
reject_new no_package_checksum
cat original.sums original.sums > build/SHA256SUMS
reject_new duplicate_checksum
cp original.sums build/SHA256SUMS
for file in "$ram" "$manifest" openwrt.config build-metadata.txt sources.json; do
    cp "build/$file" backup
    # Change a byte without changing the size so the hash must detect it.
    printf X | dd of="build/$file" conv=notrunc status=none
    reject_new "stale-$file" "missing, duplicate or mismatched build checksum for $file"
    rm "build/$file"
    ln -s ../backup "build/$file"
    reject_new "symlink-$file"
    rm "build/$file"
    mv backup "build/$file"
done
for rev in openwrt openwrt_packages_feed lvgl; do
    cp build/build-metadata.txt backup
    sed -i "s/^${rev}_commit=.*/${rev}_commit=$commit/" build/build-metadata.txt
    seal_build
    reject_new "wrong-$rev"
    mv backup build/build-metadata.txt
done
cp build/build-metadata.txt backup
sed -i 's/deneb_worktree_dirty=false/deneb_worktree_dirty=true/' build/build-metadata.txt
seal_build
reject_new dirty
cp backup build/build-metadata.txt
echo 'deneb_commit=' >> build/build-metadata.txt
seal_build
reject_new duplicate_revision
mv backup build/build-metadata.txt
# Source records must cover exactly the installed packages, each with a
# recipe, and name an archive only together with its digest.
cp build/sources.json saved-sources
rm build/sources.json
seal_build
reject_new no_sources 'missing sources.json'
bad_sources=0
for filter in '.[0].recipe=null' '.[0].recipe="openwrt:../x"' '.[0].recipe="other:package/x"' \
              '.[0].sha256=null' '.[0].archive=null' '.[0].sha256="00"' '.[0].archive="../x"' \
              '.[1:]' '. + [.[0]]' 'reverse' '.[0].extra=1' \
              '.[0].changed=null' '.[0].changed="yes"'; do
    jq "$filter" saved-sources > build/sources.json
    seal_build
    reject_new "sources-$((++bad_sources))"
    grep -Eq 'invalid source record|disagree with installed packages|not in projected form' rejection.log
done
jq '.[0].license=null' build/packages.json > saved-packages
mv build/packages.json saved-installed
mv saved-packages build/packages.json
seal_build
reject_new null_license
grep -Fq 'missing license for busybox' rejection.log
mv saved-installed build/packages.json
mv saved-sources build/sources.json
seal_build
# The version identity must be exactly the record build.sh writes for this
# build: its jq -cS form, the metadata version and the pinned revisions.
cp build/build-info.json saved-info
jq -cS . saved-info | cmp - saved-info
rm build/build-info.json
seal_build
reject_new no_build_info 'missing build-info.json'
bad_info=0
for filter in '.version="1.2.3"' ".commit=\"$unrelated\"" '.openwrt.tag="v1"' '.openwrt.commit=.commit' \
              '.source_date_epoch="1700000000"' '.source_date_epoch=-1' '.source_date_epoch=1.5' \
              '.release=true' '.extra=1' 'del(.source_date_epoch)'; do
    jq -cS "$filter" saved-info > build/build-info.json
    seal_build
    reject_new "info-$((++bad_info))" 'version identity disagrees with the build'
done
jq -S . saved-info > build/build-info.json
seal_build
reject_new info-spacing 'version identity disagrees with the build'
cp saved-info build/build-info.json
cp build/build-metadata.txt backup
for bad in 1.2.3 "0.0.0-test+${commit:0:12}.dirty" ''; do
    sed -i "s/^deneb_version=.*/deneb_version=$bad/" build/build-metadata.txt
    seal_build
    reject_new "metadata-version-$((++bad_info))"
    grep -Eq 'version identity disagrees|invalid deneb_version' rejection.log
done
mv backup build/build-metadata.txt
seal_build
GZIP=-1 run a
[[ ! -e a/source-tree.sh ]]
cmp build/sources.json a/sources.json
# The version identity travels with the inventory and names the image.
cmp build/build-info.json a/build-info.json
info_sum=$(sha256sum < a/build-info.json | cut -c1-64)
grep -Fxq "$info_sum  build-info.json" a/SHA256SUMS
jq -e --arg version "$version" --arg info "$info_sum" '.version == $version and .sha256.build_info == $info' \
    a/build.json >/dev/null
jq -e --arg version "$version" --arg commit "$commit" '.packages[0] | .versionInfo == $version and
    .downloadLocation == "git+https://github.com/jatmn/Deneb.git@\($commit)"' a/packages.spdx.json >/dev/null
grep -Fxq "Deneb version $version (build-info.json)" a/SOURCES.txt
developer_inventory() {
    jq -e '.channel == "development" and .installable == false and .rollback == "blocked" and
        .recovery.method == "bootloader-usb" and .recovery.proven == false and
        .recovery.stock_archive_sha256 == "774632587fc8b434f78efdde01f040483d1eb4616ddb38bcf3f216e322c939c7" and
        .recovery.stock_payload_sha256 == "064f8343140225303648b448c7c69475af84079a28fafc712a305a9717e7a2bc"' \
        "$1/build.json" >/dev/null
}
developer_inventory a
jq -e 'has("release_tag") and .release_tag == null' a/build.json >/dev/null
# A tagged version at the build revision, not the current checkout.
cp build/build-metadata.txt backup
echo 'deneb_release_tag=v1.2.3' >> build/build-metadata.txt
seal_build
reject_new tagged_test 'release tag disagrees with the build'
sed -i 's/^deneb_version=.*/deneb_version=1.2.3/' build/build-metadata.txt
info "$commit" 1.2.3 > build/build-info.json
seal_build
git -C "$repo" -c tag.gpgSign=false tag -f v1.2.3 HEAD
reject_new moved_tag "$tag_error"
git -C "$repo" -c tag.gpgSign=false tag -f v1.2.3 "$commit"
run release
developer_inventory release
jq -e '.version == "1.2.3" and .release_tag == "v1.2.3"' release/build.json >/dev/null
jq -e '.packages[0].versionInfo == "1.2.3"' release/packages.spdx.json >/dev/null
jq -e '.release == true and .version == "1.2.3"' release/build-info.json >/dev/null
grep -Fxq 'Deneb version 1.2.3 (build-info.json)' release/SOURCES.txt
sed -i 's/^deneb_release_tag=.*/deneb_release_tag=v1.2.4/' build/build-metadata.txt
seal_build
reject_new wrong_release_tag 'release tag disagrees with the build'
cp backup build/build-metadata.txt
bad_version="0.0.0-test+${bad_recovery:0:12}"
sed -i -e "s/^deneb_commit=.*/deneb_commit=$bad_recovery/" -e "s/^deneb_version=.*/deneb_version=$bad_version/" build/build-metadata.txt
info "$bad_recovery" "$bad_version" > build/build-info.json
seal_build
reject_new wrong_recovery 'stock recovery digests disagree'
mv backup build/build-metadata.txt
cp a/build-info.json build/
seal_build
[[ $(jq -r .sha256.sources a/build.json) == "$(sha256sum < a/sources.json | cut -c1-64)" ]]
grep -Fxq "$(sha256sum < a/sources.json | cut -c1-64)  sources.json" a/SHA256SUMS
pins=$(git -C "$here" show "$commit:image/openwrt-pin.sh")
openwrt_rev=$(sed -n 's/^OPENWRT_COMMIT=//p' <<< "$pins")
jq -e --arg openwrt "$openwrt_rev" --arg commit "$commit" \
      --arg busybox "$(digest busybox-1.1.tar.bz2)" --arg gcc "$(digest gcc-3.tar.xz)" '
    .packages[0].downloadLocation == "git+https://github.com/jatmn/Deneb.git@\($commit)" and
    .packages[1].downloadLocation == "git+https://github.com/openwrt/openwrt.git@\($openwrt)#package/utils/busybox" and
    .packages[1].sourceInfo == "Archive busybox-1.1.tar.bz2 SHA-256 \($busybox)" and
    .packages[2].downloadLocation == "git+https://github.com/openwrt/openwrt.git@\($openwrt)#toolchain/gcc" and
    .packages[2].sourceInfo == "Archive gcc-3.tar.xz SHA-256 \($gcc)"' a/packages.spdx.json >/dev/null
grep -Fxq "busybox 1.1-r1 | GPL-2.0-only | https://github.com/openwrt/openwrt/tree/$openwrt_rev/package/utils/busybox | Archive busybox-1.1.tar.bz2 SHA-256 $(digest busybox-1.1.tar.bz2)" a/SOURCES.txt
grep -Fxq "libstdcpp6 3~git | MIT Zlib | https://github.com/openwrt/openwrt/tree/$openwrt_rev/toolchain/gcc | Archive gcc-3.tar.xz SHA-256 $(digest gcc-3.tar.xz)" a/SOURCES.txt
# Every other locator form. Give two fixture records the fixture names.
feed_rev=$(sed -n 's/^OPENWRT_PACKAGES_FEED_COMMIT=//p' <<< "$pins")
locators() {
    jq --arg first "$1" --arg second "$2" '[.[] | select(.name == $first or .name == $second) |
        .name |= if . == $first then "busybox" else "libstdcpp6" end] | sort_by(.name)' \
        all-sources.json > build/sources.json
    seal_build
    run "$3"
}
locators deneb-ui lighttpd deneb-feed
jq -e --arg feed "$feed_rev" --arg commit "$commit" --arg lighttpd "$(digest lighttpd-1.4.tar.xz)" '
    .packages[1].downloadLocation == "git+https://github.com/jatmn/Deneb.git@\($commit)" and
    .packages[1].sourceInfo == "Deneb sources common, ui; recipe image/packages/deneb-ui" and
    .packages[2].downloadLocation == "git+https://github.com/openwrt/packages.git@\($feed)#net/lighttpd" and
    .packages[2].sourceInfo == "Archive lighttpd-1.4.tar.xz SHA-256 \($lighttpd); Deneb changes this tree, see image/patches and image/build.sh"' \
    deneb-feed/packages.spdx.json >/dev/null
grep -Fxq "busybox 1.1-r1 | GPL-2.0-only | https://github.com/jatmn/Deneb/tree/$commit | Deneb sources common, ui; recipe image/packages/deneb-ui" deneb-feed/SOURCES.txt
grep -Fxq "libstdcpp6 3~git | MIT Zlib | https://github.com/openwrt/packages/tree/$feed_rev/net/lighttpd | Archive lighttpd-1.4.tar.xz SHA-256 $(digest lighttpd-1.4.tar.xz); Deneb changes this tree, see image/patches and image/build.sh" deneb-feed/SOURCES.txt
locators deneb-controller-firmware kernel controller-kernel
jq -e --arg openwrt "$openwrt_rev" --arg commit "$commit" --arg linux "$(digest linux-6.1.tar.xz)" '
    .packages[1].downloadLocation == "git+https://github.com/jatmn/Deneb.git@\($commit)" and
    .packages[1].sourceInfo == "Deneb sources LICENSES/GPL-3.0-or-later.txt, motion-controller/stock/README.md; recipe image/packages/deneb-controller-firmware; stock controller firmware motion-controller/stock/cygnus-marlin.hex built by UltiMaker, its source is not available from Deneb, see controller-notice.md" and
    .packages[2].downloadLocation == "git+https://github.com/openwrt/openwrt.git@\($openwrt)#target/linux" and
    .packages[2].sourceInfo == "Archive linux-6.1.tar.xz SHA-256 \($linux); Deneb changes this tree, see image/patches and image/build.sh"' \
    controller-kernel/packages.spdx.json >/dev/null
grep -Fxq "busybox 1.1-r1 | GPL-2.0-only | https://github.com/jatmn/Deneb/tree/$commit | Deneb sources LICENSES/GPL-3.0-or-later.txt, motion-controller/stock/README.md; recipe image/packages/deneb-controller-firmware; stock controller firmware motion-controller/stock/cygnus-marlin.hex built by UltiMaker, its source is not available from Deneb, see controller-notice.md" controller-kernel/SOURCES.txt
locators base-files deneb-dfsvc files-dfsvc
jq -e --arg openwrt "$openwrt_rev" --arg mbedtls "$(digest mbedtls-4.tar.bz2)" '
    .packages[1].downloadLocation == "git+https://github.com/openwrt/openwrt.git@\($openwrt)#package/base-files" and
    .packages[1].sourceInfo == "Recipe files only" and
    .packages[2].sourceInfo == "Deneb sources common, dfsvc; recipe image/packages/deneb-dfsvc; Archive mbedtls-4.tar.bz2 SHA-256 \($mbedtls)"' \
    files-dfsvc/packages.spdx.json >/dev/null
# A nested path adds nothing to the directory that holds it.
jq '.[0].recipe="deneb:image/packages/deneb-avr" | .[0].archive=null | .[0].sha256=null' a/sources.json > build/sources.json
seal_build
run avr
jq -e '.packages[1].sourceInfo == "Deneb sources common/print, printsvc/src/config.h, printsvc/src/motion_firmware_verify.c; recipe image/packages/deneb-avr"' \
    avr/packages.spdx.json >/dev/null
# A Deneb package must have its recipe at the build revision.
jq '.[0].recipe="deneb:image/packages/absent"' a/sources.json > build/sources.json
seal_build
reject_new absent_recipe 'no Deneb recipe image/packages/absent at the build revision'
cp a/sources.json build/sources.json
seal_build
[[ $(jq -r .sha256.deneb_source a/build.json) == "$(sha256sum < a/deneb-source.tar.gz | cut -c1-64)" ]]
grep -Fxq "$(sha256sum < a/deneb-source.tar.gz | cut -c1-64)  deneb-source.tar.gz" a/SHA256SUMS
gzip -dc a/deneb-source.tar.gz > sources.tar
[[ $(git get-tar-commit-id < sources.tar) == "$commit" ]]
tar -tf sources.tar > members
if grep -E 'cygnus-marlin[.]hex|/ui/lib/lvgl|^deneb/(build|dist)/' members; then exit 1; fi
for file in image/build.sh image/source-paths.txt image/config.seed image/patches/001-support-disabled-services.patch \
            image/inventory.sh image/ram-profile.sh image/openwrt-pin.sh image/stage-packages.sh .gitmodules \
            common/lodepng/lodepng.c ui/CMakeLists.txt printsvc/CMakeLists.txt web/CMakeLists.txt \
            dfsvc/CMakeLists.txt assets/branding/deneb-boot-320x240.png tools/png-to-rgb565.c \
            packages/first-install/update.sh packages/first-install/install-tail.sh \
            tools/build-first-install.sh tools/check-first-install.sh \
            tools/fwtool-trailer.sh tools/prepare-image-update.sh \
            tools/sample-image-services.sh motion-controller/stock/README.md LICENSES/GPL-3.0-or-later.txt LICENSE \
            THIRD_PARTY_NOTICES.md COMPLIANCE.md notices/MPL-2.0.txt docs/SOURCE_PROVENANCE.md; do
    git -C "$here" cat-file blob "$commit:$file" > expected
    tar -xOf sources.tar "deneb/$file" | cmp expected -
done
tar -xOf sources.tar deneb/motion-controller/stock/README.md | cmp a/controller-notice.md -
tar -xOf sources.tar deneb/LICENSES/GPL-3.0-or-later.txt | cmp a/LICENSES/GPL-3.0-or-later.txt -
[[ ! -e a/build-metadata.txt && ! -L a/build-metadata.txt && ! -e a/manifest && ! -L a/manifest ]]
[[ ! -e a/openwrt.config && ! -L a/openwrt.config ]]
for field in arch license; do
    jq -S --arg field "$field" '.[0][$field] = (if $field == "arch" then "all" else "MIT" end)' \
        a/packages.json > build/packages.json
    cp original.sums build/SHA256SUMS
    reject_new "changed-$field"
    seal_build
    run "rebuilt-$field"
    [[ $(jq -r .documentNamespace a/packages.spdx.json) != "$(jq -r .documentNamespace "rebuilt-$field/packages.spdx.json")" ]]
done
jq -e '.packages[1] | .name=="busybox" and .comment=="APK architecture: all" and
       .licenseDeclared=="GPL-2.0-only" and .licenseComments=="APK license field: GPL-2.0-only"' \
    rebuilt-arch/packages.spdx.json >/dev/null
jq -e '.packages[1] | .name=="busybox" and .comment=="APK architecture: mipsel_24kc" and
       .licenseDeclared=="MIT" and .licenseComments=="APK license field: MIT"' \
    rebuilt-license/packages.spdx.json >/dev/null
cp a/packages.json build/
seal_build
ln -s absent dangling
if run dangling 2>/dev/null; then exit 1; fi
[[ -L dangling && $(readlink dangling) == absent ]]
if grep -rF 'private' a/packages*.json; then exit 1; fi
jq 'reverse' original > query.json
collect 0 > build/packages.json
echo 'total_seconds=100' >> build/build-metadata.txt
seal_build
# A host attributes file can request CRLF even when core.eol is pinned.
# Leave other text files subject to the separate core.eol check.
printf '%s\n' 'config.seed text eol=crlf' > "$tmp/host-attributes"
git -C "$repo" config core.attributesFile "$tmp/host-attributes"
git -C "$repo" config core.eol crlf
(cd build && GZIP=-9 bash "$here/inventory.sh" . ../b)
diff -r a b
# The same inputs can take different amounts of time. A real change of
# image bytes, even at the same length and with fresh checksums, matters.
cp -r build repeat
compare() { bash "$here/inventory.sh" --compare build "$1"; }
if compare ./build >comparison 2>&1; then exit 1; fi
grep -Fq 'two different build directories' comparison
sed -i 's/^total_seconds=100$/total_seconds=200/' build/build-metadata.txt
seal_build
compare repeat
# A different source epoch changes only the build-info digest in build.json.
jq -cS '.source_date_epoch += 1' repeat/build-info.json > build/build-info.json
seal_build
if compare repeat >comparison 2>&1; then exit 1; fi
grep -Eq '^[-+][[:space:]]+"build_info":' comparison
cp repeat/build-info.json build/
seal_build
printf 'changed\n' > "build/$ram"
if compare repeat >comparison 2>&1; then exit 1; fi
grep -Fq 'checksum' comparison
seal_build
if compare repeat >comparison 2>&1; then exit 1; fi
grep -Fq '"ramboot"' comparison
cp "repeat/$ram" "build/$ram"
seal_build
(cd a && sha256sum --check --quiet SHA256SUMS)
jq -e '(.relationships|length)==2 and .packages[1].name=="busybox" and
       .packages[1].licenseDeclared=="GPL-2.0-only" and .packages[1].licenseConcluded=="NOASSERTION" and
       .packages[1].licenseComments=="APK license field: GPL-2.0-only" and
       .packages[2].licenseDeclared=="NOASSERTION" and .packages[2].licenseComments=="APK license field: MIT Zlib" and
       .packages[1].comment=="APK architecture: mipsel_24kc" and
       .packages[2].comment=="APK architecture: mipsel_24kc"' a/packages.spdx.json >/dev/null
[[ $(jq -r .sha256.packages a/build.json) == "$(sha256sum < a/packages.json | cut -c1-64)" ]]
jq '.[0].license="MIT/GPL-2.0-only"' original > query.json
collect 0 > build/packages.json
seal_build
run compound
jq -e '.[1].license=="MIT/GPL-2.0-only"' compound/packages.json >/dev/null
jq -e '.packages[2].licenseDeclared=="NOASSERTION" and
       .packages[2].licenseComments=="APK license field: MIT/GPL-2.0-only"' compound/packages.spdx.json >/dev/null
for label in 'GPL-2.0+/MIT' 'BSD-3-Clause/GPL-2.0+' 'LGPL-2.1/MIT' 'LGPL-2.1-only/MIT'; do
    jq --arg label "$label" '.[0].license=$label' original > query.json
    collect 0 | jq -e --arg label "$label" '.[1].license == $label' >/dev/null
done
for label in 'a/../b' 'src/private/path' 'MIT..Zlib' 'MIT/' 'MIT//Zlib' 'Unrecognized/MIT' \
             'GPL-2.1/MIT' 'GPL-2.1-only/MIT' 'GPL-2.1-or-later/MIT'; do
    jq --arg label "$label" '.[0].license=$label' original > query.json
    collect 0 | jq -e '.[1].license == "[filtered]"' >/dev/null
done
jq '.[1].license="/private/src"' original > query.json
collect 0 > build/packages.json
seal_build
run unknown
jq -e '.[0].license == "[filtered]" and .[1].license == "MIT Zlib"' unknown/packages.json >/dev/null
jq -e '.packages[1].licenseComments == "APK license field: [filtered]"' unknown/packages.spdx.json >/dev/null
jq -e 'all(.packages[]; .licenseDeclared=="NOASSERTION")' unknown/packages.spdx.json >/dev/null
[[ $(jq -r .documentNamespace a/packages.spdx.json) != "$(jq -r .documentNamespace unknown/packages.spdx.json)" ]]
jq '.[1].version="2"' a/packages.json > build/packages.json
seal_build
reject_new stale
cp a/packages.json build/
seal_build
run stale
if run stale 2>/dev/null; then exit 1; fi
diff -r a stale
# Recompute all checksums so these failures exercise profile consistency.
reject_profile() {
    seal_build
    reject_new "$1" "$2"
}
flags_error='inconsistent RAM profile flags'
image_error='RAM image name or size disagrees with build metadata'
candidate_error='install candidate disagrees with profile or configuration'
for key in ethernet_ram avr_probe device; do
    profile ''
    if [[ $key == ethernet_ram ]]; then
        sed -i '/^ethernet_ram=/d' build/build-metadata.txt
    else
        sed -i "s/^$key=.*/$key=2/" build/build-metadata.txt
    fi
    reject_profile "invalid_$key" "missing, duplicate or invalid $key"
done
profile ''
sed -i 's/^ramboot_image=.*/ramboot_image=other.bin/' build/build-metadata.txt
reject_profile wrong_name "$image_error"
profile ''
sed -i 's/^ramboot_bytes=.*/ramboot_bytes=1/' build/build-metadata.txt
reject_profile wrong_size "$image_error"
profile ''
cp build/openwrt.config original.config
sed -i '/DEVICE_/d' build/openwrt.config
reject_profile missing_device 'missing TARGET_ramips_mt76x8_DEVICE_ultimaker_um2-connect in the resolved build configuration'
sed '/ROOTFS_INITRAMFS/d' original.config > build/openwrt.config
reject_profile missing_initramfs 'missing TARGET_ROOTFS_INITRAMFS in the resolved build configuration'
mv original.config build/openwrt.config
echo interactive_ram=0 >> build/build-metadata.txt
reject_profile duplicate_flag 'missing, duplicate or invalid interactive_ram'
profile ''
sed -i -e '/^ethernet_ram=/d' -e "s/^deneb_commit=.*/deneb_commit=$before_ethernet/" \
    -e "s/^deneb_version=.*/deneb_version=0.0.0-test+${before_ethernet:0:12}/" build/build-metadata.txt
info "$before_ethernet" "0.0.0-test+${before_ethernet:0:12}" > build/build-info.json
seal_build
run before-ethernet
cp a/build-info.json build/
for source in work-dir build-cache; do
    profile ''
    sed -i "s/^target_build_source=.*/target_build_source=$source/" build/build-metadata.txt
    seal_build
    run "$source"
    diff -r a "$source"
done
profile -stock-verifier stock_ram_verifier
seal_build
run verifier
if compare repeat >comparison 2>&1; then exit 1; fi
grep -Fq 'different RAM profiles' comparison
profile -avr-probe avr_probe
seal_build
run probe
profile -avr-program avr_program
seal_build
run program
profile -interactive-ram interactive_ram
seal_build
run interactive
profile -ethernet-ram interactive_ram ethernet_ram
seal_build
run ethernet
sed -i 's/^target_build_source=.*/target_build_source=build-cache/' build/build-metadata.txt
reject_profile cached_preview 'selected RAM profile requires a full build'
profile -avr-program avr_program avr_probe
reject_profile both_avr "$flags_error"
profile -stock-verifier stock_ram_verifier interactive_ram
reject_profile stock_interactive "$flags_error"
profile -interactive-ram interactive_ram avr_probe
reject_profile avr_interactive "$flags_error"
profile -ethernet-ram ethernet_ram
reject_profile wired_without_interactive "$flags_error"
profile -interactive-ram interactive_ram ethernet_ram
reject_profile wrong_suffix "$image_error"
profile -avr-probe
reject_profile unexpected_suffix "$image_error"
profile ''
mv "build/$manifest" build/other.manifest
reject_profile wrong_manifest 'expected one printer manifest'
mv build/other.manifest "build/$manifest"
cp "build/$ram" build/other.bin
reject_profile extra_ram 'expected one RAM image'
rm build/other.bin
echo candidate > build/deneb-squashfs.candidate
reject_profile unexpected "$candidate_error"
mv build/deneb-squashfs.candidate saved-candidate
reject_new leftover_candidate_checksum 'unexpected image, manifest or candidate checksums'
mv saved-candidate build/deneb-squashfs.candidate
profile -interactive-ram interactive_ram install_candidate
reject_profile missing_squashfs "$candidate_error"
echo CONFIG_TARGET_ROOTFS_SQUASHFS=y >> build/openwrt.config
profile '' install_candidate
reject_profile candidate_without_interactive "$flags_error"
profile -ethernet-ram interactive_ram ethernet_ram install_candidate
reject_profile wired_candidate "$flags_error"
profile -interactive-ram interactive_ram install_candidate
cp build/deneb-squashfs.candidate build/other.candidate
reject_profile extra_candidate "$candidate_error"
rm build/deneb-squashfs.candidate
reject_profile misnamed_candidate 'unexpected install candidate name'
mv build/other.candidate build/deneb-squashfs.candidate
seal_build
run candidate
[[ $(jq -r .sha256.install_candidate candidate/build.json) == "$(sha256sum < build/deneb-squashfs.candidate | cut -c1-64)" ]]
echo change >> build/deneb-squashfs.candidate
reject_new stale_candidate 'missing, duplicate or mismatched build checksum for deneb-squashfs.candidate'
rm build/deneb-squashfs.candidate
seal_build
reject_new missing "$candidate_error"
profile ''
reject_profile unexpected_squashfs "$candidate_error"
sed -i '/^CONFIG_TARGET_ROOTFS_SQUASHFS=/d' build/openwrt.config
echo changed > "build/$ram"
seal_build
run c
! cmp -s a/build.json c/build.json || exit 1
echo 'busybox - 1.2-r1' >> "build/$manifest"
seal_build
reject_new d
echo 'PASS: installed packages, required licenses, source records, license projection, pinned Deneb sources, reproducibility, profiles and content binding'
