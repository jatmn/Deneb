#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Self-test for image/build-archives.sh and for the --host-cache and
# --build-cache argument checks of image/build.sh.
# Proves that the identity changes with the OpenWrt commit, a patch that
# reaches the tools or the toolchain, a toolchain option and the work
# directory, but not with a package option or with a patch to a package, to
# the kernel of a target or to its image; that a patch whose paths cannot be
# read counts as reaching the tools; that the build tree identity changes
# with every patch; that
# an archive written by another build, or an incomplete one, is not usable;
# that the archive holds the install trees and stamp files but no toolchain
# sources or objects; that a restore puts them back and refreshes the stamps;
# that a stopped restore is noticed; that a failed write leaves the previous
# archive in place; that the build tree archive also holds the kernel build
# and the packages, but neither the key pair of the build nor the kernel's
# file list, and that its identity carries every patch and the packages feed
# commit; that its
# restore makes the checkout older than the restored stamps without touching
# the files image/build.sh writes for each build; and that image/build.sh
# refuses a --host-cache or --build-cache inside --work-dir or --output-dir,
# --incremental without --build-cache, and a work directory with a stopped
# restore.
#
# usage: image/build-archives-selftest.sh

set -euo pipefail

script_dir=$(cd -- "$(dirname -- "$0")" && pwd)
# shellcheck source=image/build-archives.sh
. "$script_dir/build-archives.sh"

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

fail() {
    printf 'FAIL: %s\n' "$1" >&2
    exit 1
}

# 1. Identity.
# write_patch FILE PATH...
# Write a patch that changes one line in each PATH.
write_patch() {
    local file=$1 path
    shift
    : > "$file"
    for path in "$@"; do
        printf -- '--- a/%s\n+++ b/%s\n@@ -1 +1 @@\n-old\n+new\n' "$path" "$path" >> "$file"
    done
}
mkdir -p "$tmp/patches" "$tmp/patches-changed" "$tmp/patches-none"
write_patch "$tmp/patches/001-a.patch" include/host-build.mk
write_patch "$tmp/patches-changed/001-a.patch" include/host-build.mk include/kernel.mk
cat > "$tmp/config" <<'EOF'
CONFIG_ARCH="mipsel"
CONFIG_TARGET_BOARD="ramips"
CONFIG_GCC_VERSION="14.3.0"
CONFIG_AUTOREMOVE=y
CONFIG_PACKAGE_dropbear=y
# CONFIG_PACKAGE_lighttpd is not set
EOF
sed 's/^# CONFIG_PACKAGE_lighttpd is not set$/CONFIG_PACKAGE_lighttpd=y/' "$tmp/config" > "$tmp/config-package"
sed 's/14\.3\.0/15.1.0/' "$tmp/config" > "$tmp/config-compiler"
printf 'CONFIG_PACKAGE_dropbear=y\n' > "$tmp/config-no-toolchain"

identity=$(archive_identity commit-one "$tmp/patches" "$tmp/config" /work)
for key in format host_os host_arch host_cc host_ld host_libc openwrt_commit host_patches_sha256 toolchain_config_sha256 work_dir; do
    grep -q "^$key=." <<< "$identity" || fail "identity has no $key"
done
grep -Fxq "format=$BUILD_ARCHIVE_FORMAT" <<< "$identity" || fail "identity does not carry BUILD_ARCHIVE_FORMAT"

[ "$identity" = "$(archive_identity commit-one "$tmp/patches" "$tmp/config" /work)" ] ||
    fail "identity is not the same for the same inputs"
[ "$identity" = "$(archive_identity commit-one "$tmp/patches" "$tmp/config-package" /work)" ] ||
    fail "a package option changed the identity"

tree_identity=$(build_tree_identity "$identity" "$tmp/patches" feed-one)
[ "$tree_identity" = "$(printf '%s\npatches_sha256=%s\npackages_feed_commit=feed-one' \
    "$identity" "$(archive_patches_sha256 "$tmp/patches")")" ] ||
    fail "the build tree identity is not the identity with the patches and the packages feed commit"
[ "$tree_identity" != "$(build_tree_identity "$identity" "$tmp/patches" feed-two)" ] ||
    fail "another packages feed commit kept the build tree identity"

# 1a. Which patches are part of the identity. Paths of the pinned OpenWrt.
mkdir -p "$tmp/splash"/{image/{patches,splash},tools,assets/branding,common/lodepng}
splash_dir="$tmp/splash/image/patches"
cp "$script_dir/patches/006-ili9341-deneb-splash.patch" "$splash_dir/"
inputs=(image/splash/deneb-{splash,activity}.h image/splash/prepare.sh tools/png-to-rgb565.c
        assets/branding/deneb-boot-320x240.png assets/branding/deneb-splash.rgb565.sha256 common/lodepng/lodepng.{c,h})
for input in "${inputs[@]}"; do touch "$tmp/splash/$input"; done
splash_host=$(archive_host_patches_sha256 "$splash_dir")
for input in "${inputs[@]}"; do
    before=$(archive_patches_sha256 "$splash_dir")
    echo changed >> "$tmp/splash/$input"
    [ "$before" != "$(archive_patches_sha256 "$splash_dir")" ] || fail "stale splash after changing $input"
    [ "$splash_host" = "$(archive_host_patches_sha256 "$splash_dir")" ] || fail "$input invalidated host tools"
done

patch_reaches() {
    write_patch "$tmp/one.patch" "$@"
    archive_patch_reaches_host_tools "$tmp/one.patch"
}
for path in \
    package/Makefile \
    package/network/services/hostapd/Makefile \
    target/linux/ramips/image/mt76x8.mk \
    target/linux/ramips/dts/mt7628an_onion_omega2p.dts \
    target/linux/ramips/base-files/etc/board.d/01_leds \
    target/linux/ramips/mt76x8/base-files/etc/board.d/02_network \
    target/linux/ramips/patches-6.12/999-new.patch \
    target/linux/ramips/files/drivers/net/ethernet/ralink/mtk_eth_soc.c \
    target/linux/ramips/files-6.12/drivers/new.c \
    target/linux/ramips/config-6.12 \
    target/linux/ramips/mt76x8/config-6.12
do
    if patch_reaches "$path"; then
        fail "a patch to $path counts as reaching the tools"
    fi
done
for path in \
    rules.mk \
    Makefile \
    include/kernel-6.12 \
    scripts/ext-tools.sh \
    tools/Makefile \
    toolchain/gcc/common.mk \
    toolchain/kernel-headers/patches/001-new.patch \
    config/Config-build.in \
    target/Config.in \
    target/linux/Makefile \
    target/linux/ramips/Makefile \
    target/linux/ramips/modules.mk \
    target/linux/ramips/mt76x8/target.mk \
    target/linux/ramips/mt76x8/profiles/00-default.mk \
    target/linux/generic/kernel-6.12 \
    target/linux/generic/pending-6.12/999-new.patch \
    target/linux/generic/files/drivers/net/phy/new.c \
    target/linux/generic/image/Makefile \
    target/linux/generic/config-6.12 \
    target/linux/ramips/config-6.12/extra \
    target/linux/ramips/image \
    package \
    package/../tools/Makefile \
    target/linux/ramips/image/../Makefile \
    ../outside
do
    if ! patch_reaches "$path"; then
        fail "a patch to $path does not count as reaching the tools"
    fi
done
# One path that reaches the tools is enough.
if ! patch_reaches package/Makefile tools/Makefile package/base-files/Makefile; then
    fail "a patch to a package and to tools/ does not count as reaching the tools"
fi
# A new file and a deleted file name /dev/null on one side.
printf -- '--- /dev/null\n+++ b/package/new/Makefile\n@@ -0,0 +1 @@\n+new\n--- a/package/old/Makefile\n+++ /dev/null\n@@ -1 +0,0 @@\n-old\n' > "$tmp/one.patch"
if archive_patch_reaches_host_tools "$tmp/one.patch"; then
    fail "a patch that adds and deletes package files counts as reaching the tools"
fi
printf -- '--- /dev/null\n+++ b/tools/new/Makefile\n@@ -0,0 +1 @@\n+new\n' > "$tmp/one.patch"
archive_patch_reaches_host_tools "$tmp/one.patch" ||
    fail "a patch that adds a file under tools/ does not count as reaching the tools"
# A patch as "git format-patch" writes it.
cat > "$tmp/one.patch" <<'PATCH'
From 0123456789abcdef0123456789abcdef01234567 Mon Sep 17 00:00:00 2001
From: Someone <someone@example.invalid>
Subject: [PATCH] hostapd: change one line

---
 package/network/services/hostapd/Makefile | 2 +-
 1 file changed, 1 insertion(+), 1 deletion(-)

diff --git a/package/network/services/hostapd/Makefile b/package/network/services/hostapd/Makefile
index 0123456..89abcde 100644
--- a/package/network/services/hostapd/Makefile
+++ b/package/network/services/hostapd/Makefile
@@ -1 +1 @@
-old
+new
PATCH
# The signature line of git ends with a space.
printf -- '-- \n2.43.0\n' >> "$tmp/one.patch"
if archive_patch_reaches_host_tools "$tmp/one.patch"; then
    fail "a git format-patch for a package counts as reaching the tools"
fi
# File times after the name, as "diff -u" writes them.
printf -- '--- a/package/Makefile\t2026-01-01 00:00:00\n+++ b/package/Makefile\t2026-01-02 00:00:00\n@@ -1 +1 @@\n-old\n+new\n' > "$tmp/one.patch"
if archive_patch_reaches_host_tools "$tmp/one.patch"; then
    fail "file times in the headers made a package patch count as reaching the tools"
fi
# A removed line that looks like a file header can only add a path.
printf -- '--- a/package/Makefile\n+++ b/package/Makefile\n@@ -1,2 +1 @@\n--- a/tools/Makefile\n keep\n' > "$tmp/one.patch"
archive_patch_reaches_host_tools "$tmp/one.patch" ||
    fail "a line that reads like a header for tools/ was not counted"
# Patches whose paths cannot all be read from file headers.
: > "$tmp/one.patch"
archive_patch_reaches_host_tools "$tmp/one.patch" || fail "an empty patch does not count as reaching the tools"
printf 'no file header here\n' > "$tmp/one.patch"
archive_patch_reaches_host_tools "$tmp/one.patch" || fail "a patch without file headers does not count as reaching the tools"
printf 'diff --git a/package/a b/package/b\nsimilarity index 100%%\nrename from package/a\nrename to package/b\n' > "$tmp/one.patch"
archive_patch_reaches_host_tools "$tmp/one.patch" || fail "a rename does not count as reaching the tools"
printf 'diff --git a/package/a file b/package/a file\n--- a/package/a file\n+++ b/package/a file\n@@ -1 +1 @@\n-old\n+new\n' > "$tmp/one.patch"
archive_patch_reaches_host_tools "$tmp/one.patch" || fail "a diff --git line with spaces in a name does not count as reaching the tools"
printf 'diff --git a/package/a.bin b/package/a.bin\nGIT binary patch\nliteral 0\n' > "$tmp/one.patch"
archive_patch_reaches_host_tools "$tmp/one.patch" || fail "a binary patch does not count as reaching the tools"
printf 'diff --git a/tools/run.sh b/tools/run.sh\nold mode 100644\nnew mode 100755\n' > "$tmp/one.patch"
archive_patch_reaches_host_tools "$tmp/one.patch" || fail "a mode change under tools/ does not count as reaching the tools"
printf 'Index: package/Makefile\n--- a/package/Makefile\n+++ b/package/Makefile\n@@ -1 +1 @@\n-old\n+new\n' > "$tmp/one.patch"
archive_patch_reaches_host_tools "$tmp/one.patch" || fail "a patch with an Index line does not count as reaching the tools"
printf -- '*** a/package/Makefile\n--- b/package/Makefile\n***************\n*** 1 ****\n! old\n--- 1 ----\n! new\n' > "$tmp/one.patch"
archive_patch_reaches_host_tools "$tmp/one.patch" || fail "a context diff does not count as reaching the tools"

# The identity of the tools leaves out the patches that do not reach them;
# the identity of the build tree leaves out none.
mkdir -p "$tmp/patches-more"
cp "$tmp/patches/001-a.patch" "$tmp/patches-more/"
write_patch "$tmp/patches-more/002-package.patch" package/network/services/hostapd/Makefile
write_patch "$tmp/patches-more/003-device.patch" target/linux/ramips/image/mt76x8.mk \
    target/linux/ramips/mt76x8/base-files/etc/board.d/02_network
write_patch "$tmp/patches-more/004-kernel.patch" target/linux/ramips/patches-6.12/999-new.patch
[ "$identity" = "$(archive_identity commit-one "$tmp/patches-more" "$tmp/config" /work)" ] ||
    fail "patches to a package, an image and the kernel of a target changed the identity"
[ "$tree_identity" != "$(build_tree_identity "$identity" "$tmp/patches-more" feed-one)" ] ||
    fail "added patches kept the build tree identity"
write_patch "$tmp/patches-more/004-kernel.patch" target/linux/ramips/patches-6.12/999-new.patch \
    target/linux/generic/hack-6.12/999-new.patch
[ "$identity" != "$(archive_identity commit-one "$tmp/patches-more" "$tmp/config" /work)" ] ||
    fail "a patch that also changes target/linux/generic/ kept the identity"
mkdir -p "$tmp/patches-package-only"
write_patch "$tmp/patches-package-only/001-package.patch" package/Makefile
[ "$(archive_host_patches_sha256 "$tmp/patches-package-only")" = none ] ||
    fail "a directory with only a package patch has patches that reach the tools"
[ "$(archive_host_patches_sha256 "$tmp/patches-none")" = none ] ||
    fail "a directory without patches has patches that reach the tools"
[ "$(archive_patches_sha256 "$tmp/patches-package-only")" != none ] ||
    fail "a directory with a package patch has no patches"

other_identity=$(archive_identity commit-two "$tmp/patches" "$tmp/config" /work)
[ "$identity" != "$other_identity" ] || fail "another OpenWrt commit kept the identity"
[ "$identity" != "$(archive_identity commit-one "$tmp/patches-changed" "$tmp/config" /work)" ] ||
    fail "a changed patch kept the identity"
[ "$identity" != "$(archive_identity commit-one "$tmp/patches-none" "$tmp/config" /work)" ] ||
    fail "removing the patches kept the identity"
[ "$identity" != "$(archive_identity commit-one "$tmp/patches" "$tmp/config-compiler" /work)" ] ||
    fail "another compiler version kept the identity"
[ "$identity" != "$(archive_identity commit-one "$tmp/patches" "$tmp/config" /elsewhere)" ] ||
    fail "another work directory kept the identity"
if archive_identity commit-one "$tmp/patches" "$tmp/config-no-toolchain" /work > /dev/null 2>&1; then
    fail "a configuration without toolchain options got an identity"
fi

BUILD_ARCHIVE_FORMAT=$((BUILD_ARCHIVE_FORMAT + 1))
raised_identity=$(archive_identity commit-one "$tmp/patches" "$tmp/config" /work)
BUILD_ARCHIVE_FORMAT=$((BUILD_ARCHIVE_FORMAT - 1))
[ "$identity" != "$raised_identity" ] || fail "raising BUILD_ARCHIVE_FORMAT kept the identity"

# 2. A work directory as the tools and toolchain stages leave it.
work="$tmp/work"
mkdir -p "$work/build_dir/host/m4-1.4.19" \
    "$work/build_dir/toolchain-test/gcc-14.3.0/objects" \
    "$work/staging_dir/host/bin" "$work/staging_dir/host/stamp" \
    "$work/staging_dir/toolchain-test/bin" "$work/staging_dir/toolchain-test/stamp"
: > "$work/build_dir/host/m4-1.4.19/.built"
: > "$work/build_dir/toolchain-test/gcc-14.3.0/.built"
printf 'not a stamp\n' > "$work/build_dir/toolchain-test/gcc-14.3.0/.config"
printf 'object\n' > "$work/build_dir/toolchain-test/gcc-14.3.0/objects/large.o"
ln -s gcc-14.3.0 "$work/build_dir/toolchain-test/gcc-link"
printf 'tool\n' > "$work/staging_dir/host/bin/tool"
: > "$work/staging_dir/host/stamp/.m4_installed"
printf 'compiler\n' > "$work/staging_dir/toolchain-test/bin/cc"
: > "$work/staging_dir/toolchain-test/stamp/.gcc_installed"

cache="$tmp/cache"
mkdir -p "$cache"
[ "$(archive_state "$cache" host-tools "$identity")" = missing ] || fail "an empty directory is not reported missing"

host_tools_archive_write "$work" "$cache" "$identity" || fail "writing the archive failed"
[ "$(archive_state "$cache" host-tools "$identity")" = usable ] || fail "a fresh archive is not usable by the same build"
[ "$(archive_state "$cache" host-tools "$other_identity")" = different ] ||
    fail "an archive of another build is not reported different"
[ -z "$(find "$cache" -mindepth 1 ! -name host-tools.tar ! -name host-tools.id)" ] ||
    fail "writing the archive left other files behind"

members=$(tar -tf "$cache/host-tools.tar")
for wanted in \
    build_dir/host/m4-1.4.19/.built \
    build_dir/toolchain-test/gcc-14.3.0/.built \
    build_dir/toolchain-test/gcc-link \
    staging_dir/host/bin/tool \
    staging_dir/host/stamp/.m4_installed \
    staging_dir/toolchain-test/bin/cc \
    staging_dir/toolchain-test/stamp/.gcc_installed
do
    grep -Fxq "$wanted" <<< "$members" || fail "archive lacks $wanted"
done
if grep -Eq 'large\.o|gcc-14\.3\.0/\.config' <<< "$members"; then
    fail "archive holds toolchain build files that are not stamps"
fi

# An archive without its identity file is incomplete.
mkdir -p "$tmp/cache-incomplete"
cp "$cache/host-tools.tar" "$tmp/cache-incomplete/"
[ "$(archive_state "$tmp/cache-incomplete" host-tools "$identity")" = missing ] ||
    fail "an archive without an identity file is not reported missing"

# 3. Restore into a fresh checkout. The stand-in for OpenWrt's
# scripts/ext-tools.sh records how it is called.
fresh="$tmp/fresh"
mkdir -p "$fresh/scripts"
cat > "$fresh/scripts/ext-tools.sh" <<'EOF'
#!/usr/bin/env bash
printf '%s\n' "$*" >> ext-tools.log
EOF
chmod +x "$fresh/scripts/ext-tools.sh"

if archive_extract_unfinished "$fresh"; then
    fail "a work directory without a restore is reported as a stopped restore"
fi
if archive_extract "$fresh" "$tmp/cache-empty" host-tools 2> /dev/null; then
    fail "extracting a missing archive succeeded"
fi
archive_extract_unfinished "$fresh" || fail "a failed restore left no mark in the work directory"
archive_extract "$fresh" "$cache" host-tools || fail "extracting the archive failed"
if archive_extract_unfinished "$fresh"; then
    fail "a finished restore left its mark in the work directory"
fi
host_tools_refresh_stamps "$fresh" || fail "refreshing the restored stamps failed"
[ "$(cat "$fresh/staging_dir/toolchain-test/bin/cc")" = compiler ] || fail "the restore did not bring back the toolchain"
[ -f "$fresh/build_dir/host/m4-1.4.19/.built" ] || fail "the restore did not bring back the host tool stamps"
[ -L "$fresh/build_dir/toolchain-test/gcc-link" ] || fail "the restore did not bring back the toolchain links"
expected_calls=$(printf '%s\n' \
    '--refresh' \
    '--host-build-dir build_dir/toolchain-test --host-staging-dir-stamp staging_dir/toolchain-test/stamp --refresh')
[ "$(cat "$fresh/ext-tools.log")" = "$expected_calls" ] || fail "the stamps were not refreshed as expected"

mkdir -p "$tmp/no-toolchain/scripts"
cp "$fresh/scripts/ext-tools.sh" "$tmp/no-toolchain/scripts/"
if host_tools_refresh_stamps "$tmp/no-toolchain" 2> /dev/null; then
    fail "a work directory without a toolchain passed the stamp refresh"
fi

# 4. A write that fails keeps the previous archive; a later write replaces it.
before=$(cat "$cache/host-tools.tar" "$cache/host-tools.id" | sha256sum)
mkdir -p "$tmp/not-built"
if host_tools_archive_write "$tmp/not-built" "$cache" "$other_identity" 2> /dev/null; then
    fail "a work directory without built tools produced an archive"
fi
[ "$before" = "$(cat "$cache/host-tools.tar" "$cache/host-tools.id" | sha256sum)" ] ||
    fail "a failed write changed the previous archive"
[ -z "$(find "$cache" -mindepth 1 ! -name host-tools.tar ! -name host-tools.id)" ] ||
    fail "a failed write left other files behind"

host_tools_archive_write "$work" "$cache" "$other_identity" || fail "replacing the archive failed"
[ "$(archive_state "$cache" host-tools "$other_identity")" = usable ] || fail "the replaced archive is not usable"
[ "$(archive_state "$cache" host-tools "$identity")" = different ] ||
    fail "the replaced archive is still usable by the previous build"

# 5. The build tree archive: a finished build on top of the tools above,
# with the key pair OpenWrt makes for it and a copy of the private key where
# the archive would pick it up.
mkdir -p "$work/build_dir/target-test/linux-test/linux-6.12/include/config" \
    "$work/build_dir/target-test/dropbear-2025" \
    "$work/staging_dir/target-test/stamp" "$work/staging_dir/target-test/usr/lib"
printf 'private\n' > "$work/private-key.pem"
printf 'public\n' > "$work/public-key.pem"
printf 'private\n' > "$work/staging_dir/target-test/private-key.pem"
: > "$work/build_dir/target-test/linux-test/linux-6.12/.prepared_0123"
: > "$work/build_dir/target-test/linux-test/linux-6.12/include/config/EXAMPLE"
printf 'file list\n' > "$work/build_dir/target-test/linux-test/linux-6.12/.dep_files"
printf 'kernel object\n' > "$work/build_dir/target-test/linux-test/linux-6.12/built-in.a"
: > "$work/build_dir/target-test/dropbear-2025/.built"
: > "$work/staging_dir/target-test/stamp/.dropbear_installed"
printf 'library\n' > "$work/staging_dir/target-test/usr/lib/libexample.so"

tree_cache="$tmp/tree-cache"
mkdir -p "$tree_cache"
if build_tree_archive_write "$work" "$tree_cache" "$identity" 2> /dev/null; then
    fail "a build without built packages produced a build tree archive"
fi
[ "$(archive_state "$tree_cache" build-tree "$identity")" = missing ] ||
    fail "a failed build tree write left an archive"
[ -z "$(find "$tree_cache" -mindepth 1)" ] || fail "a failed build tree write left files behind"

mkdir -p "$work/bin/targets/test"
printf 'image\n' > "$work/bin/targets/test/image.bin"
build_tree_archive_write "$work" "$tree_cache" "$identity" || fail "writing the build tree archive failed"
[ "$(archive_state "$tree_cache" build-tree "$identity")" = usable ] || fail "a fresh build tree archive is not usable"
[ "$(archive_state "$tree_cache" build-tree "$other_identity")" = different ] ||
    fail "a build tree archive of another build is not reported different"
[ -z "$(find "$tree_cache" -mindepth 1 ! -name build-tree.tar ! -name build-tree.id)" ] ||
    fail "writing the build tree archive left other files behind"

members=$(tar -tf "$tree_cache/build-tree.tar")
for wanted in \
    build_dir/host/m4-1.4.19/.built \
    build_dir/toolchain-test/gcc-14.3.0/.built \
    staging_dir/toolchain-test/bin/cc \
    build_dir/target-test/linux-test/linux-6.12/.prepared_0123 \
    build_dir/target-test/linux-test/linux-6.12/include/config/EXAMPLE \
    build_dir/target-test/linux-test/linux-6.12/built-in.a \
    build_dir/target-test/dropbear-2025/.built \
    staging_dir/target-test/stamp/.dropbear_installed \
    staging_dir/target-test/usr/lib/libexample.so \
    bin/targets/test/image.bin
do
    grep -Fxq "$wanted" <<< "$members" || fail "build tree archive lacks $wanted"
done
if grep -Eq 'large\.o|\.dep_files' <<< "$members"; then
    fail "build tree archive holds toolchain objects or the kernel file list"
fi
if grep -Eq '(^|/)private-key\.pem$|^public-key\.pem$' <<< "$members"; then
    fail "build tree archive holds the key pair of the build"
fi

# 6. Restore the build tree into a fresh checkout with a feed and a download
# directory. Every stamp in the archive is given one time, later than the
# time the checkout gets and earlier than now.
find "$work" -exec touch -h -d '2020-06-01 00:00:00 UTC' {} +
build_tree_archive_write "$work" "$tree_cache" "$identity" || fail "rewriting the build tree archive failed"

checkout="$tmp/checkout"
mkdir -p "$checkout/package/example" "$checkout/feeds/packages/net/example" "$tmp/downloads"
git init -q "$checkout"
git init -q "$checkout/feeds/packages"
printf '/feeds\n/files\n/.config\n/dl\n/build_dir\n/staging_dir\n/bin\n*.pem\n' > "$checkout/.gitignore"
printf 'tracked\n' > "$checkout/package/example/Makefile"
printf 'feed\n' > "$checkout/feeds/packages/net/example/Makefile"
git -C "$checkout" add .gitignore package
git -C "$checkout/feeds/packages" add net
printf 'added by a patch\n' > "$checkout/package/example/new-file"
mkdir -p "$checkout/files/etc"
printf 'overlay\n' > "$checkout/files/etc/example"
printf 'CONFIG_EXAMPLE=y\n' > "$checkout/.config"
printf 'tarball\n' > "$tmp/downloads/example.tar.xz"
ln -s "$tmp/downloads" "$checkout/dl"

checkout_time=$(date -u -d '2020-01-01 00:00:00 UTC' +%s)
build_tree_restore "$checkout" "$tree_cache" "$checkout_time" || fail "restoring the build tree failed"

file_time() {
    stat -c %Y -- "$1"
}
stamp="$checkout/build_dir/target-test/dropbear-2025/.built"
[ -f "$stamp" ] || fail "the restore did not bring back the package stamps"
if [ -e "$checkout/private-key.pem" ] || [ -e "$checkout/public-key.pem" ]; then
    fail "the restore brought a key pair into the checkout"
fi
[ "$(file_time "$stamp")" -eq "$(date -u -d '2020-06-01 00:00:00 UTC' +%s)" ] ||
    fail "the restore changed the time of a stamp"
for aged in \
    "$checkout/package/example/Makefile" \
    "$checkout/package/example/new-file" \
    "$checkout/feeds/packages/net/example/Makefile" \
    "$tmp/downloads/example.tar.xz"
do
    [ "$(file_time "$aged")" -eq "$checkout_time" ] || fail "$aged did not get the checkout time"
    [ "$(file_time "$aged")" -lt "$(file_time "$stamp")" ] || fail "$aged is not older than the restored stamps"
done
for kept in "$checkout/.config" "$checkout/files/etc/example"; do
    [ "$(file_time "$kept")" -gt "$(file_time "$stamp")" ] ||
        fail "$kept, which image/build.sh writes for each build, lost its time"
done

# 7. image/build.sh refuses a cache directory it would delete, and
# --incremental without an archive directory. These checks stop the script
# before it fetches anything.
expect_overlap_refusal() {
    local label=$1 output status=0
    shift
    output=$(bash "$script_dir/build.sh" "$@" 2>&1) || status=$?
    if [ "$status" -ne 1 ] || ! grep -q 'must not overlap' <<< "$output"; then
        printf '%s\n' "$output" >&2
        fail "image/build.sh did not refuse $label"
    fi
}
expect_overlap_refusal "a --host-cache inside --work-dir" \
    --work-dir "$tmp/b-work" --output-dir "$tmp/b-out" --host-cache "$tmp/b-work/cache"
expect_overlap_refusal "a --host-cache inside --output-dir" \
    --work-dir "$tmp/b-work" --output-dir "$tmp/b-out" --host-cache "$tmp/b-out/cache"
expect_overlap_refusal "a --host-cache that is --output-dir" \
    --work-dir "$tmp/b-work" --output-dir "$tmp/b-out" --host-cache "$tmp/b-out"
expect_overlap_refusal "a --build-cache inside --work-dir" \
    --work-dir "$tmp/b-work" --output-dir "$tmp/b-out" --build-cache "$tmp/b-work/tree"
expect_overlap_refusal "a --build-cache inside --output-dir" \
    --work-dir "$tmp/b-work" --output-dir "$tmp/b-out" --build-cache "$tmp/b-out/tree"

status=0
output=$(bash "$script_dir/build.sh" --work-dir "$tmp/b-work" --output-dir "$tmp/b-out" \
    --host-cache "$tmp/b-cache" --build-cache "$tmp/b-cache" 2>&1) || status=$?
if [ "$status" -ne 1 ] || ! grep -q 'must be different directories' <<< "$output"; then
    printf '%s\n' "$output" >&2
    fail "image/build.sh did not refuse one directory for both archives"
fi

status=0
output=$(bash "$script_dir/build.sh" --work-dir "$tmp/b-work" --output-dir "$tmp/b-out" --incremental 2>&1) || status=$?
if [ "$status" -ne 2 ] || ! grep -q 'needs --build-cache' <<< "$output"; then
    printf '%s\n' "$output" >&2
    fail "image/build.sh did not refuse --incremental without --build-cache"
fi

# The download cache is kept outside the work directory, which a build
# cleans.
for inside in "$tmp/b-work" "$tmp/b-work/cache" "$tmp/b-work/dl"; do
    status=0
    output=$(bash "$script_dir/build.sh" --work-dir "$tmp/b-work" --output-dir "$tmp/b-out" --dl-dir "$inside" 2>&1) || status=$?
    if [ "$status" -ne 1 ] || ! grep -q 'must not be --work-dir .* or inside it' <<< "$output"; then
        printf '%s\n' "$output" >&2
        fail "image/build.sh did not refuse --dl-dir $inside inside the work directory"
    fi
    [ ! -e "$inside" ] || fail "image/build.sh created the refused --dl-dir $inside"
done

# A work directory records what its tools were made from.
mark_identity=$(archive_identity commit-one "$tmp/patches" "$tmp/config" /work)
mark_patched=$(archive_identity commit-one "$tmp/patches-changed" "$tmp/config" /work)
[ "$mark_identity" != "$mark_patched" ] || fail "the two identities for the work directory record are equal"
mkdir -p "$tmp/w-mark"
[ "$(work_dir_tools_state "$tmp/w-mark" "$mark_identity")" = unmarked ] ||
    fail "a work directory without a record is not reported as unmarked"
work_dir_tools_mark "$tmp/w-mark" "$mark_identity"
[ "$(work_dir_tools_state "$tmp/w-mark" "$mark_identity")" = same ] ||
    fail "a work directory is not recognised by the identity recorded in it"
[ "$(work_dir_tools_state "$tmp/w-mark" "$mark_patched")" = different ] ||
    fail "a patch that reaches the toolchain does not make the recorded tools different"
work_dir_tools_mark "$tmp/w-mark" "$mark_patched"
[ "$(work_dir_tools_state "$tmp/w-mark" "$mark_identity")" = different ] ||
    fail "a second record does not replace the first"
: > "$tmp/w-mark/$WORK_DIR_TOOLS_ID"
[ "$(work_dir_tools_state "$tmp/w-mark" "$mark_identity")" = different ] ||
    fail "an empty record is taken for a matching one"

# A work directory is prepared the same way every time. A patch that
# creates a file must apply again after an earlier build applied it.
co="$tmp/w-checkout"
mkdir -p "$co/target/patches" "$tmp/co-patches"
git init -q "$co"
printf 'one\n' > "$co/target/Makefile"
printf '/build_dir\n/.config\n' > "$co/.gitignore"
git -C "$co" add .
git -C "$co" -c user.name=selftest -c user.email=selftest@example.invalid commit -qm base
co_commit=$(git -C "$co" rev-parse HEAD)
cat > "$tmp/co-patches/001-change.patch" <<'PATCH'
--- a/target/Makefile
+++ b/target/Makefile
@@ -1 +1,2 @@
 one
+two
PATCH
cat > "$tmp/co-patches/002-create.patch" <<'PATCH'
--- /dev/null
+++ b/target/patches/950-created.patch
@@ -0,0 +1 @@
+created
PATCH
co_prepare() {
    work_dir_checkout "$co" "$co_commit" > "$tmp/co.log" 2>&1 &&
        work_dir_apply_patches "$co" "$tmp/co-patches" "$tmp" >> "$tmp/co.log" 2>&1
}
co_prepare || { cat "$tmp/co.log" >&2; fail "the first preparation of a work directory failed"; }
grep -Fxq '==> Applying patch co-patches/002-create.patch' "$tmp/co.log" ||
    fail "a patch is not named relative to the label root"
# What an earlier build leaves behind.
mkdir -p "$co/build_dir" "$co/deneb-src" "$co/package/deneb/old"
printf 'old\n' > "$co/target/patches/940-other-revision.patch"
printf 'src\n' > "$co/deneb-src/file"
printf 'pkg\n' > "$co/package/deneb/old/Makefile"
printf 'built\n' > "$co/build_dir/stamp"
printf 'config\n' > "$co/.config"
work_dir_tools_mark "$co" "$mark_identity"
: > "$co/.deneb-installed-rootfs"
co_prepare || { cat "$tmp/co.log" >&2; fail "a second preparation of the same work directory failed"; }
[ "$(cat "$co/target/Makefile")" = "$(printf 'one\ntwo')" ] ||
    fail "the second preparation did not leave the tracked file patched once"
[ "$(cat "$co/target/patches/950-created.patch")" = created ] ||
    fail "the second preparation did not create the patch's new file"
[ ! -e "$co/target/patches/940-other-revision.patch" ] ||
    fail "a kernel patch of another revision survived the preparation"
if [ -e "$co/deneb-src" ] || [ -e "$co/package/deneb" ]; then
    fail "files staged by an earlier build survived the preparation"
fi
if [ ! -f "$co/build_dir/stamp" ] || [ ! -f "$co/.config" ]; then
    fail "the preparation removed files that OpenWrt ignores"
fi
[ "$(work_dir_tools_state "$co" "$mark_identity")" = same ] ||
    fail "the preparation removed the record of the host tools"
[ -e "$co/.deneb-installed-rootfs" ] || fail "the preparation removed a profile marker"
# A patch that does not apply stops the preparation.
cat > "$tmp/co-patches/003-wrong.patch" <<'PATCH'
--- a/target/Makefile
+++ b/target/Makefile
@@ -1 +1 @@
-absent
+three
PATCH
if co_prepare; then fail "a patch that does not apply did not stop the preparation"; fi

mkdir -p "$tmp/b-stopped"
: > "$tmp/b-stopped/$ARCHIVE_EXTRACT_MARKER"
status=0
output=$(bash "$script_dir/build.sh" --work-dir "$tmp/b-stopped" --output-dir "$tmp/b-out" 2>&1) || status=$?
if [ "$status" -ne 1 ] || ! grep -q 'stopped while it restored an archive' <<< "$output"; then
    printf '%s\n' "$output" >&2
    fail "image/build.sh did not refuse a work directory with a stopped restore"
fi

printf 'image/build-archives.sh self-test passed\n'
