#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Consume only the local build output. Never source build metadata.
set -euo pipefail
export LC_ALL=C
[[ $# == 2 ]] || { echo 'usage: inventory.sh BUILD_DIRECTORY NEW_DIRECTORY' >&2; exit 1; }
root=$(cd "$(dirname "$0")/.." && pwd)
mkdir -- "$2"
out=$(realpath "$2")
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
    --arg candidate "$candidate" --arg binary "$digest" --arg manifest "$manifest_digest" --arg config "$config_digest" \
    '{channel:"development",installable:false,rollback:"blocked",board:"ultimaker,um2-connect",
      revisions:{deneb:$deneb,openwrt:$os,packages:$feed,lvgl:$lvgl},
      sha256:{ramboot:$binary,manifest:$manifest,config:$config}} |
    if $candidate == "" then . else .sha256.install_candidate=$candidate end' > "$out/build.json"
identity=$(sha "$out/build.json")
jq -Rsn --rawfile manifest "$manifest" --arg commit "$commit" --arg identity "$identity" \
    --arg created "$created" --arg digest "$digest" '
    def package: {filesAnalyzed:false,downloadLocation:"NOASSERTION",copyrightText:"NOASSERTION",
                  licenseDeclared:"NOASSERTION",licenseConcluded:"NOASSERTION"};
    ($manifest | split("\n") | map(select(length>0) | split(" - ") |
        if length==2 and (.[0]|test("^[A-Za-z0-9.+_-]+$")) and (.[1]|test("^\\S+$"))
        then {name:.[0], versionInfo:.[1]} else error("invalid manifest entry") end)
        | sort_by(.name)) as $entries |
    if ($entries|length)==0 or ($entries|length)!=($entries|unique_by(.name)|length)
      then error("empty or duplicate manifest") else . end |
    ($entries|to_entries|map(package + .value + {SPDXID:("SPDXRef-Pkg-"+(.key|tostring))})) as $deps |
    {spdxVersion:"SPDX-2.3", dataLicense:"CC0-1.0", SPDXID:"SPDXRef-DOCUMENT",
     name:"Deneb RAM image",documentNamespace:("https://deneb3d.dev/spdx/"+$identity),
     creationInfo:{created:$created,creators:["Tool: deneb-inventory-1"]},
     documentDescribes:["SPDXRef-Image"],
     packages:([package + {name:"Deneb",versionInfo:$commit,SPDXID:"SPDXRef-Image",
        checksums:[{algorithm:"SHA256",checksumValue:$digest}]}]+$deps),
     relationships:[$deps[]|{spdxElementId:"SPDXRef-Image",relationshipType:"CONTAINS",
                                 relatedSpdxElement:.SPDXID}]}' > "$out/packages.spdx.json"
cat > "$out/SOURCES.txt" <<EOF2
Developer RAM build $identity
Deneb sources and license inventory https://github.com/jatmn/Deneb/tree/$commit
OpenWrt https://github.com/openwrt/openwrt/tree/$openwrt
Packages https://github.com/openwrt/packages/tree/$packages
LVGL https://github.com/lvgl/lvgl/tree/$lvgl
See COMPLIANCE.md and docs/SOURCE_PROVENANCE.md at that Deneb revision.
The stock controller source is incomplete upstream. See the enclosed notice.
No release or complete corresponding-source offer is available for this build.
Do not install. Recovery and rollback remain unproven.
EOF2
cp -- "$root/motion-controller/stock/README.md" "$out/controller-notice.md"
cp -R -- "$root/LICENSES" "$out/"
(cd "$out" && sha256sum -- build.json packages.spdx.json SOURCES.txt controller-notice.md LICENSES/* > SHA256SUMS)
