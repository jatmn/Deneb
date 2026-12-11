#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Self-test for image/build-archives.sh and for the --host-cache and
# --build-cache argument checks of image/build.sh.
# Proves that the identity changes with the OpenWrt commit, the patches, a
# toolchain option and the work directory but not with a package option; that
# an archive written by another build, or an incomplete one, is not usable;
# that the archive holds the install trees and stamp files but no toolchain
# sources or objects; that a restore puts them back and refreshes the stamps;
# that a stopped restore is noticed; that a failed write leaves the previous
# archive in place; that the build tree archive also holds the kernel build
# and the packages, but neither the key pair of the build nor the kernel's
# file list, and that its identity carries the packages feed commit; that its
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
mkdir -p "$tmp/patches" "$tmp/patches-changed" "$tmp/patches-none"
printf 'first\n' > "$tmp/patches/001-a.patch"
printf 'second\n' > "$tmp/patches-changed/001-a.patch"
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
for key in format host_os host_arch host_cc host_ld host_libc openwrt_commit patches_sha256 toolchain_config_sha256 work_dir; do
    printf '%s\n' "$identity" | grep -q "^$key=." || fail "identity has no $key"
done
printf '%s\n' "$identity" | grep -Fxq "format=$BUILD_ARCHIVE_FORMAT" || fail "identity does not carry BUILD_ARCHIVE_FORMAT"

[ "$identity" = "$(archive_identity commit-one "$tmp/patches" "$tmp/config" /work)" ] ||
    fail "identity is not the same for the same inputs"
[ "$identity" = "$(archive_identity commit-one "$tmp/patches" "$tmp/config-package" /work)" ] ||
    fail "a package option changed the identity"

tree_identity=$(build_tree_identity "$identity" feed-one)
[ "$tree_identity" = "$(printf '%s\npackages_feed_commit=feed-one' "$identity")" ] ||
    fail "the build tree identity is not the identity with the packages feed commit"
[ "$tree_identity" != "$(build_tree_identity "$identity" feed-two)" ] ||
    fail "another packages feed commit kept the build tree identity"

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
    printf '%s\n' "$members" | grep -Fxq "$wanted" || fail "archive lacks $wanted"
done
if printf '%s\n' "$members" | grep -Eq 'large\.o|gcc-14\.3\.0/\.config'; then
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
    printf '%s\n' "$members" | grep -Fxq "$wanted" || fail "build tree archive lacks $wanted"
done
if printf '%s\n' "$members" | grep -Eq 'large\.o|\.dep_files'; then
    fail "build tree archive holds toolchain objects or the kernel file list"
fi
if printf '%s\n' "$members" | grep -Eq '(^|/)private-key\.pem$|^public-key\.pem$'; then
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
    if [ "$status" -ne 1 ] || ! printf '%s\n' "$output" | grep -q 'must not overlap'; then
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
if [ "$status" -ne 1 ] || ! printf '%s\n' "$output" | grep -q 'must be different directories'; then
    printf '%s\n' "$output" >&2
    fail "image/build.sh did not refuse one directory for both archives"
fi

status=0
output=$(bash "$script_dir/build.sh" --work-dir "$tmp/b-work" --output-dir "$tmp/b-out" --incremental 2>&1) || status=$?
if [ "$status" -ne 2 ] || ! printf '%s\n' "$output" | grep -q 'needs --build-cache'; then
    printf '%s\n' "$output" >&2
    fail "image/build.sh did not refuse --incremental without --build-cache"
fi

mkdir -p "$tmp/b-stopped"
: > "$tmp/b-stopped/$ARCHIVE_EXTRACT_MARKER"
status=0
output=$(bash "$script_dir/build.sh" --work-dir "$tmp/b-stopped" --output-dir "$tmp/b-out" 2>&1) || status=$?
if [ "$status" -ne 1 ] || ! printf '%s\n' "$output" | grep -q 'stopped while it restored an archive'; then
    printf '%s\n' "$output" >&2
    fail "image/build.sh did not refuse a work directory with a stopped restore"
fi

printf 'image/build-archives.sh self-test passed\n'
