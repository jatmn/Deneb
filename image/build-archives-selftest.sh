#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Self-test for image/build-archives.sh and for the --host-cache directory
# checks of image/build.sh.
# Proves that the identity changes with the OpenWrt commit, the patches, a
# toolchain option and the work directory but not with a package option; that
# an archive written by another build, or an incomplete one, is not usable;
# that the archive holds the install trees and stamp files but no toolchain
# sources or objects; that a restore puts them back and refreshes the stamps;
# that a failed write leaves the previous archive in place; and that
# image/build.sh refuses a --host-cache inside --work-dir or --output-dir.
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

archive_extract "$fresh" "$cache" host-tools || fail "extracting the archive failed"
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

# 5. image/build.sh refuses a --host-cache it would delete. Both checks stop
# the script before it fetches anything.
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

printf 'image/build-archives.sh self-test passed\n'
