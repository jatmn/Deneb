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
run() { bash "$here/inventory.sh" build "$1"; }
run a
echo 'total_seconds=100' >> build/build-metadata.txt
run b
diff -r a b
(cd a && sha256sum --check --quiet SHA256SUMS)
jq -e '(.relationships|length)==2 and .packages[1].name=="busybox"' a/packages.spdx.json >/dev/null
echo candidate > build/deneb-squashfs.candidate
if run unexpected 2>/dev/null; then exit 1; fi
echo 'install_candidate=1' >> build/build-metadata.txt
run candidate
[[ $(jq -r .sha256.install_candidate candidate/build.json) == "$(sha256sum < build/deneb-squashfs.candidate | cut -c1-64)" ]]
rm build/deneb-squashfs.candidate
if run missing 2>/dev/null; then exit 1; fi
sed -i '/^install_candidate=/d' build/build-metadata.txt
echo x >> build/test.bin
run c
! cmp -s a/build.json c/build.json || exit 1
echo 'busybox - 1.2-r1' >> build/test.manifest
if run d 2>/dev/null; then exit 1; fi
echo 'PASS: reproducible inventory, content binding and duplicate rejection'
