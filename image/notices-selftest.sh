#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Self-test for image/notices.sh and image/corresponding-source.sh with
# synthetic packages, archives and Git trees. Proves the notices and offer
# of a clean build, and that an unknown licence id, a missing licence text,
# a package without a copyright notice in its sources and a changed or
# missing archive each stop the build without output. Also checks that
# every Deneb licence text that image/licenses.map names exists.
#
# usage: image/notices-selftest.sh

set -euo pipefail
export LC_ALL=C

script_dir=$(cd -- "$(dirname -- "$0")" && pwd)
repo=$(cd -- "$script_dir/.." && pwd)
notices="$script_dir/notices.sh"
for tool in jq tar gzip xz git sha256sum; do
    command -v "$tool" >/dev/null || { echo "FAIL: missing host tool $tool" >&2; exit 1; }
done
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
fail() { echo "FAIL: $*" >&2; exit 1; }

revs=(1111111111111111111111111111111111111111 2222222222222222222222222222222222222222
      3333333333333333333333333333333333333333 4444444444444444444444444444444444444444)
work="$tmp/work" deneb="$tmp/deneb"
mkdir -p "$work/dl" "$deneb/image/packages/deneb-ui" "$deneb/LICENSES" "$work/deneb-src/ui/lib/lvgl" \
    "$work/package/base-files"

# Upstream archives with one top directory each.
archive() {
    local name=$1 top=$2 dir="$tmp/src/$2"
    shift 2
    mkdir -p "$dir"
    while (( $# )); do
        mkdir -p "$(dirname -- "$dir/$1")"
        printf '%s\n' "$2" > "$dir/$1"
        shift 2
    done
    case $name in
        *.tar.xz) tar -C "$tmp/src" -cJf "$work/dl/$name" "$top" ;;
        *) tar -C "$tmp/src" -czf "$work/dl/$name" "$top" ;;
    esac
}
archive linux-6.1.tar.xz linux-6.1 \
    LICENSES/preferred/GPL-2.0 $'Valid-License-Identifier: GPL-2.0\nUsage-Guide:\n  header text\nLicense-Text:\n\nGNU GENERAL PUBLIC LICENSE\nVersion 2' \
    LICENSES/deprecated/ISC $'Valid-License-Identifier: ISC\nLicense-Text:\n\nISC License' \
    Makefile 'VERSION = 6'
archive tool-1.tar.gz tool-1 \
    LICENSE $'MIT License\n\nCopyright (c) 2020 Tool Author' \
    src/a.c '/* Copyright (C) 2021 Other Person <other@example.org> */' \
    src/b.c $' * Copyright (c) 2022 Tool Author */\nint x = a ? (c) : b;' \
    src/c.c $'/* Copyright (c) 2003 Foo Authors. Licensed under the MIT license. */\n * copyright holders and contributors\n * Copyright [yyyy] [name of copyright owner]' \
    docs/LICENSE 'not a top-level licence'
archive util-2.tar.xz util-2 \
    COPYING 'The project as a whole is GPL.' \
    libuuid/COPYING 'Modified BSD License.' \
    libuuid/gen.c ' * Copyright (C) 1996 Theodore Ts'"'"'o.' \
    other/x.c '/* Copyright (C) 2000 Not Libuuid */'
archive bare-1.tar.gz bare-1 src/main.c 'int main(void) { return 0; }'
archive musl-1.tar.gz musl-1 COPYRIGHT $'musl as a whole is MIT.\nCopyright © 2005-2020 Rich Felker, et al.'
printf 'Copyright (c) 2021 LVGL Kft\n' > "$work/deneb-src/ui/lib/lvgl/LICENCE.txt"
printf 'int ui;\n' > "$work/deneb-src/ui/main.c"
# shellcheck disable=SC2016 # Make syntax, not shell expansions
printf 'define Build/Prepare\n\t$(CP) $(TOPDIR)/deneb-src/ui $(PKG_BUILD_DIR)/\n\tcat $(TOPDIR)/deneb-src/version\nendef\n' \
    > "$deneb/image/packages/deneb-ui/Makefile"
printf 'Copyright 2007 OpenWrt.org\n' > "$work/package/base-files/Makefile"
for name in MIT MPL-2.0 Zlib; do printf '%s licence text\n' "$name" > "$deneb/LICENSES/$name.txt"; done
cat > "$deneb/image/licenses.map" <<'EOF'
# Test map
licence GPL-2.0 no linux:preferred/GPL-2.0
licence GPL-2.0-only no linux:preferred/GPL-2.0
licence ISC yes linux:deprecated/ISC
licence MIT yes deneb:LICENSES/MIT.txt
licence MPL-2.0 no deneb:LICENSES/MPL-2.0.txt
licence BSD-3-Clause yes deneb:LICENSES/MIT.txt
licence Zlib no deneb:LICENSES/Zlib.txt
adds libc MIT
replaces tool-zmq MPL-2.0
paths libuuid1 libuuid
EOF
cp "$deneb/image/licenses.map" "$tmp/good.map"

digest() { sha256sum < "$work/dl/$1" | cut -c1-64; }
# name version license recipe archive
records() {
    local name version license recipe archive
    while read -r name version license recipe archive; do
        license=${license//_/ }
        if [[ $archive == - ]]; then
            jq -n --arg n "$name" --arg v "$version" --arg l "$license" --arg r "$recipe" \
                '{name:$n, version:$v, arch:"mipsel_24kc", license:$l, recipe:$r, archive:null, sha256:null, changed:false}'
        else
            jq -n --arg n "$name" --arg v "$version" --arg l "$license" --arg r "$recipe" --arg a "$archive" \
                --arg s "$(digest "$archive")" \
                '{name:$n, version:$v, arch:"mipsel_24kc", license:$l, recipe:$r, archive:$a, sha256:$s, changed:false}'
        fi
    done | jq -s 'sort_by(.name)' > "$tmp/all.json"
    jq 'map({name, version, arch, license})' "$tmp/all.json" > "$tmp/packages.json"
    jq 'map({name, recipe, archive, sha256, changed})' "$tmp/all.json" > "$tmp/sources.json"
}
packages='base-files 1-r1 GPL-2.0 openwrt:package/base-files -
deneb-ui 1-r5 MPL-2.0_MIT_Zlib deneb:image/packages/deneb-ui -
kernel 6.1-r1 GPL-2.0-only openwrt:target/linux linux-6.1.tar.xz
libc 1.2-r1 GPL-2.0 openwrt:toolchain/musl musl-1.tar.gz
libuuid1 2.41-r1 BSD-3-Clause openwrt:package/utils/util-linux util-2.tar.xz
tool 1-r1 MIT openwrt:package/utils/tool tool-1.tar.gz
tool-extra 1-r1 MIT_GPL-2.0 openwrt:package/utils/tool tool-1.tar.gz
tool-zmq 1-r1 GPL-2.0 openwrt:package/utils/tool tool-1.tar.gz'
records <<< "$packages"

run() { bash "$notices" "$tmp/packages.json" "$tmp/sources.json" "$work" "$deneb" "$1" "${revs[@]}"; }
expect_fail() {
    local label=$1 pattern=$2
    rm -rf -- "$tmp/out"
    if run "$tmp/out" > "$tmp/log" 2>&1; then fail "accepted $label"; fi
    grep -Fq -- "$pattern" "$tmp/log" || { cat "$tmp/log" >&2; fail "$label failed without: $pattern"; }
    [[ ! -e $tmp/out ]] || fail "$label left output"
    [[ -z $(find "$tmp" -maxdepth 1 -name '.notices.*') ]] || fail "$label left a partial directory"
    echo "PASS: rejects $label"
}

run "$tmp/a" > "$tmp/log" 2>&1 || { cat "$tmp/log" >&2; fail 'clean notices'; }
a="$tmp/a"
grep -Fxq 'base-files 1-r1 | GPL-2.0 | licenses/GPL-2.0.txt | -' "$a/README.txt"
grep -Fxq 'deneb-ui 1-r5 | MPL-2.0 MIT Zlib | licenses/MPL-2.0.txt, licenses/MIT.txt, licenses/Zlib.txt | notices/deneb-ui.txt' "$a/README.txt"
grep -Fxq 'libc 1.2-r1 | GPL-2.0 (also MIT) | licenses/GPL-2.0.txt, licenses/MIT.txt | notices/musl-1.txt' "$a/README.txt"
grep -Fxq 'libuuid1 2.41-r1 | BSD-3-Clause | licenses/MIT.txt | notices/util-2.libuuid1.txt' "$a/README.txt"
grep -Fxq 'tool 1-r1 | MIT | licenses/MIT.txt | notices/tool-1.txt' "$a/README.txt"
grep -Fxq 'tool-extra 1-r1 | MIT GPL-2.0 | licenses/MIT.txt, licenses/GPL-2.0.txt | notices/tool-1.txt' "$a/README.txt"
grep -Fxq 'tool-zmq 1-r1 | GPL-2.0 (read as MPL-2.0) | licenses/MPL-2.0.txt | -' "$a/README.txt"
[[ $(grep -c ' | ' "$a/README.txt") == 9 ]] || fail 'unexpected index lines'
echo 'PASS: index lists each package with its texts and notices'
[[ $(cat "$a/licenses/GPL-2.0.txt") == $'GNU GENERAL PUBLIC LICENSE\nVersion 2' ]] || fail 'Linux header kept'
cmp -s "$a/licenses/MIT.txt" "$deneb/LICENSES/MIT.txt" || fail 'changed Deneb text'
[[ $(find "$a/licenses" -type f | wc -l) == 4 ]] || fail 'licence texts are not distinct'
echo 'PASS: distinct licence texts without the Linux metadata header'
grep -Fxq '==> tool-1/LICENSE <==' "$a/notices/tool-1.txt"
if grep -Fq 'docs/LICENSE' "$a/notices/tool-1.txt"; then fail 'nested licence file taken'; fi
grep -Fxq 'Copyright (C) 2021 Other Person <other@example.org>' "$a/notices/tool-1.txt"
grep -Fxq 'Copyright (c) 2022 Tool Author' "$a/notices/tool-1.txt"
grep -Fxq 'Copyright (c) 2003 Foo Authors. Licensed under the MIT license.' "$a/notices/tool-1.txt"
if grep -Eiq '^copyright (holders|\[yyyy\])' "$a/notices/tool-1.txt"; then fail 'licence boilerplate taken as a copyright line'; fi
if grep -Fq '(c) : b' "$a/notices/tool-1.txt"; then fail 'code taken as a copyright line'; fi
grep -Fxq '==> libuuid/COPYING <==' "$a/notices/util-2.libuuid1.txt"
grep -Fxq "Copyright (C) 1996 Theodore Ts'o." "$a/notices/util-2.libuuid1.txt"
if grep -Fq 'Not Libuuid' "$a/notices/util-2.libuuid1.txt"; then fail 'paths entry ignored'; fi
grep -Fxq '==> ui/lib/lvgl/LICENCE.txt <==' "$a/notices/deneb-ui.txt"
grep -Fxq 'Copyright © 2005-2020 Rich Felker, et al.' "$a/notices/musl-1.txt"
[[ $(find "$a/notices" -type f | wc -l) == 4 ]] || fail 'unexpected notices'
echo 'PASS: notices from top-level licence files, named paths and copyright lines'
grep -Fxq "$(digest tool-1.tar.gz)  tool-1.tar.gz  tool, tool-extra, tool-zmq" "$a/SOURCE-OFFER.txt"
grep -Fxq "$(digest linux-6.1.tar.xz)  linux-6.1.tar.xz  kernel" "$a/SOURCE-OFFER.txt"
grep -Fxq 'deneb-ui  deneb:image/packages/deneb-ui' "$a/SOURCE-OFFER.txt"
grep -Fxq "Deneb ${revs[0]}" "$a/SOURCE-OFFER.txt"
grep -Fq 'deneb-corresponding-source artifact' "$a/SOURCE-OFFER.txt"
grep -Fxq '/usr/share/deneb/motion-controller/stock/README.md.' "$a/SOURCE-OFFER.txt"
grep -Fxq 'base-files kernel libc tool-extra' "$a/SOURCE-OFFER.txt" ||
    fail 'offer does not name exactly the GPL packages'
echo 'PASS: offer names the revisions, archives and the controller exception'
sed -n 's|^<li><a href="\(.*\)">\1</a>$|\1|p' "$a/index.html" > "$tmp/linked"
(cd "$a" && find . -type f ! -name index.html | sed 's|^\./||' | sort) | diff - "$tmp/linked" ||
    fail 'the index does not link each file once'
[[ $(wc -l < "$tmp/linked") == 10 ]] || fail 'unexpected number of linked files'
echo 'PASS: the index page links each file'
run "$tmp/b" > /dev/null 2>&1
diff -r "$a" "$tmp/b" || fail 'output is not reproducible'
echo 'PASS: reproducible output'

rm -rf -- "$tmp/out"
mkdir "$tmp/out"
if run "$tmp/out" > "$tmp/log" 2>&1 || ! grep -Fq 'destination exists' "$tmp/log"; then fail 'overwrote output'; fi
rmdir "$tmp/out"
echo 'PASS: refuses an existing destination'

records <<< "$packages"$'\nodd 1-r1 Foo-1.0 openwrt:package/odd -'
expect_fail 'an unknown licence id' "unknown licence id 'Foo-1.0' for odd"
records <<< "$packages"$'\nodd 1-r1 [filtered] openwrt:package/odd -'
expect_fail 'a filtered licence label' "unknown licence id '[filtered]' for odd"
records <<< "$packages"

echo 'licence Apache-2.0 yes deneb:LICENSES/Apache-2.0.txt' >> "$deneb/image/licenses.map"
records <<< "$packages"$'\nodd 1-r1 Apache-2.0 openwrt:package/odd -'
expect_fail 'a missing licence text' 'no licence text deneb:LICENSES/Apache-2.0.txt for Apache-2.0'
: > "$deneb/LICENSES/Apache-2.0.txt"
expect_fail 'an empty licence text' 'no licence text deneb:LICENSES/Apache-2.0.txt for Apache-2.0'
cp "$tmp/good.map" "$deneb/image/licenses.map"
echo 'licence X11 yes linux:deprecated/X11' >> "$deneb/image/licenses.map"
records <<< "$packages"$'\nodd 1-r1 X11 openwrt:package/odd -'
expect_fail 'a missing Linux licence text' 'no licence text linux:deprecated/X11 for X11'
cp "$tmp/good.map" "$deneb/image/licenses.map"

records <<< "$packages"$'\nbare 1-r1 ISC openwrt:package/bare bare-1.tar.gz'
expect_fail 'a notice licence without a copyright line' 'no copyright notice in the source of upstream archive bare-1.tar.gz'
records <<< "$packages"$'\nodd 1-r1 MIT openwrt:package/odd -'
expect_fail 'a recipe without a notice' 'missing recipe openwrt:package/odd for odd'
mkdir -p "$work/package/odd"
echo 'PKG_NAME:=odd' > "$work/package/odd/Makefile"
expect_fail 'a recipe without a copyright line' 'no copyright notice in the source of recipe openwrt:package/odd'
records <<< "$packages"$'\nodd 1-r1 MIT deneb:image/packages/deneb-odd -'
expect_fail 'a missing Deneb recipe' 'no Deneb recipe image/packages/deneb-odd'
echo 'paths libuuid1 libmount' >> "$deneb/image/licenses.map"
records <<< "$packages"
expect_fail 'a missing notice path' 'missing libmount in util-2.tar.xz for libuuid1'
cp "$tmp/good.map" "$deneb/image/licenses.map"
echo 'license MIT yes deneb:LICENSES/MIT.txt' >> "$deneb/image/licenses.map"
expect_fail 'an unknown map entry' 'unknown entry in licenses.map: license'
cp "$tmp/good.map" "$deneb/image/licenses.map"

records <<< "$packages"
cp "$work/dl/tool-1.tar.gz" "$tmp/tool.saved"
printf 'x' >> "$work/dl/tool-1.tar.gz"
expect_fail 'a changed archive' 'upstream archive tool-1.tar.gz does not match its recorded SHA-256'
rm "$work/dl/tool-1.tar.gz"
expect_fail 'a missing archive' 'missing upstream archive tool-1.tar.gz'
ln -s "$tmp/tool.saved" "$work/dl/tool-1.tar.gz"
expect_fail 'a linked archive' 'missing upstream archive tool-1.tar.gz'
rm "$work/dl/tool-1.tar.gz"
cp "$tmp/tool.saved" "$work/dl/tool-1.tar.gz"
jq '(.[] | select(.name == "tool") | .name) = "other"' "$tmp/sources.json" > "$tmp/s" && mv "$tmp/s" "$tmp/sources.json"
expect_fail 'records that disagree' 'cannot read the package records'
records <<< "$packages"

# Every Deneb text in the real map exists, and the map parses: run it over
# a package that carries every word, with the Linux texts it names.
words=$(awk '$1 == "licence" {print $2}' "$script_dir/licenses.map" | paste -sd_)
mkdir -p "$tmp/real/image" "$tmp/real/LICENSES" "$tmp/real/notices"
cp "$script_dir/licenses.map" "$tmp/real/image/"
awk '$1 == "licence" {for (i = 4; i <= NF; i++) print $i}' "$script_dir/licenses.map" | sort -u |
    while IFS=: read -r source path; do
        case $source in
            deneb)
                [[ -s $repo/$path ]] || fail "licenses.map names missing $path"
                mkdir -p "$tmp/real/$(dirname -- "$path")"
                cp "$repo/$path" "$tmp/real/$path"
                ;;
            linux)
                mkdir -p "$tmp/src/linux-6.1/LICENSES/$(dirname -- "$path")"
                printf 'License-Text:\n\n%s text\n' "$path" > "$tmp/src/linux-6.1/LICENSES/$path"
                ;;
            *) fail "unknown text source $source" ;;
        esac
    done
tar -C "$tmp/src" -cJf "$work/dl/linux-6.1.tar.xz" linux-6.1
records <<< "kernel 6.1-r1 GPL-2.0-only openwrt:target/linux linux-6.1.tar.xz
tool 1-r1 $words openwrt:package/utils/tool tool-1.tar.gz"
bash "$notices" "$tmp/packages.json" "$tmp/sources.json" "$work" "$tmp/real" "$tmp/c" "${revs[@]}" > "$tmp/log" 2>&1 ||
    { cat "$tmp/log" >&2; fail 'the repository licence map'; }
cmp -s "$tmp/c/licenses/GPL-3.0-or-later.txt" "$repo/LICENSES/GPL-3.0-or-later.txt" ||
    fail 'GPL-3.0 text differs from the one the controller package installs'
echo 'PASS: the repository licence map names existing texts'

# The corresponding source of a synthetic build.
records <<< "$packages"
src="$tmp/repo"
mkdir -p "$src/image" "$tmp/inv" "$tmp/build"
cp "$script_dir/corresponding-source.sh" "$script_dir/version.sh" "$src/image/"
gitrepo() {
    git -C "$1" init -q
    git -C "$1" -c user.name=t -c user.email=t@example.invalid add -A
    git -C "$1" -c user.name=t -c user.email=t@example.invalid commit -qm fixture
    git -C "$1" rev-parse HEAD
}
mkdir -p "$src/ui/lib/lvgl/src" "$work/feeds/packages/net"
echo 'int lv;' > "$src/ui/lib/lvgl/src/lv.c"
echo '#include "src/lv.h"' > "$src/ui/lib/lvgl/lvgl.h"
echo 'MIT' > "$src/ui/lib/lvgl/LICENCE.txt"
echo 'docs' > "$src/ui/lib/lvgl/README.md"
lvgl=$(gitrepo "$src/ui/lib/lvgl")
echo 'feed' > "$work/feeds/packages/net/Makefile"
feed=$(gitrepo "$work/feeds/packages")
echo 'feeds/' > "$work/.gitignore"
openwrt=$(gitrepo "$work")
deneb_rev=5555555555555555555555555555555555555555
run "$tmp/notices" > /dev/null 2>&1
sed -i "s/^Deneb ${revs[0]}\$/Deneb $deneb_rev/" "$tmp/notices/SOURCE-OFFER.txt"
mkdir "$tmp/nt" && mv "$tmp/notices" "$tmp/nt/deneb"
tar -C "$tmp/nt" -czf "$tmp/build/notices.tar.gz" deneb
cp "$tmp/sources.json" "$tmp/packages.json" "$tmp/build/"
printf 'CONFIG_TARGET_ramips=y\n' > "$tmp/build/openwrt.config"
printf 'CONFIG_MIPS=y\n' > "$tmp/build/kernel.config"
printf 'deneb_commit=%s\n' "$deneb_rev" > "$tmp/build/build-metadata.txt"
echo image > "$tmp/build/image.bin"
(cd "$tmp/build" && sha256sum -- * > SHA256SUMS)
cp "$tmp/sources.json" "$tmp/inv/"
echo deneb > "$tmp/inv/deneb-source.tar.gz"
echo notice > "$tmp/inv/controller-notice.md"
echo sources > "$tmp/inv/SOURCES.txt"
bash "$script_dir/version.sh" record 1.2.3 "$deneb_rev" v25.12.6 "$openwrt" "$feed" 1700000000 > "$tmp/inv/build-info.json"
jq -n --arg d "$deneb_rev" --arg o "$openwrt" --arg f "$feed" --arg l "$lvgl" \
    --arg i "$(sha256sum < "$tmp/inv/build-info.json" | cut -c1-64)" \
    --arg c "$(sha256sum < "$tmp/build/openwrt.config" | cut -c1-64)" \
    --arg s "$(sha256sum < "$tmp/build/sources.json" | cut -c1-64)" \
    '{revisions:{deneb:$d, openwrt:$o, packages:$f, lvgl:$l}, sha256:{config:$c, sources:$s, build_info:$i}}' > "$tmp/inv/build.json"
(cd "$tmp/inv" && sha256sum -- * > SHA256SUMS)
cs() { bash "$src/image/corresponding-source.sh" "$tmp/inv" "$tmp/build" "$work" "$1"; }
cs "$tmp/cs" > "$tmp/log" 2>&1 || { cat "$tmp/log" >&2; fail 'corresponding source'; }
(cd "$tmp/cs" && sha256sum --strict --check --quiet SHA256SUMS)
for archive in linux-6.1.tar.xz musl-1.tar.gz util-2.tar.xz tool-1.tar.gz; do
    cmp -s "$tmp/cs/dl/$archive" "$work/dl/$archive" || fail "missing archive $archive"
done
[[ $(find "$tmp/cs/dl" -type f | wc -l) == 4 ]] || fail 'unexpected archives'
# List each archive in full before searching it: grep -q stops reading at
# the first match, and tar then fails on the closed pipe under pipefail.
listing=$(tar -tzf "$tmp/cs/openwrt-$openwrt.tar.gz")
grep -Fxq openwrt/package/base-files/Makefile <<< "$listing" || fail 'OpenWrt tree missing'
listing=$(tar -tzf "$tmp/cs/openwrt-packages-$feed.tar.gz")
grep -Fxq packages/net/Makefile <<< "$listing" || fail 'packages feed missing'
listing=$(tar -tzf "$tmp/cs/lvgl-$lvgl.tar.gz")
grep -Fxq lvgl/src/lv.c <<< "$listing" || fail 'LVGL sources missing'
if grep -Fq README.md <<< "$listing"; then fail 'LVGL subset differs from the build'; fi
cmp -s "$tmp/cs/SOURCE-OFFER.txt" "$tmp/nt/deneb/SOURCE-OFFER.txt"
for name in deneb-$deneb_rev.tar.gz openwrt.config kernel.config controller-notice.md README.txt; do
    [[ -s $tmp/cs/$name ]] || fail "missing $name"
done
cmp -s "$tmp/cs/build-info.json" "$tmp/inv/build-info.json" || fail 'missing version identity'
grep -Fxq "Complete corresponding source of Deneb 1.2.3, the image built from Deneb" "$tmp/cs/README.txt" ||
    fail 'README does not name the version'
echo 'PASS: corresponding source holds the archives, trees, configurations and offer'
cs_fail() {
    local label=$1 pattern=$2
    rm -rf -- "$tmp/cs2"
    if cs "$tmp/cs2" > "$tmp/log" 2>&1; then fail "corresponding source accepted $label"; fi
    grep -Fq -- "$pattern" "$tmp/log" || { cat "$tmp/log" >&2; fail "$label failed without: $pattern"; }
    [[ ! -e $tmp/cs2 ]] || fail "$label left output"
    echo "PASS: corresponding source rejects $label"
}
printf 'x' >> "$work/dl/musl-1.tar.gz"
cs_fail 'a changed archive' 'upstream archive musl-1.tar.gz does not match its record'
rm "$work/dl/musl-1.tar.gz"
cs_fail 'a missing archive' 'missing upstream archive musl-1.tar.gz'
cp "$tmp/build/kernel.config" "$tmp/kernel.saved"
echo 'CONFIG_X=y' >> "$tmp/build/kernel.config"
cs_fail 'a changed build output' "checksums of $tmp/build do not match"
cp "$tmp/kernel.saved" "$tmp/build/kernel.config"
git -C "$work/feeds/packages" -c user.name=t -c user.email=t@example.invalid commit -q --allow-empty -m newer
cs_fail 'another feed revision' "packages feed is not at $feed"
git -C "$work/feeds/packages" reset -q --hard HEAD~1
cp "$tmp/inv/build-info.json" "$tmp/info.saved"
sed -i "s/$deneb_rev/${openwrt}/" "$tmp/inv/build-info.json"
jq --arg i "$(sha256sum < "$tmp/inv/build-info.json" | cut -c1-64)" '.sha256.build_info = $i' "$tmp/inv/build.json" > "$tmp/b.json"
mv "$tmp/b.json" "$tmp/inv/build.json"
(cd "$tmp/inv" && rm SHA256SUMS && sha256sum -- * > SHA256SUMS)
cs_fail 'the identity of another build' 'build-info.json names another build'
cp "$tmp/info.saved" "$tmp/inv/build-info.json"
(cd "$tmp/inv" && rm SHA256SUMS && sha256sum -- * > SHA256SUMS)
cs_fail 'an unchecked identity' 'missing or unchecked build-info.json'
echo 'PASS: notices self-test passed'
