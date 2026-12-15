#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Use only the local build output and Git objects. Never source build metadata.
set -euo pipefail
export LC_ALL=C
export GIT_NO_REPLACE_OBJECTS=1
known_id='^(MIT|Zlib|MPL-2\.0|Apache-2\.0|BSD-[23]-Clause|ISC|0BSD|OpenSSL|L?GPL-(2\.0|3\.0)-(only|or-later)|LGPL-2\.1-(only|or-later))\z'
# Use the same projection on collection and when consuming the artifact.
# The APK database can also contain local paths and maintainer addresses.
project() {
    jq -seS --arg known "$known_id" --rawfile manifest "$1" '
        def valid($pattern): type == "string" and test($pattern);
        # Match older GPL spellings against the same list for slash filtering
        # only. Keep the original text and never infer a declaration from it.
        def known_term:
            gsub("^ +| +$"; "") |
            test($known) or
            (test("^L?GPL-[0-9.]+\\+?\\z") and
             (rtrimstr("+") + "-only" | test($known)));
        def clean_label:
            if . == null or . == "" then null
            elif valid("^[A-Za-z0-9(][A-Za-z0-9.+_()/ -]{0,255}\\z") and
               (contains("..") | not) and
               ((contains("/") | not) or all(split("/")[]; known_term))
            then . else "[filtered]" end;
        if length != 1 or (.[0]|type) != "array" then error("invalid APK query") else .[0] end |
        map(if (.name|valid("^[A-Za-z0-9.+_-]+\\z")) and
               (.version|valid("^[A-Za-z0-9.+_~-]+\\z")) and
               (.arch|valid("^[A-Za-z0-9._-]+\\z"))
            then {name, version, arch, license:(.license | clean_label)}
            else error("invalid installed package") end) |
        map(if .license == null then error("missing license for " + .name) else . end) |
        sort_by(.name) |
        if length == 0 or length != (unique_by(.name)|length)
            then error("empty or duplicate installed packages")
        elif (map(.name+" - "+.version)|sort) != ($manifest|split("\n")|map(select(length>0))|sort)
            then error("installed packages disagree with manifest")
        else . end'
}
# Every installed package needs its recipe. An upstream archive needs its
# digest. Names must match the projected packages.json exactly.
project_sources() {
    jq -seS --slurpfile packages "$1" '
        def valid($pattern): type == "string" and test($pattern);
        if length != 1 or (.[0]|type) != "array" then error("invalid source records") else .[0] end |
        map(if (.name|valid("^[A-Za-z0-9.+_-]+\\z")) and
               (.recipe|valid("^(openwrt|packages|deneb):[A-Za-z0-9._+-]+(/[A-Za-z0-9._+-]+)*\\z")) and
               (.recipe|contains("..")|not) and
               ((.archive == null and .sha256 == null) or
                ((.archive|valid("^[A-Za-z0-9][A-Za-z0-9._+~-]*\\z")) and (.archive|contains("..")|not) and
                 (.sha256|valid("^[0-9a-f]{64}\\z"))))
            then {name, recipe, archive, sha256}
            else error("missing or invalid source record") end) | sort_by(.name) |
        if map(.name) != ($packages[0]|map(.name))
            then error("source records disagree with installed packages") else . end'
}
# OpenWrt 25.12 writes feed origins as feeds/packages/feeds/packages/PATH.
# Its package scan names the archive of each recipe. The kernel, C library
# and compiler runtime recipes name none: OpenWrt fetches those archives for
# target/linux and toolchain/ under the names used below.
sources() {
    local apk=$1 root=$2 work=$3 name origin version recipe dir rest archive digest
    local -A archives=() digests=()
    [[ -f $work/tmp/.packageinfo && ! -L $work/tmp/.packageinfo ]] ||
        { echo 'missing OpenWrt package scan' >&2; return 1; }
    while IFS=$'\t' read -r dir archive; do
        if [[ -n ${archives[$dir]+set} && ${archives[$dir]} != "$archive" ]]; then
            echo "conflicting archives for $dir" >&2
            return 1
        fi
        archives[$dir]=$archive
    done < <(awk '
        text { if ($0 == "@@") text = 0; next }
        /^(Description|Config):/ { text = 1; next }
        /^Source-Makefile: / { dir = $2; sub(/\/Makefile$/, "", dir); package = 0; next }
        /^Package: / { package = 1; next }
        package && /^Source:/ {
            value = $0; sub(/^Source: */, "", value); sub(/ +$/, "", value)
            print dir "\t" value; package = 0
        }' "$work/tmp/.packageinfo")
    "$apk" --root "$root" --no-network --no-logfile --repositories-file /dev/null \
        query --from installed --installed --format json --fields name,origin '*' |
        jq -r --slurpfile packages "$4" '
            ($packages[0] | map({(.name): .version}) | add) as $versions |
            if type != "array" or (map(.name)|sort) != ($versions|keys) or
               (map(.origin|type == "string" and test("^feeds/[a-z]+/[A-Za-z0-9._+/-]+\\z") and
                    (contains("..")|not))|all|not)
            then error("installed origins disagree with packages.json") else . end |
            .[] | [.name, .origin, $versions[.name]] | @tsv' |
    while IFS=$'\t' read -r name origin version; do
        case $origin in
            feeds/base/deneb/*) recipe=deneb:image/packages/${origin#feeds/base/deneb/}
                dir=package/deneb/${origin#feeds/base/deneb/} ;;
            feeds/base/*) recipe=openwrt:package/${origin#feeds/base/}
                dir=package/${origin#feeds/base/} ;;
            feeds/packages/*)
                rest=${origin#feeds/packages/}
                rest=${rest#feeds/packages/}
                recipe=packages:$rest
                dir=package/feeds/packages/${rest##*/}
                if [[ $(realpath -e -- "$work/$dir") != "$(realpath -e -- "$work/feeds/packages/$rest")" ]]; then
                    echo "feed recipe for $name does not resolve" >&2
                    exit 1
                fi ;;
            *) echo "unknown origin for $name" >&2; exit 1 ;;
        esac
        [[ -n ${archives[$dir]+set} ]] || { echo "no scanned recipe for $name" >&2; exit 1; }
        archive=${archives[$dir]}
        version=${version%-r*}
        version=${version%%~*}
        if [[ -z $archive && $dir == package/kernel/linux ]]; then
            archive=linux-$version.tar.xz
        elif [[ -z $archive && $dir == package/libs/toolchain ]]; then
            case $name in
                libc|libpthread|librt) archive=musl-$version.tar.gz ;;
                libgcc*|libstdcpp*|libatomic*) archive=gcc-$version.tar.xz ;;
                *) echo "no toolchain archive rule for $name" >&2; exit 1 ;;
            esac
        fi
        digest=''
        if [[ -n $archive ]]; then
            if [[ -z ${digests[$archive]+set} ]]; then
                [[ $archive != */* && -f $work/dl/$archive && -s $work/dl/$archive && ! -L $work/dl/$archive ]] ||
                    { echo "missing upstream archive $archive for $name" >&2; exit 1; }
                digests[$archive]=$(sha256sum < "$work/dl/$archive" | cut -c1-64)
            fi
            digest=${digests[$archive]}
        fi
        printf '%s\t%s\t%s\t%s\n' "$name" "$recipe" "$archive" "$digest"
    done |
        jq -Rn '[inputs | split("\t") | {name:.[0], recipe:.[1],
                 archive:(.[2] | if . == "" then null else . end),
                 sha256:(.[3] | if . == "" then null else . end)}]' |
        project_sources "$4"
}
if [[ $# == 4 && $1 == --collect ]]; then
    "$2" --root "$3" --no-network --no-logfile --repositories-file /dev/null \
        query --from installed --installed --format json --fields name,version,arch,license '*' |
        project "$4"
    exit
fi
if [[ $# == 5 && $1 == --sources ]]; then
    sources "$2" "$3" "$4" "$5"
    exit
fi
[[ $# == 2 ]] || { echo 'usage: inventory.sh BUILD_DIRECTORY NEW_DIRECTORY' >&2; exit 1; }
export GIT_NO_REPLACE_OBJECTS=1
root=$(cd "$(dirname "$0")/.." && pwd)
parent=$(realpath -e -- "$(dirname -- "$2")")
destination="$parent/$(basename -- "$2")"
[[ ! -e $destination && ! -L $destination ]] || { echo "inventory destination exists" >&2; exit 1; }
out=$(mktemp -d -- "$parent/.inventory.XXXXXXXX")
trap 'rm -rf -- "$out"' EXIT
cd -- "$1"
field() {
    local -a values
    local revision='^[a-f0-9]{40}$'
    mapfile -t values < <(sed -n "s/^$1=//p" "$out/build-metadata.txt")
    [[ ${#values[@]} == 1 && ${values[0]} =~ ${2:-$revision} ]] ||
        { echo "missing, duplicate or invalid $1" >&2; exit 1; }
    printf '%s' "${values[0]}"
}
sha() { sha256sum < "$1" | cut -c1-64; }
# Read only known names. Never open a path supplied by SHA256SUMS.
checked_hash() {
    local name=${1#./} file=${2:-$1} digest recorded
    [[ $name =~ ^[a-zA-Z0-9._+-]+$ && -f $file && -s $file && ! -L $file ]] || exit 1
    digest=$(sha "$file") || exit 1
    recorded=$(awk -v name="$name" '{f=$2; sub(/^\*?(\.\/)?/, "", f); if (f == name) print}' SHA256SUMS) || exit 1
    if [[ $recorded != "$digest  $name" ]]; then
        echo "missing, duplicate or mismatched build checksum for $name" >&2
        exit 1
    fi
    printf '%s' "$digest"
}
[[ -f SHA256SUMS && ! -L SHA256SUMS ]]
shopt -s nullglob dotglob
set -- ./*.manifest
[[ $# == 1 && $1 == *ultimaker_um2-connect*.manifest && -f $1 && ! -L $1 ]] ||
    { echo 'expected one printer manifest' >&2; exit 1; }
manifest=$1
for name in packages.json sources.json build-metadata.txt openwrt.config; do
    [[ -f $name && ! -L $name ]] || { echo "missing $name" >&2; exit 1; }
    cat "$name" > "$out/$name"
done
cat "$manifest" > "$out/manifest"
checked_hash build-metadata.txt "$out/build-metadata.txt" >/dev/null
config_digest=$(checked_hash openwrt.config "$out/openwrt.config")
metadata=$(checked_hash packages.json "$out/packages.json")
sources_digest=$(checked_hash sources.json "$out/sources.json")
manifest_digest=$(checked_hash "$manifest" "$out/manifest")
project "$out/manifest" < "$out/packages.json" > "$out/projected"
cmp -- "$out/packages.json" "$out/projected"
project_sources "$out/packages.json" < "$out/sources.json" > "$out/projected"
cmp -s -- "$out/sources.json" "$out/projected" || { echo 'source records are not in projected form' >&2; exit 1; }
rm -- "$out/projected" "$out/manifest"
set -- ./*.bin
[[ $# == 1 && -f $1 && -s $1 && ! -L $1 ]] ||
    { echo 'expected one RAM image' >&2; exit 1; }
binary=$1
candidates=(./*.candidate)
shopt -u dotglob nullglob
field deneb_worktree_dirty '^false$' >/dev/null
commit=$(field deneb_commit)
openwrt=$(field openwrt_commit)
packages=$(field openwrt_packages_feed_commit)
lvgl=$(field lvgl_commit)
git -C "$root" merge-base --is-ancestor "$commit" HEAD
pins=$(git -C "$root" cat-file blob "$commit:image/openwrt-pin.sh")
if [[ $(sed -n 's/^OPENWRT_COMMIT=//p' <<< "$pins") != "$openwrt" ||
      $(sed -n 's/^OPENWRT_PACKAGES_FEED_COMMIT=//p' <<< "$pins") != "$packages" ||
      $(git -C "$root" ls-tree "$commit" -- ui/lib/lvgl) != "160000 commit $lvgl"$'\t'ui/lib/lvgl ]]; then
    echo 'build revisions disagree with the Deneb source pins' >&2
    exit 1
fi
created=$(git -C "$root" show -s --format=%ct "$commit")
created=$(date -u -d "@$created" +%FT%TZ)
# Match build.sh's effective flags. The candidate shares the interactive
# RAM name, while the wired preview has its own suffix.
field device '^ultimaker_um2-connect$' >/dev/null
ram_name=$(field ramboot_image '^[a-zA-Z0-9._+-]+[.]bin$')
ram_bytes=$(field ramboot_bytes '^[1-9][0-9]*$')
target_source=$(field target_build_source '^(built|build-cache|work-dir)$')
stock=$(field stock_ram_verifier '^[01]$')
probe=$(field avr_probe '^[01]$')
program=$(field avr_program '^[01]$')
interactive=$(field interactive_ram '^[01]$')
candidate_mode=$(field install_candidate '^[01]$')
ethernet_recipe=$(git -C "$root" ls-tree "$commit" -- image/ethernet-ram.dtsi)
if [[ -n $ethernet_recipe ]]; then
    ethernet=$(field ethernet_ram '^[01]$')
else
    # Builds before the wired preview did not write this field.
    ethernet=0
    if grep -q '^ethernet_ram=' "$out/build-metadata.txt"; then exit 1; fi
fi
suffix=$(bash "$root/image/ram-profile.sh" "$stock" "$probe" "$program" \
    "$interactive" "$ethernet" "$candidate_mode")
if [[ -n $suffix && $target_source != built ]]; then
    echo 'selected RAM profile requires a full build' >&2
    exit 1
fi
if [[ $binary != "./$ram_name" || $ram_name != *ultimaker_um2-connect-initramfs-ramboot"$suffix".bin ||
      $ram_bytes != "$(stat -c %s -- "$binary")" ]]; then
    echo 'RAM image name or size disagrees with build metadata' >&2
    exit 1
fi
for option in TARGET_ramips_mt76x8_DEVICE_ultimaker_um2-connect TARGET_ROOTFS_INITRAMFS; do
    grep -Fxq "CONFIG_${option}=y" "$out/openwrt.config" ||
        { echo "missing $option in the resolved build configuration" >&2; exit 1; }
done
squashfs=$(awk '/^CONFIG_TARGET_ROOTFS_SQUASHFS=y$/ {n++} END {print n+0}' "$out/openwrt.config")
if [[ $squashfs != "$candidate_mode" || ${#candidates[@]} != "$candidate_mode" ]]; then
    echo 'install candidate disagrees with profile or configuration' >&2
    exit 1
fi
# checked_hash verifies each required entry. Also reject leftover records
# for another profile, even when its files are no longer present.
if ! awk -v mode="$candidate_mode" '
    $2 ~ /[.]bin$/ {images++}
    $2 ~ /[.]manifest$/ {manifests++}
    $2 ~ /[.]candidate$/ {candidates++}
    END {exit !(images == 1 && manifests == 1 && candidates+0 == mode)}
' SHA256SUMS; then
    echo 'unexpected image, manifest or candidate checksums' >&2
    exit 1
fi
candidate=''
if [[ $candidate_mode == 1 ]]; then
    [[ ${candidates[0]} == ./deneb-squashfs.candidate ]] ||
        { echo 'unexpected install candidate name' >&2; exit 1; }
    candidate=$(checked_hash deneb-squashfs.candidate)
fi
rm -- "$out/build-metadata.txt" "$out/openwrt.config"
digest=$(checked_hash "$binary")

# Export the tracked Deneb sources and recipe at the build revision. Gitlinks
# carry no source bytes. Keep the stock HEX out of this source archive.
# Only run the trusted checkout's helper, and only if that exact copy
# matches the build revision. Metadata must never select code to execute.
cat "$root/image/source-tree.sh" > "$out/source-tree.sh"
if ! git -C "$root" cat-file blob "$commit:image/source-tree.sh" | cmp -s - "$out/source-tree.sh"; then
    echo 'Source archive helper differs from the build revision. Use a matching checkout.' >&2
    exit 1
fi
bash "$out/source-tree.sh" archive "$root" "$commit" |
    gzip -n > "$out/deneb-source.tar.gz"
rm -- "$out/source-tree.sh"
source_digest=$(sha "$out/deneb-source.tar.gz")
jq -nS --arg deneb "$commit" --arg os "$openwrt" --arg feed "$packages" --arg lvgl "$lvgl" \
    --arg metadata "$metadata" --arg sources "$sources_digest" --arg source "$source_digest" \
    --arg candidate "$candidate" --arg binary "$digest" --arg manifest "$manifest_digest" --arg config "$config_digest" \
    '{channel:"development",installable:false,rollback:"blocked",board:"ultimaker,um2-connect",
      revisions:{deneb:$deneb,openwrt:$os,packages:$feed,lvgl:$lvgl},
      sha256:{ramboot:$binary,manifest:$manifest,config:$config,packages:$metadata,sources:$sources,
              deneb_source:$source}} |
    if $candidate == "" then . else .sha256.install_candidate=$candidate end' > "$out/build.json"
identity=$(sha "$out/build.json")
# Recipe locations at the recorded revisions: an SPDX VCS locator and a
# browsable tree address. The jq program expands its own variables.
# shellcheck disable=SC2016
locate='def locate($form):
    (.recipe | split(":")) as [$repo, $path] |
    {openwrt:["openwrt/openwrt",$os], packages:["openwrt/packages",$feed], deneb:["jatmn/Deneb",$commit]}[$repo] as [$name, $rev] |
    if $form == "spdx" then "git+https://github.com/\($name).git@\($rev)#\($path)"
    else "https://github.com/\($name)/tree/\($rev)/\($path)" end;'
jq -S --arg known "$known_id" --arg commit "$commit" --arg identity "$identity" \
    --arg os "$openwrt" --arg feed "$packages" --slurpfile sources "$out/sources.json" \
    --arg created "$created" --arg digest "$digest" "$locate"'
    def package: {filesAnalyzed:false,downloadLocation:"NOASSERTION",copyrightText:"NOASSERTION",
                  licenseDeclared:"NOASSERTION",licenseConcluded:"NOASSERTION"};
    # Preserve ambiguous multi-license labels without inventing AND/OR semantics.
    def declared:
        if . and test($known)
        then . else "NOASSERTION" end;
    (to_entries|map($sources[0][.key] as $source | package + {name:.value.name, versionInfo:.value.version,
        SPDXID:("SPDXRef-Pkg-"+(.key|tostring)), comment:("APK architecture: "+.value.arch),
        licenseDeclared:(.value.license|declared),
        licenseComments:("APK license field: "+.value.license),
        downloadLocation:($source|locate("spdx")),
        sourceInfo:(if $source.archive then "Recipe archive \($source.archive) SHA-256 \($source.sha256)"
                    else "Recipe files only" end)})) as $deps |
    {spdxVersion:"SPDX-2.3", dataLicense:"CC0-1.0", SPDXID:"SPDXRef-DOCUMENT",
     name:"Deneb RAM image",documentNamespace:("https://deneb3d.dev/spdx/"+$identity),
     creationInfo:{created:$created,creators:["Tool: deneb-inventory-4"]},
     documentDescribes:["SPDXRef-Image"],
     packages:([package + {name:"Deneb",versionInfo:$commit,SPDXID:"SPDXRef-Image",
        downloadLocation:"git+https://github.com/jatmn/Deneb.git@\($commit)",
        checksums:[{algorithm:"SHA256",checksumValue:$digest}]}]+$deps),
     relationships:[$deps[]|{spdxElementId:"SPDXRef-Image",relationshipType:"CONTAINS",
                                 relatedSpdxElement:.SPDXID}]}' "$out/packages.json" > "$out/packages.spdx.json"
cat > "$out/SOURCES.txt" <<EOF2
Developer RAM build $identity
deneb-source.tar.gz contains the Deneb application sources, image recipe,
patches and notices at the revision below. Use the matching build artifact
for openwrt.config and the build profile in build-metadata.txt.
The archive excludes LVGL, upstream package downloads and the stock HEX.
Deneb sources and license inventory https://github.com/jatmn/Deneb/tree/$commit
OpenWrt https://github.com/openwrt/openwrt/tree/$openwrt
Packages https://github.com/openwrt/packages/tree/$packages
LVGL https://github.com/lvgl/lvgl/tree/$lvgl
See COMPLIANCE.md and docs/SOURCE_PROVENANCE.md at that Deneb revision.
packages.json records installed APK declarations. Review compound and
filtered labels in packages.spdx.json before relying on the inventory.
The stock controller source is incomplete upstream. See the enclosed notice.
No release or complete corresponding-source offer is available for this build.
Do not install. Recovery and rollback remain unproven.

Installed packages: name, version, license label, recipe and the SHA-256 of
the upstream archive the build used. Deneb's image/patches and image/build.sh
change some OpenWrt recipes before the build. The kernel also uses
target/linux, and the C library and compiler runtime use toolchain/, at the
OpenWrt revision. The archives are not part of this artifact.
EOF2
jq -nr --slurpfile installed "$out/packages.json" --slurpfile sources "$out/sources.json" \
    --arg os "$openwrt" --arg feed "$packages" --arg commit "$commit" "$locate"'
    [$installed[0], $sources[0]] | transpose[] | . as [$package, $source] |
    "\($package.name) \($package.version) | \($package.license) | \($source|locate("tree")) | " +
    (if $source.archive then "\($source.archive) \($source.sha256)" else "recipe files only" end)' \
    >> "$out/SOURCES.txt"
git -C "$root" cat-file blob "$commit:motion-controller/stock/README.md" > "$out/controller-notice.md"
mkdir "$out/LICENSES"
git -C "$root" ls-tree -r --name-only "$commit" -- LICENSES | while IFS= read -r name; do
    [[ $name =~ ^LICENSES/[A-Za-z0-9.+_-]+\.txt$ ]]
    git -C "$root" cat-file blob "$commit:$name" > "$out/$name"
done
(cd "$out" && sha256sum -- build.json deneb-source.tar.gz packages.json sources.json packages.spdx.json SOURCES.txt controller-notice.md LICENSES/* > SHA256SUMS)
# Publish on the same filesystem. A concurrent producer must not be
# overwritten, even if its destination was absent at the first check.
mv -nT -- "$out" "$destination"
[[ ! -e $out ]]
trap - EXIT
