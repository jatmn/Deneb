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
cp "$here"/{inventory,source-tree,build,stage-packages,ram-profile}.sh "$repo/image/"
here="$repo/image"
export GIT_AUTHOR_NAME=Inventory GIT_AUTHOR_EMAIL=inventory@example.invalid
export GIT_COMMITTER_NAME=$GIT_AUTHOR_NAME GIT_COMMITTER_EMAIL=$GIT_AUTHOR_EMAIL
git init -q "$repo"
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
bash "$here/stage-packages.sh" local-work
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
git -C "$repo" commit -qam newer
[[ $(git -C "$repo" rev-parse HEAD) != "$commit" ]]
# Materialize the build side after HEAD moved. Only the build gets the HEX
# and the pinned LVGL files. Stage the packages without fetching OpenWrt.
mkdir snapshot work work/package
touch work/rules.mk
bash "$here/source-tree.sh" snapshot "$repo" "$commit" | tar -xf - -C snapshot
mkdir -p snapshot/deneb/ui/lib/lvgl
git -C "$lvgl" archive "$(git -C "$repo" rev-parse "$commit:ui/lib/lvgl")" src '*.h' LICENCE.txt |
    tar -xf - -C snapshot/deneb/ui/lib/lvgl
bash snapshot/deneb/image/stage-packages.sh work "${commit:0:12}"
[[ $(cat work/deneb-src/version) == "${commit:0:12}" ]]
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
    printf 'lvgl_commit=%s\n' "$(git -C "$here" rev-parse "$commit:ui/lib/lvgl")"
} > metadata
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
          query --from installed --installed --format json --fields name,version,arch,license '*')
[[ $# == "${#expected[@]}" ]]
for arg in "${expected[@]}"; do
    [[ $1 == "$arg" ]]
    shift
done
cat query.json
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
for file in "$ram" "$manifest" openwrt.config build-metadata.txt; do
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
seal_build
run a
[[ ! -e a/source-tree.sh ]]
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
            packages/first-install/update.sh tools/build-first-install.sh tools/check-first-install.sh \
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
run b
diff -r a b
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
jq 'del(.[0].license) | .[1].license="/private/src"' original > query.json
collect 0 > build/packages.json
seal_build
run unknown
jq -e '.[0].license == "[filtered]" and .[1].license == null' unknown/packages.json >/dev/null
jq -e '.packages[1].licenseComments == "APK license field: [filtered]" and
       .packages[2].licenseComments == "APK license field: unavailable"' unknown/packages.spdx.json >/dev/null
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
sed -i -e '/^ethernet_ram=/d' -e "s/^deneb_commit=.*/deneb_commit=$before_ethernet/" build/build-metadata.txt
seal_build
run before-ethernet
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
echo 'PASS: installed packages, license projection, pinned Deneb sources, reproducibility, profiles and content binding'
