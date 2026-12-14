#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Consume only the local build output. Never source build metadata.
set -euo pipefail
export LC_ALL=C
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
            else error("invalid installed package") end) | sort_by(.name) |
        if length == 0 or length != (unique_by(.name)|length)
            then error("empty or duplicate installed packages")
        elif (map(.name+" - "+.version)|sort) != ($manifest|split("\n")|map(select(length>0))|sort)
            then error("installed packages disagree with manifest")
        else . end'
}
if [[ $# == 4 && $1 == --collect ]]; then
    "$2" --root "$3" --no-network --no-logfile --repositories-file /dev/null \
        query --from installed --installed --format json --fields name,version,arch,license '*' |
        project "$4"
    exit
fi
[[ $# == 2 ]] || { echo 'usage: inventory.sh BUILD_DIRECTORY NEW_DIRECTORY' >&2; exit 1; }
root=$(cd "$(dirname "$0")/.." && pwd)
parent=$(realpath -e -- "$(dirname -- "$2")")
destination="$parent/$(basename -- "$2")"
[[ ! -e $destination && ! -L $destination ]] || { echo "inventory destination exists" >&2; exit 1; }
out=$(mktemp -d -- "$parent/.inventory.XXXXXXXX")
trap 'rm -rf -- "$out"' EXIT
cd -- "$1"
field() {
    local value
    value=$(sed -n "s/^$1=//p" build-metadata.txt)
    [[ $value =~ ^[a-f0-9]{40}$ ]] || { echo "missing or invalid $1" >&2; exit 1; }
    printf '%s' "$value"
}
sha() { sha256sum < "$1" | cut -c1-64; }
set -- ./*.manifest
[[ $# == 1 && -s $1 && ! -L $1 ]]
manifest=$1
[[ -f packages.json && -s packages.json && ! -L packages.json ]]
[[ -f SHA256SUMS && ! -L SHA256SUMS ]]
# Only the build checksum covers architecture and license. Check the same
# private copy that feeds SPDX, without opening paths from the sums file.
cat packages.json > "$out/packages.json"
metadata=$(sha "$out/packages.json")
recorded=$(awk '$2 ~ /^\*?(\.\/)?packages[.]json$/ {print}' SHA256SUMS)
if [[ $recorded != "$metadata  packages.json" ]]; then
    echo 'missing, duplicate or mismatched build checksum for packages.json' >&2
    exit 1
fi
project "$manifest" < "$out/packages.json" > "$out/projected"
cmp -- "$out/packages.json" "$out/projected"
rm -- "$out/projected"
set -- ./*.bin
[[ $# == 1 && -s $1 && ! -L $1 ]]
binary=$1
commit=$(field deneb_commit)
openwrt=$(field openwrt_commit)
packages=$(field openwrt_packages_feed_commit)
lvgl=$(field lvgl_commit)
created=$(git -C "$root" show -s --format=%ct "$commit")
created=$(date -u -d "@$created" +%FT%TZ)
candidate=''
if grep -qx 'install_candidate=1' build-metadata.txt; then
    [[ -f deneb-squashfs.candidate && -s deneb-squashfs.candidate && ! -L deneb-squashfs.candidate ]]
    candidate=$(sha deneb-squashfs.candidate)
elif [[ -e deneb-squashfs.candidate || -L deneb-squashfs.candidate ]]; then
    echo "unexpected install candidate" >&2
    exit 1
fi
digest=$(sha "$binary")
manifest_digest=$(sha "$manifest")
config_digest=$(sha openwrt.config)
jq -nS --arg deneb "$commit" --arg os "$openwrt" --arg feed "$packages" --arg lvgl "$lvgl" \
    --arg metadata "$metadata" \
    --arg candidate "$candidate" --arg binary "$digest" --arg manifest "$manifest_digest" --arg config "$config_digest" \
    '{channel:"development",installable:false,rollback:"blocked",board:"ultimaker,um2-connect",
      revisions:{deneb:$deneb,openwrt:$os,packages:$feed,lvgl:$lvgl},
      sha256:{ramboot:$binary,manifest:$manifest,config:$config,packages:$metadata}} |
    if $candidate == "" then . else .sha256.install_candidate=$candidate end' > "$out/build.json"
identity=$(sha "$out/build.json")
jq -S --arg known "$known_id" --arg commit "$commit" --arg identity "$identity" \
    --arg created "$created" --arg digest "$digest" '
    def package: {filesAnalyzed:false,downloadLocation:"NOASSERTION",copyrightText:"NOASSERTION",
                  licenseDeclared:"NOASSERTION",licenseConcluded:"NOASSERTION"};
    # Preserve ambiguous multi-license labels without inventing AND/OR semantics.
    def declared:
        if . and test($known)
        then . else "NOASSERTION" end;
    (to_entries|map(package + {name:.value.name, versionInfo:.value.version,
        SPDXID:("SPDXRef-Pkg-"+(.key|tostring)), comment:("APK architecture: "+.value.arch),
        licenseDeclared:(.value.license|declared),
        licenseComments:("APK license field: "+(.value.license // "unavailable"))})) as $deps |
    {spdxVersion:"SPDX-2.3", dataLicense:"CC0-1.0", SPDXID:"SPDXRef-DOCUMENT",
     name:"Deneb RAM image",documentNamespace:("https://deneb3d.dev/spdx/"+$identity),
     creationInfo:{created:$created,creators:["Tool: deneb-inventory-2"]},
     documentDescribes:["SPDXRef-Image"],
     packages:([package + {name:"Deneb",versionInfo:$commit,SPDXID:"SPDXRef-Image",
        checksums:[{algorithm:"SHA256",checksumValue:$digest}]}]+$deps),
     relationships:[$deps[]|{spdxElementId:"SPDXRef-Image",relationshipType:"CONTAINS",
                                 relatedSpdxElement:.SPDXID}]}' "$out/packages.json" > "$out/packages.spdx.json"
cat > "$out/SOURCES.txt" <<EOF2
Developer RAM build $identity
Deneb sources and license inventory https://github.com/jatmn/Deneb/tree/$commit
OpenWrt https://github.com/openwrt/openwrt/tree/$openwrt
Packages https://github.com/openwrt/packages/tree/$packages
LVGL https://github.com/lvgl/lvgl/tree/$lvgl
See COMPLIANCE.md and docs/SOURCE_PROVENANCE.md at that Deneb revision.
packages.json records installed APK declarations. Review missing and compound
labels in packages.spdx.json before relying on the inventory.
The stock controller source is incomplete upstream. See the enclosed notice.
No release or complete corresponding-source offer is available for this build.
Do not install. Recovery and rollback remain unproven.
EOF2
cp -- "$root/motion-controller/stock/README.md" "$out/controller-notice.md"
cp -R -- "$root/LICENSES" "$out/"
(cd "$out" && sha256sum -- build.json packages.json packages.spdx.json SOURCES.txt controller-notice.md LICENSES/* > SHA256SUMS)
# Publish on the same filesystem. A concurrent producer must not be
# overwritten, even if its destination was absent at the first check.
mv -nT -- "$out" "$destination"
[[ ! -e $out ]]
trap - EXIT
