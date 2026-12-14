#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
commit=$(git -C "$here" rev-parse HEAD)
cd "$tmp"
mkdir build
for rev in deneb openwrt openwrt_packages_feed lvgl; do
    printf '%s_commit=%s\n' "$rev" "$commit"
done > build/build-metadata.txt
printf '%s\n' 'busybox - 1.1-r1' 'libstdcpp6 - 3~git' > build/test.manifest
echo example > build/test.bin
echo example > build/openwrt.config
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
collect() { result="$1" bash "$here/inventory.sh" --collect ./apk installed-root build/test.manifest; }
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
    if run "$1" 2>/dev/null || [[ -e $1 || -L $1 ]] || compgen -G '.inventory.*' >/dev/null; then
        echo "Expected rejection without output or staging files: $1" >&2
        exit 1
    fi
}
reject_new no_sums
seal_build
cp build/SHA256SUMS original.sums
sed -i '/  packages.json$/d' build/SHA256SUMS
reject_new no_package_checksum
cat original.sums original.sums > build/SHA256SUMS
reject_new duplicate_checksum
cp original.sums build/SHA256SUMS
run a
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
echo candidate > build/deneb-squashfs.candidate
seal_build
reject_new unexpected
echo 'install_candidate=1' >> build/build-metadata.txt
seal_build
run candidate
[[ $(jq -r .sha256.install_candidate candidate/build.json) == "$(sha256sum < build/deneb-squashfs.candidate | cut -c1-64)" ]]
rm build/deneb-squashfs.candidate
seal_build
reject_new missing
sed -i '/^install_candidate=/d' build/build-metadata.txt
echo x >> build/test.bin
seal_build
run c
! cmp -s a/build.json c/build.json || exit 1
echo 'busybox - 1.2-r1' >> build/test.manifest
seal_build
reject_new d
echo 'PASS: installed package reconciliation, license projection, reproducibility and content binding'
