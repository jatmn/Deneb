#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Build the Deneb OpenWrt image from the pinned upstream release and feed
# revisions in image/openwrt-pin.sh, apply Deneb patches and default rootfs
# files, verify that the finished root filesystem and package list contain no
# Python and satisfy image policy, and write checksummed build outputs.
#
# Both CI (.github/workflows/image.yml) and developers run this script.
#
# usage: image/build.sh [OPTIONS]
#   --work-dir DIR     OpenWrt checkout/build directory (default: <repo>/build/openwrt)
#   --output-dir DIR   Output directory for images and checksums (default: <repo>/build/image)
#   --dl-dir DIR       Optional OpenWrt tarball download cache directory
#   --jobs N           Parallel make jobs (default: nproc)
#   --clean            Delete any existing --work-dir before fetching
#   --verbose          Pass V=s to OpenWrt make

set -euo pipefail

script_dir=$(cd -- "$(dirname -- "$0")" && pwd)
repo_root=$(cd -- "$script_dir/.." && pwd)

# shellcheck source=image/openwrt-pin.sh
. "$script_dir/openwrt-pin.sh"

work_dir="$repo_root/build/openwrt"
output_dir="$repo_root/build/image"
dl_dir=''
jobs=$(nproc 2>/dev/null || echo 1)
clean_work=0
verbose=0

usage() {
    cat >&2 <<'EOF'
usage: image/build.sh [OPTIONS]
  --work-dir DIR     OpenWrt checkout/build directory (default: <repo>/build/openwrt)
  --output-dir DIR   Output directory for images and checksums (default: <repo>/build/image)
  --dl-dir DIR       Optional OpenWrt tarball download cache directory
  --jobs N           Parallel make jobs (default: nproc)
  --clean            Delete any existing --work-dir before fetching
  --verbose          Pass V=s to OpenWrt make
EOF
    exit 2
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --work-dir)
            [ "$#" -ge 2 ] || usage
            work_dir=$2
            shift 2
            ;;
        --output-dir)
            [ "$#" -ge 2 ] || usage
            output_dir=$2
            shift 2
            ;;
        --dl-dir)
            [ "$#" -ge 2 ] || usage
            dl_dir=$2
            shift 2
            ;;
        --jobs)
            [ "$#" -ge 2 ] || usage
            jobs=$2
            shift 2
            ;;
        --clean)
            clean_work=1
            shift
            ;;
        --verbose)
            verbose=1
            shift
            ;;
        -h|--help)
            usage
            ;;
        *)
            usage
            ;;
    esac
done

case "$jobs" in
    ''|*[!0-9]*|0)
        printf 'FAIL: --jobs must be a positive integer, got: %s\n' "$jobs" >&2
        exit 2
        ;;
esac

if [ "$(id -u)" -eq 0 ] && [ "${FORCE_UNSAFE_CONFIGURE:-0}" != "1" ]; then
    printf 'FAIL: do not run OpenWrt image builds as root (or set FORCE_UNSAFE_CONFIGURE=1)\n' >&2
    exit 1
fi

for tool in git make patch readelf strings sha256sum rsync find awk grep; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf 'FAIL: required host tool is missing: %s\n' "$tool" >&2
        exit 1
    fi
done

mkdir -p "$(dirname -- "$work_dir")" "$(dirname -- "$output_dir")"
work_dir=$(cd -- "$(dirname -- "$work_dir")" && pwd)/$(basename -- "$work_dir")
output_dir=$(cd -- "$(dirname -- "$output_dir")" && pwd)/$(basename -- "$output_dir")
if [ -n "$dl_dir" ]; then
    mkdir -p "$dl_dir"
    dl_dir=$(cd -- "$dl_dir" && pwd)
fi

if [ "$clean_work" -eq 1 ] && [ -e "$work_dir" ]; then
    rm -rf -- "$work_dir"
fi

build_start=$(date +%s)
timings_file=$(mktemp)
trap 'rm -f "$timings_file"' EXIT

record_stage() {
    local name=$1 start=$2 now elapsed
    now=$(date +%s)
    elapsed=$((now - start))
    printf 'stage_%s_seconds=%d\n' "$name" "$elapsed" >> "$timings_file"
    printf '==> Stage %s completed in %ds\n' "$name" "$elapsed"
}

make_opts=()
if [ "$verbose" -eq 1 ]; then
    make_opts+=(V=s)
fi

# 1. Fetch and verify pinned OpenWrt tag and commit.
t0=$(date +%s)
printf '==> Preparing OpenWrt %s (%s) in %s\n' "$OPENWRT_TAG" "$OPENWRT_COMMIT" "$work_dir"
if [ ! -d "$work_dir/.git" ]; then
    mkdir -p "$work_dir"
    git init -q "$work_dir"
    git -C "$work_dir" remote add origin "$OPENWRT_REPO"
else
    git -C "$work_dir" remote set-url origin "$OPENWRT_REPO"
fi

git -C "$work_dir" fetch --depth 1 --force origin "refs/tags/${OPENWRT_TAG}:refs/tags/${OPENWRT_TAG}"
tag_commit=$(git -C "$work_dir" rev-parse "refs/tags/${OPENWRT_TAG}^{commit}")
if [ "$tag_commit" != "$OPENWRT_COMMIT" ]; then
    printf 'FAIL: OpenWrt tag %s resolved to %s, expected %s\n' \
        "$OPENWRT_TAG" "$tag_commit" "$OPENWRT_COMMIT" >&2
    exit 1
fi
git -C "$work_dir" checkout --detach --force "$OPENWRT_COMMIT"
git -C "$work_dir" reset --hard "$OPENWRT_COMMIT"
actual_commit=$(git -C "$work_dir" rev-parse HEAD)
if [ "$actual_commit" != "$OPENWRT_COMMIT" ]; then
    printf 'FAIL: OpenWrt HEAD is %s, expected %s\n' "$actual_commit" "$OPENWRT_COMMIT" >&2
    exit 1
fi
record_stage fetch "$t0"

# 2. Apply Deneb OpenWrt patches in lexical order.
t0=$(date +%s)
if [ -d "$script_dir/patches" ]; then
    shopt -s nullglob
    patches=("$script_dir"/patches/*.patch)
    shopt -u nullglob
    for patch_file in "${patches[@]}"; do
        printf '==> Applying patch %s\n' "${patch_file#"$repo_root"/}"
        patch -d "$work_dir" -p1 --batch --forward < "$patch_file"
    done
fi
record_stage patches "$t0"

# 3. Configure and update pinned packages feed only.
t0=$(date +%s)
cat > "$work_dir/feeds.conf" <<EOF
src-git packages ${OPENWRT_PACKAGES_FEED_REPO}^${OPENWRT_PACKAGES_FEED_COMMIT}
EOF
(cd "$work_dir" && ./scripts/feeds update packages)
actual_packages_commit=$(git -C "$work_dir/feeds/packages" rev-parse HEAD)
if [ "$actual_packages_commit" != "$OPENWRT_PACKAGES_FEED_COMMIT" ]; then
    printf 'FAIL: packages feed HEAD is %s, expected %s\n' \
        "$actual_packages_commit" "$OPENWRT_PACKAGES_FEED_COMMIT" >&2
    exit 1
fi
record_stage feeds "$t0"

# 4. Link optional download cache and apply configuration seed.
t0=$(date +%s)
if [ -n "$dl_dir" ]; then
    if [ -L "$work_dir/dl" ]; then
        rm -f "$work_dir/dl"
    elif [ -d "$work_dir/dl" ]; then
        cp -an "$work_dir/dl/." "$dl_dir/" 2>/dev/null || true
        rm -rf "$work_dir/dl"
    fi
    ln -s "$dl_dir" "$work_dir/dl"
fi

cp "$script_dir/config.seed" "$work_dir/.config"
(cd "$work_dir" && make defconfig)

# Verify seed invariants survived defconfig before spending time compiling.
require_config_y() {
    if ! grep -Fxq "${1}=y" "$work_dir/.config"; then
        printf 'FAIL: resolved .config is missing %s=y\n' "$1" >&2
        exit 1
    fi
}
forbid_config_y() {
    if grep -Fxq "${1}=y" "$work_dir/.config"; then
        printf 'FAIL: resolved .config unexpectedly enabled %s=y\n' "$1" >&2
        exit 1
    fi
}

require_config_y CONFIG_TARGET_ramips
require_config_y CONFIG_TARGET_ramips_mt76x8
require_config_y CONFIG_TARGET_ramips_mt76x8_DEVICE_onion_omega2p
require_config_y CONFIG_TARGET_ROOTFS_INITRAMFS
require_config_y CONFIG_PACKAGE_dropbear
require_config_y CONFIG_PACKAGE_wpa-supplicant-mbedtls

for forbidden_sym in \
    CONFIG_PACKAGE_dnsmasq \
    CONFIG_PACKAGE_dnsmasq-full \
    CONFIG_PACKAGE_odhcpd \
    CONFIG_PACKAGE_odhcpd-ipv6only \
    CONFIG_PACKAGE_wpad-basic-mbedtls \
    CONFIG_PACKAGE_wpad-basic \
    CONFIG_PACKAGE_wpad-mini \
    CONFIG_PACKAGE_wpad-mbedtls \
    CONFIG_PACKAGE_hostapd \
    CONFIG_PACKAGE_hostapd-basic-mbedtls \
    CONFIG_PACKAGE_luci \
    CONFIG_PACKAGE_uhttpd \
    CONFIG_PACKAGE_ppp \
    CONFIG_PACKAGE_firewall4 \
    CONFIG_PACKAGE_python3 \
    CONFIG_PACKAGE_python3-base \
    CONFIG_PACKAGE_python3-light
do
    forbid_config_y "$forbidden_sym"
done

# Stage default rootfs files cleanly and enforce shadow permissions.
rm -rf "$work_dir/files"
cp -a "$script_dir/files" "$work_dir/files"
chmod 0600 "$work_dir/files/etc/shadow"
record_stage configure "$t0"

# 5. Download upstream sources (SHA-256 verified by OpenWrt Makefiles).
t0=$(date +%s)
printf '==> Downloading upstream sources (-j%s)\n' "$jobs"
(cd "$work_dir" && make -j"$jobs" download "${make_opts[@]}")
record_stage download "$t0"

# 6. Build host tools, cross-toolchain, kernel, packages, and images.
t0=$(date +%s)
printf '==> Building OpenWrt host tools (-j%s)\n' "$jobs"
(cd "$work_dir" && make -j"$jobs" tools/install "${make_opts[@]}")
record_stage tools "$t0"

t0=$(date +%s)
printf '==> Building OpenWrt MIPS cross-toolchain (-j%s)\n' "$jobs"
(cd "$work_dir" && make -j"$jobs" toolchain/install "${make_opts[@]}")
record_stage toolchain "$t0"

t0=$(date +%s)
printf '==> Building kernel, packages, rootfs, and images (-j%s)\n' "$jobs"
(cd "$work_dir" && make -j"$jobs" DISABLED_SERVICES="dropbear" "${make_opts[@]}")
record_stage world "$t0"

# 7. Run mandatory post-build audits on the finished rootfs and manifest.
t0=$(date +%s)
rootfs_dir="$work_dir/build_dir/target-mipsel_24kc_musl/root-ramips"
target_bin_dir="$work_dir/bin/targets/ramips/mt76x8"

if [ ! -d "$rootfs_dir" ]; then
    printf 'FAIL: finished rootfs directory not found: %s\n' "$rootfs_dir" >&2
    exit 1
fi
if [ ! -d "$target_bin_dir" ]; then
    printf 'FAIL: target output directory not found: %s\n' "$target_bin_dir" >&2
    exit 1
fi

shopt -s nullglob
manifests=("$target_bin_dir"/*onion_omega2p*.manifest)
images=("$target_bin_dir"/*onion_omega2p*.bin)
shopt -u nullglob

if [ "${#manifests[@]}" -ne 1 ]; then
    printf 'FAIL: expected 1 onion_omega2p manifest in %s, found %d\n' \
        "$target_bin_dir" "${#manifests[@]}" >&2
    exit 1
fi
if [ "${#images[@]}" -eq 0 ]; then
    printf 'FAIL: no onion_omega2p image binaries found in %s\n' "$target_bin_dir" >&2
    exit 1
fi
manifest_file=${manifests[0]}

printf '==> Checking finished rootfs and manifest for Python\n'
bash "$script_dir/check-no-python.sh" --rootfs "$rootfs_dir" --manifest "$manifest_file"

printf '==> Checking image policy (SSH, root password, client-only networking)\n'
bash "$script_dir/check-image-policy.sh" --rootfs "$rootfs_dir" --manifest "$manifest_file"
record_stage checks "$t0"

# 8. Collect artifacts and write SHA256SUMS.
rm -rf "$output_dir"
mkdir -p "$output_dir"
cp -- "${images[@]}" "$manifest_file" "$output_dir/"
cp -- "$work_dir/.config" "$output_dir/openwrt.config"

deneb_commit=$(git -C "$repo_root" rev-parse HEAD 2>/dev/null || echo unknown)
total_seconds=$(( $(date +%s) - build_start ))
{
    printf 'deneb_commit=%s\n' "$deneb_commit"
    printf 'openwrt_tag=%s\n' "$OPENWRT_TAG"
    printf 'openwrt_commit=%s\n' "$OPENWRT_COMMIT"
    printf 'openwrt_packages_feed_commit=%s\n' "$OPENWRT_PACKAGES_FEED_COMMIT"
    printf 'disabled_services=dropbear\n'
    cat "$timings_file"
    printf 'total_seconds=%d\n' "$total_seconds"
} > "$output_dir/build-metadata.txt"

(
    cd "$output_dir"
    sums_tmp=$(mktemp)
    trap 'rm -f "$sums_tmp"' EXIT
    LC_ALL=C sha256sum -- * > "$sums_tmp"
    chmod 0644 "$sums_tmp"
    mv "$sums_tmp" SHA256SUMS
    sha256sum --check SHA256SUMS
)

printf '==> Build complete in %ds. Artifacts in %s:\n' "$total_seconds" "$output_dir"
ls -lh "$output_dir"
