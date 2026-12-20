#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Use only the local build output and Git objects. Never source build metadata.
set -euo pipefail
export LC_ALL=C
export GIT_NO_REPLACE_OBJECTS=1
known_id='^(MIT|Zlib|OFL-1\.1|MPL-2\.0|Apache-2\.0|BSD-[23]-Clause|ISC|0BSD|OpenSSL|L?GPL-(2\.0|3\.0)-(only|or-later)|LGPL-2\.1-(only|or-later))\z'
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
               (.recipe|contains("..")|not) and (.changed|type == "boolean") and
               ((.archive == null and .sha256 == null) or
                ((.archive|valid("^[A-Za-z0-9][A-Za-z0-9._+~-]*\\z")) and (.archive|contains("..")|not) and
                 (.sha256|valid("^[0-9a-f]{64}\\z"))))
            then {name, recipe, archive, sha256, changed}
            else error("missing or invalid source record") end) | sort_by(.name) |
        if map(.name) != ($packages[0]|map(.name))
            then error("source records disagree with installed packages") else . end'
}
# Ask OpenWrt's make for the archive each recipe fetched and its pinned
# hash, as the build evaluated them. The package scan cannot be used: it
# writes git snapshots under the full commit, while the download uses the
# abbreviated one. The kernel, C library and compiler runtime packages come
# from target/linux and toolchain/, which fetch those archives. OpenWrt 25.12
# writes feed origins as feeds/packages/feeds/packages/PATH.
sources() {
    local apk=$1 root=$2 work name origin dir tree repo path archive digest pins status changed vars
    local -A recipes=() digests=()
    work=$(realpath -e -- "$3")
    value() { sed -n "s/^$1='\\([^']*\\)'\$/\\1/p" <<< "$vars"; }
    "$apk" --root "$root" --no-network --no-logfile --repositories-file /dev/null \
        query --from installed --installed --format json --fields name,origin '*' |
        jq -r --slurpfile packages "$4" '
            if type != "array" or (map(.name)|sort) != ($packages[0]|map(.name)|sort) or
               (map(.origin|type == "string" and test("^feeds/[a-z]+/[A-Za-z0-9._+/-]+\\z") and
                    (contains("..")|not))|all|not)
            then error("installed origins disagree with packages.json") else . end |
            .[] | [.name, .origin] | @tsv' |
    while IFS=$'\t' read -r name origin; do
        case $origin in
            feeds/base/deneb/*) tree=image/packages/${origin#feeds/base/deneb/} repo=deneb
                dir=package/deneb/${origin#feeds/base/deneb/} ;;
            feeds/base/kernel/linux) tree=target/linux repo=openwrt dir=package/kernel/linux ;;
            feeds/base/libs/toolchain)
                repo=openwrt
                case $name in
                    libc|libpthread|librt) tree=toolchain/musl dir=$tree ;;
                    libgcc*|libstdcpp*|libatomic*) tree=toolchain/gcc dir=toolchain/gcc/final ;;
                    *) echo "no toolchain recipe for $name" >&2; exit 1 ;;
                esac ;;
            feeds/base/*) tree=package/${origin#feeds/base/} repo=openwrt dir=$tree ;;
            feeds/packages/*)
                tree=${origin#feeds/packages/}
                tree=${tree#feeds/packages/}
                repo=packages
                dir=package/feeds/packages/${tree##*/}
                if [[ $(realpath -e -- "$work/$dir") != "$(realpath -e -- "$work/feeds/packages/$tree")" ]]; then
                    echo "feed recipe for $name does not resolve" >&2
                    exit 1
                fi ;;
            *) echo "unknown origin for $name" >&2; exit 1 ;;
        esac
        if [[ -z ${recipes[$dir]+set} ]]; then
            [[ -f $work/$dir/Makefile ]] || { echo "no recipe for $name" >&2; exit 1; }
            vars=$(LC_ALL=C make --no-print-directory -s -C "$work/$dir" TOPDIR="$work" \
                       var.PKG_SOURCE var.PKG_HASH var.PKG_MIRROR_HASH var.LINUX_SOURCE var.LINUX_KERNEL_HASH \
                       2>/dev/null) || { echo "cannot read the recipe of $name" >&2; exit 1; }
            if [[ $dir == package/kernel/linux ]]; then
                archive=$(value LINUX_SOURCE) pins=$(value LINUX_KERNEL_HASH)
            else
                archive=$(value PKG_SOURCE) pins="$(value PKG_HASH) $(value PKG_MIRROR_HASH)"
            fi
            digest=''
            if [[ -n $archive ]]; then
                path=$work/dl/$archive
                [[ $archive != */* && -f $path && -s $path && ! -L $path ]] ||
                    { echo "missing upstream archive $archive for $name" >&2; exit 1; }
                [[ -n ${digests[$archive]+set} ]] || digests[$archive]=$(sha256sum < "$path" | cut -c1-64)
                digest=${digests[$archive]}
                # OpenWrt checked this hash when it fetched or made the archive.
                [[ " $pins " == *" $digest "* ]] ||
                    { echo "upstream archive $archive for $name does not match its recipe hash" >&2; exit 1; }
            fi
            status=''
            case $repo in
                openwrt) status=$(git -C "$work" status --porcelain --untracked-files=all -- "$tree") ;;
                packages) status=$(git -C "$work/feeds/packages" status --porcelain --untracked-files=all -- "$tree") ;;
            esac
            changed=false
            [[ -z $status ]] || changed=true
            recipes[$dir]="$archive"$'\t'"$digest"$'\t'"$changed"
        fi
        printf '%s\t%s\t%s\n' "$name" "$repo:$tree" "${recipes[$dir]}"
    done |
        jq -Rn '[inputs | split("\t") | {name:.[0], recipe:.[1],
                 archive:(.[2] | if . == "" then null else . end),
                 sha256:(.[3] | if . == "" then null else . end), changed:(.[4] == "true")}]' |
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
# Rebuild both records with the normal checks. Never trust a supplied
# inventory or compare the elapsed times in build-metadata.txt.
if [[ $# == 3 && $1 == --compare ]]; then
    [[ ! $2 -ef $3 ]] || { echo 'provide two different build directories' >&2; exit 1; }
    pair=$(mktemp -d)
    trap 'rm -rf -- "$pair"' EXIT
    bash "$0" "$2" "$pair/first" >/dev/null
    bash "$0" "$3" "$pair/second" >/dev/null
    # The candidate shares a RAM filename with the interactive profile.
    # Its presence is also encoded in the candidate digest below.
    first=$(grep '^ramboot_image=' -- "$2/build-metadata.txt")
    second=$(grep '^ramboot_image=' -- "$3/build-metadata.txt")
    [[ $first == "$second" ]] || { echo 'different RAM profiles' >&2; exit 1; }
    diff -u --label first/build.json --label second/build.json \
        "$pair/first/build.json" "$pair/second/build.json"
    echo 'Build identities and recorded image digests match.'
    exit
fi
[[ $# == 2 ]] || { echo 'usage: inventory.sh BUILD_DIRECTORY NEW_DIRECTORY | --compare FIRST_BUILD SECOND_BUILD' >&2; exit 1; }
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
for name in packages.json sources.json build-metadata.txt build-info.json openwrt.config; do
    [[ -f $name && ! -L $name ]] || { echo "missing $name" >&2; exit 1; }
    cat "$name" > "$out/$name"
done
cat "$manifest" > "$out/manifest"
checked_hash build-metadata.txt "$out/build-metadata.txt" >/dev/null
config_digest=$(checked_hash openwrt.config "$out/openwrt.config")
metadata=$(checked_hash packages.json "$out/packages.json")
sources_digest=$(checked_hash sources.json "$out/sources.json")
info_digest=$(checked_hash build-info.json "$out/build-info.json")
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
# The version identity names this build. Render it again from the trusted
# revisions and its own epoch: only the bytes build.sh writes are accepted.
version=$(field deneb_version '^[0-9A-Za-z.+-]{1,64}$')
# shellcheck source=image/version.sh
source "$root/image/version.sh"
epoch=$(jq -er '.source_date_epoch | numbers | tostring' "$out/build-info.json") || epoch=''
if ! deneb_version_record "$version" "$commit" "$(sed -n 's/^OPENWRT_TAG=//p' <<< "$pins")" "$openwrt" "$packages" \
         "$epoch" 2>/dev/null | cmp -s - "$out/build-info.json"; then
    echo 'version identity disagrees with the build' >&2
    exit 1
fi
release_tag=$(deneb_version_tag "$version" "$commit" "$root")
if [[ -n $release_tag ]] || grep -q '^deneb_release_tag=' "$out/build-metadata.txt"; then
    recorded_tag=$(field deneb_release_tag '^v[0-9.]+$')
    [[ $recorded_tag == "$release_tag" ]] || { echo 'release tag disagrees with the build' >&2; exit 1; }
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
    env -u GZIP gzip -n > "$out/deneb-source.tar.gz"
rm -- "$out/source-tree.sh"
source_digest=$(sha "$out/deneb-source.tar.gz")
# The USB classifier and the offline recovery check must name the same
# archive and payload at the build revision. Read both as data only.
classifier=$(git -C "$root" cat-file blob "$commit:common/print/install_file.c")
stock_archive=$(sed -n 's/^#define STOCK_ARCHIVE_SHA256 "\([0-9a-f]*\)"$/\1/p' <<< "$classifier")
stock_payload=$(sed -n 's/^#define STOCK_PAYLOAD_SHA256 "\([0-9a-f]*\)"$/\1/p' <<< "$classifier")
# Join the continued verify_archive call and read its two digest arguments.
recovery_pins=$(git -C "$root" cat-file blob "$commit:tools/check-stock-recovery.sh" |
    sed -z 's/\\\n/ /g' | awk '$1 == "verify_archive" {print $4, $6}')
[[ $recovery_pins == "$stock_archive $stock_payload" && $stock_archive =~ ^[0-9a-f]{64}$ &&
   $stock_payload =~ ^[0-9a-f]{64}$ ]] || { echo 'stock recovery digests disagree' >&2; exit 1; }
jq -nS --arg deneb "$commit" --arg os "$openwrt" --arg feed "$packages" --arg lvgl "$lvgl" --arg version "$version" \
    --arg tag "$release_tag" --arg stock_archive "$stock_archive" --arg stock_payload "$stock_payload" \
    --arg metadata "$metadata" --arg sources "$sources_digest" --arg source "$source_digest" \
    --arg candidate "$candidate" --arg binary "$digest" --arg manifest "$manifest_digest" --arg config "$config_digest" --arg info "$info_digest" \
    '{channel:"development",installable:false,rollback:"blocked",board:"ultimaker,um2-connect",version:$version,
      release_tag:(if $tag == "" then null else $tag end),
      recovery:{method:"bootloader-usb",proven:false,stock_archive_sha256:$stock_archive,stock_payload_sha256:$stock_payload},
      revisions:{deneb:$deneb,openwrt:$os,packages:$feed,lvgl:$lvgl},
      sha256:{ramboot:$binary,manifest:$manifest,config:$config,packages:$metadata,sources:$sources,
              deneb_source:$source,build_info:$info}} |
    if $candidate == "" then . else .sha256.install_candidate=$candidate end' > "$out/build.json"
identity=$(sha "$out/build.json")
# Each Deneb recipe at the build revision names the Deneb sources it copies
# or installs as $(TOPDIR)/deneb-src/PATH. The staged tree keeps repository
# paths, so these are paths at the Deneb revision. The build writes
# deneb-src/version and deneb-src/update-key.pub itself, from the trusted
# key input, and a path under a named directory adds nothing.
deneb_sources=$(jq -r '.[].recipe | select(startswith("deneb:")) | ltrimstr("deneb:")' "$out/sources.json" |
    sort -u | while IFS= read -r recipe; do
        if ! makefile=$(git -C "$root" cat-file blob "$commit:$recipe/Makefile" 2>/dev/null); then
            echo "no Deneb recipe $recipe at the build revision" >&2
            exit 1
        fi
        mapfile -t paths < <(grep -oE '[$][(]TOPDIR[)]/deneb-src/[A-Za-z0-9._+-]+(/[A-Za-z0-9._+-]+)*' <<< "$makefile" |
            sed 's|^[$](TOPDIR)/deneb-src/||' | grep -vxE "version|update-key[.]pub" | LC_ALL=C sort -u |
            awk '{ for (i = 1; i <= n; i++) if (index($0, kept[i] "/") == 1) next; kept[++n] = $0; print }')
        if (( ${#paths[@]} == 0 )); then
            echo "no Deneb sources named by $recipe" >&2
            exit 1
        fi
        printf '%s\n' "${paths[@]}" | jq -R --arg recipe "deneb:$recipe" '{($recipe): .}'
    done | jq -sc 'map(to_entries[]) | group_by(.key) | map({key:.[0].key, value:map(.value)}) | from_entries')
# Source locations at the recorded revisions: an SPDX VCS locator and a
# browsable tree address. A Deneb package builds from the Deneb sources at
# the build revision, so it locates that revision, not its recipe. The note
# names the archive and whether Deneb changed the OpenWrt or feed tree.
# The jq program expands its own variables.
# shellcheck disable=SC2016
locate='def locate($form):
    (.recipe | split(":")) as [$repo, $path] |
    if $repo == "deneb" then
        (if $form == "spdx" then "git+https://github.com/jatmn/Deneb.git@\($commit)"
         else "https://github.com/jatmn/Deneb/tree/\($commit)" end)
    else
        {openwrt:["openwrt/openwrt",$os], packages:["openwrt/packages",$feed]}[$repo] as [$name, $rev] |
        if $form == "spdx" then "git+https://github.com/\($name).git@\($rev)#\($path)"
        else "https://github.com/\($name)/tree/\($rev)/\($path)" end
    end;
def note:
    [if (.recipe|startswith("deneb:")) then
         ($deneb[.recipe] | map(select(endswith(".hex") | not))) as $source |
         ($deneb[.recipe] | map(select(endswith(".hex")))) as $binary |
         if $source == [] then empty else "Deneb sources \($source|join(", "))" end,
         "recipe \(.recipe|ltrimstr("deneb:"))",
         if $binary == [] then empty
         elif .recipe == "deneb:image/packages/deneb-controller-firmware" then
             "stock controller firmware \($binary|join(", ")) built by UltiMaker, its source is not available from Deneb, see controller-notice.md"
         else "prebuilt \($binary|join(", "))" end
     elif .archive then empty else "Recipe files only" end,
     if .archive then "Archive \(.archive) SHA-256 \(.sha256)" else empty end,
     if .changed then "Deneb changes this tree, see image/patches and image/build.sh" else empty end] |
    join("; ");'
jq -S --arg known "$known_id" --arg commit "$commit" --arg identity "$identity" --arg version "$version" \
    --arg os "$openwrt" --arg feed "$packages" --slurpfile sources "$out/sources.json" --argjson deneb "$deneb_sources" \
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
        sourceInfo:($source|note)})) as $deps |
    {spdxVersion:"SPDX-2.3", dataLicense:"CC0-1.0", SPDXID:"SPDXRef-DOCUMENT",
     name:"Deneb RAM image",documentNamespace:("https://deneb3d.dev/spdx/"+$identity),
     creationInfo:{created:$created,creators:["Tool: deneb-inventory-5"]},
     documentDescribes:["SPDXRef-Image"],
     packages:([package + {name:"Deneb",versionInfo:$version,SPDXID:"SPDXRef-Image",
        downloadLocation:"git+https://github.com/jatmn/Deneb.git@\($commit)",
        checksums:[{algorithm:"SHA256",checksumValue:$digest}]}]+$deps),
     relationships:[$deps[]|{spdxElementId:"SPDXRef-Image",relationshipType:"CONTAINS",
                                 relatedSpdxElement:.SPDXID}]}' "$out/packages.json" > "$out/packages.spdx.json"
cat > "$out/SOURCES.txt" <<EOF2
Developer RAM build $identity
Deneb version $version (build-info.json)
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
This is not a release. The deneb-corresponding-source artifact of the same
run holds the complete corresponding source. The image carries the offer in
/usr/share/doc/deneb/SOURCE-OFFER.txt.
Do not install. Recovery and rollback remain unproven.
The stock archive and embedded omega2.bin hashes in build.json identify
files only. Use tools/check-stock-recovery.sh from this revision offline.

Installed packages: name, version, license label, source location and notes.
An archive is the upstream archive the build used, which matched the hash
its recipe pins. The kernel locates target/linux, and the C library and
compiler runtime locate toolchain/, at the OpenWrt revision. A note says
when Deneb's image/patches or image/build.sh change that tree. Changes
outside it, such as to package/Makefile or the target base files, are not
noted per package. The archives are in the deneb-corresponding-source
artifact, not this one. Deneb packages locate the Deneb revision and list
the paths their recipes take from it. "Recipe files only" means the recipe
downloads no archive.
EOF2
jq -nr --slurpfile installed "$out/packages.json" --slurpfile sources "$out/sources.json" \
    --arg os "$openwrt" --arg feed "$packages" --arg commit "$commit" --argjson deneb "$deneb_sources" "$locate"'
    [$installed[0], $sources[0]] | transpose[] | . as [$package, $source] |
    "\($package.name) \($package.version) | \($package.license) | \($source|locate("tree")) | \($source|note)"' \
    >> "$out/SOURCES.txt"
git -C "$root" cat-file blob "$commit:motion-controller/stock/README.md" > "$out/controller-notice.md"
mkdir "$out/LICENSES"
git -C "$root" ls-tree -r --name-only "$commit" -- LICENSES | while IFS= read -r name; do
    [[ $name =~ ^LICENSES/[A-Za-z0-9.+_-]+\.txt$ ]]
    git -C "$root" cat-file blob "$commit:$name" > "$out/$name"
done
(cd "$out" && sha256sum -- build.json build-info.json deneb-source.tar.gz packages.json sources.json packages.spdx.json SOURCES.txt controller-notice.md LICENSES/* > SHA256SUMS)
# Publish on the same filesystem. A concurrent producer must not be
# overwritten, even if its destination was absent at the first check.
mv -nT -- "$out" "$destination"
[[ ! -e $out ]]
trap - EXIT
