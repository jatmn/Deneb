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
#   --host-cache DIR   Optional directory holding an archive of the built host
#                      tools and cross-toolchain; reused when it matches this
#                      build, created after the toolchain stage otherwise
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
host_cache_dir=''
jobs=$(nproc 2>/dev/null || echo 1)
clean_work=0
verbose=0

usage() {
    cat >&2 <<'EOF'
usage: image/build.sh [OPTIONS]
  --work-dir DIR     OpenWrt checkout/build directory (default: <repo>/build/openwrt)
  --output-dir DIR   Output directory for images and checksums (default: <repo>/build/image)
  --dl-dir DIR       Optional OpenWrt tarball download cache directory
  --host-cache DIR   Optional directory holding an archive of the built host
                     tools and cross-toolchain; reused when it matches this
                     build, created after the toolchain stage otherwise
  --jobs N           Parallel make jobs (default: nproc)
  --clean            Delete any existing --work-dir before fetching
  --verbose          Pass V=s to OpenWrt make
EOF
    exit 2
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        --work-dir)
            if [ "$#" -lt 2 ] || [ -z "$2" ]; then usage; fi
            work_dir=$2
            shift 2
            ;;
        --output-dir)
            if [ "$#" -lt 2 ] || [ -z "$2" ]; then usage; fi
            output_dir=$2
            shift 2
            ;;
        --dl-dir)
            if [ "$#" -lt 2 ] || [ -z "$2" ]; then usage; fi
            dl_dir=$2
            shift 2
            ;;
        --host-cache)
            if [ "$#" -lt 2 ] || [ -z "$2" ]; then usage; fi
            host_cache_dir=$2
            shift 2
            ;;
        --jobs)
            if [ "$#" -lt 2 ] || [ -z "$2" ]; then usage; fi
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

for tool in git make patch readelf strings sha256sum rsync find awk grep realpath flock tar; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf 'FAIL: required host tool is missing: %s\n' "$tool" >&2
        exit 1
    fi
done

is_same_or_ancestor() {
    local candidate=$1 target=$2
    [ "$candidate" = "/" ] || [ "$candidate" = "$target" ] || [ "${target#"$candidate"/}" != "$target" ]
}

check_managed_dir() {
    local label=$1 path=$2
    if is_same_or_ancestor "$path" "$repo_root"; then
        printf 'FAIL: %s (%s) must not be /, the repository root, or an ancestor of %s\n' \
            "$label" "$path" "$repo_root" >&2
        exit 1
    fi
    if [ -n "${HOME:-}" ] && [ "$path" = "$HOME" ]; then
        printf 'FAIL: %s (%s) must not be HOME\n' "$label" "$path" >&2
        exit 1
    fi
}

work_dir=$(realpath -m -- "$work_dir")
output_dir=$(realpath -m -- "$output_dir")
check_managed_dir "--work-dir" "$work_dir"
check_managed_dir "--output-dir" "$output_dir"
if is_same_or_ancestor "$work_dir" "$output_dir" || is_same_or_ancestor "$output_dir" "$work_dir"; then
    printf 'FAIL: --work-dir (%s) and --output-dir (%s) must not overlap\n' "$work_dir" "$output_dir" >&2
    exit 1
fi

mkdir -p "$(dirname -- "$work_dir")" "$(dirname -- "$output_dir")"
if [ -n "$dl_dir" ]; then
    dl_dir=$(realpath -m -- "$dl_dir")
    mkdir -p "$dl_dir"
fi
if [ -n "$host_cache_dir" ]; then
    host_cache_dir=$(realpath -m -- "$host_cache_dir")
    check_managed_dir "--host-cache" "$host_cache_dir"
    if is_same_or_ancestor "$work_dir" "$host_cache_dir" || is_same_or_ancestor "$host_cache_dir" "$work_dir"; then
        printf 'FAIL: --work-dir (%s) and --host-cache (%s) must not overlap\n' "$work_dir" "$host_cache_dir" >&2
        exit 1
    fi
    mkdir -p "$host_cache_dir"
fi

# Serialize concurrent builds targeting the same work or output directory.
work_lock="${work_dir}.lock"
output_lock="${output_dir}.lock"
exec 8>"$work_lock"
if ! flock -n 8; then
    printf 'FAIL: another image build is already using --work-dir %s (lock: %s)\n' "$work_dir" "$work_lock" >&2
    exit 1
fi
exec 9>"$output_lock"
if ! flock -n 9; then
    printf 'FAIL: another image build is already using --output-dir %s (lock: %s)\n' "$output_dir" "$output_lock" >&2
    exit 1
fi
if [ -n "$host_cache_dir" ]; then
    host_cache_lock="${host_cache_dir}.lock"
    exec 7>"$host_cache_lock"
    if ! flock -n 7; then
        printf 'FAIL: another image build is already using --host-cache %s (lock: %s)\n' "$host_cache_dir" "$host_cache_lock" >&2
        exit 1
    fi
fi

if [ "$clean_work" -eq 1 ] && [ -e "$work_dir" ]; then
    rm -rf -- "$work_dir"
fi

build_start=$(date +%s)
timings_file=$(mktemp)
stage_dir=''
host_cache_tmp=''
cleanup() {
    rm -f "$timings_file"
    if [ -n "$host_cache_tmp" ]; then
        rm -f "$host_cache_tmp" "$host_cache_tmp.id"
    fi
    if [ -n "$stage_dir" ] && [ -d "$stage_dir" ]; then
        rm -rf "$stage_dir"
    fi
}
trap cleanup EXIT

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

# Note now, before any OpenWrt make runs, whether this work directory already
# holds built host tools.
host_tools_source=built
if [ -d "$work_dir/staging_dir/host/stamp" ]; then
    host_tools_source=work-dir
fi

# 3. Configure and update pinned packages feed only.
# Piece 1 does not install feed packages yet (lighttpd comes in piece 6), but
# fetching and asserting OPENWRT_PACKAGES_FEED_COMMIT now verifies the feed pin
# from a clean checkout.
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
        rsync -a --ignore-existing "$work_dir/dl/" "$dl_dir/"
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
# The host tools archive depends on CONFIG_AUTOREMOVE: it reduces the tool
# build directories to their stamp files and names those stamps after the
# content of the sources, not after file times.
require_config_y CONFIG_AUTOREMOVE

for forbidden_sym in \
    CONFIG_TARGET_ROOTFS_SQUASHFS \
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

# 4b. Reuse built host tools and cross-toolchain from --host-cache.
#
# The archive holds what the tools and toolchain stages leave behind: their
# install trees under staging_dir/ and their stamp files under build_dir/.
# OpenWrt then skips both stages the same way it skips them in a work
# directory that was built before. scripts/ext-tools.sh is OpenWrt's own
# helper for this: it makes the restored stamps newer than the fresh checkout.
#
# An archive is used only when it was made from the same inputs. The identity
# below names them: the OpenWrt commit and the patches; the host system, its
# compiler and its C library, which build the tools; the options of the
# resolved configuration that select or configure the toolchain; and the work
# directory, because the built tools contain absolute paths. Anything else is
# ignored and replaced after the toolchain stage.
host_cache_archive=''
host_cache_id_file=''
host_cache_id=''
if [ -n "$host_cache_dir" ]; then
    t0=$(date +%s)
    host_cache_archive="$host_cache_dir/host-tools.tar"
    host_cache_id_file="$host_cache_dir/host-tools.id"
    shopt -s nullglob
    patch_names=("$script_dir"/patches/*.patch)
    shopt -u nullglob
    if [ "${#patch_names[@]}" -gt 0 ]; then
        patches_sha256=$(cd "$script_dir/patches" && LC_ALL=C sha256sum -- *.patch | sha256sum | awk '{print $1}')
    else
        patches_sha256=none
    fi
    # shellcheck source=/dev/null
    host_os=$( (. /etc/os-release 2>/dev/null && printf '%s-%s' "${ID:-unknown}" "${VERSION_ID:-unknown}") || printf unknown)
    host_cc=$(gcc -dumpfullversion 2>/dev/null || printf unknown)
    host_libc=$(getconf GNU_LIBC_VERSION 2>/dev/null || printf unknown)
    # Architecture, C library, compiler, binutils, kernel version (for the
    # kernel headers), hardening, and the build-tree options the restore
    # depends on. Package, kernel-configuration, device and image-format
    # options are left out: they do not reach the tools or the toolchain.
    toolchain_config_sha256=$(grep -E \
        '^CONFIG_(ARCH|CPU_TYPE|CPU_SUBTYPE|TARGET_BOARD|TARGET_SUBTARGET|TARGET_ARCH_PACKAGES|TARGET_OPTIMIZATION|TARGET_SUFFIX|EXTRA_OPTIMIZATION|EXTRA_[A-Z0-9_]+_CONFIG_OPTIONS|LINUX_[0-9_]+|GCC_[A-Za-z0-9_]+|BINUTILS_[A-Za-z0-9_]+|LIBC[A-Za-z0-9_]*|USE_[A-Za-z0-9_]+|MUSL_[A-Za-z0-9_]+|GLIBC_[A-Za-z0-9_]+|GDB[A-Za-z0-9_]*|SOFT_FLOAT|SSP_SUPPORT|PKG_[A-Za-z0-9_]+|TOOLCHAIN[A-Za-z0-9_]*|EXTERNAL_TOOLCHAIN[A-Za-z0-9_]*|NATIVE_TOOLCHAIN|BPF_TOOLCHAIN[A-Za-z0-9_]*|DEVEL|AUTOREBUILD|AUTOREMOVE|CCACHE[A-Za-z0-9_]*|BUILD_SUFFIX|HOST_[A-Za-z0-9_]+)=' \
        "$work_dir/.config" | LC_ALL=C sort | sha256sum | awk '{print $1}')
    host_cache_id=$(printf 'format=1\nopenwrt_commit=%s\npatches_sha256=%s\ntoolchain_config_sha256=%s\nhost_os=%s\nhost_arch=%s\nhost_cc=%s\nhost_libc=%s\nwork_dir=%s\n' \
        "$OPENWRT_COMMIT" "$patches_sha256" "$toolchain_config_sha256" "$host_os" "$(uname -m)" \
        "$host_cc" "$host_libc" "$work_dir")

    if [ "$host_tools_source" = work-dir ]; then
        printf '==> Work directory already holds host tools; not restoring %s\n' "$host_cache_archive"
    elif [ ! -f "$host_cache_archive" ] || [ ! -f "$host_cache_id_file" ]; then
        printf '==> No host tools archive in %s; it is created after the toolchain stage\n' "$host_cache_dir"
    elif [ "$(cat "$host_cache_id_file")" != "$host_cache_id" ]; then
        printf '==> Ignoring %s: it was made for a different build\n' "$host_cache_archive"
        printf '    archive:\n%s\n    this build:\n%s\n' "$(sed 's/^/      /' "$host_cache_id_file")" "$(printf '%s\n' "$host_cache_id" | sed 's/^/      /')"
    else
        printf '==> Restoring host tools and cross-toolchain from %s\n' "$host_cache_archive"
        tar -C "$work_dir" -xf "$host_cache_archive"
        (cd "$work_dir" && ./scripts/ext-tools.sh --refresh)
        shopt -s nullglob
        restored_toolchains=("$work_dir"/staging_dir/toolchain-*)
        shopt -u nullglob
        if [ "${#restored_toolchains[@]}" -eq 0 ]; then
            printf 'FAIL: %s holds no cross-toolchain\n' "$host_cache_archive" >&2
            exit 1
        fi
        for toolchain_staging in "${restored_toolchains[@]}"; do
            toolchain_name=${toolchain_staging##*/}
            (cd "$work_dir" && ./scripts/ext-tools.sh \
                --host-build-dir "build_dir/$toolchain_name" \
                --host-staging-dir-stamp "staging_dir/$toolchain_name/stamp" \
                --refresh)
        done
        host_tools_source=host-cache
    fi
    record_stage host_cache_restore "$t0"
fi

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

# 6b. Write the host tools archive for the next build, unless this build used one.
if [ -n "$host_cache_dir" ] && [ "$host_tools_source" != host-cache ]; then
    t0=$(date +%s)
    shopt -s nullglob
    toolchain_build_dirs=("$work_dir"/build_dir/toolchain-*)
    toolchain_staging_dirs=("$work_dir"/staging_dir/toolchain-*)
    shopt -u nullglob
    if [ ! -d "$work_dir/build_dir/host" ] || [ ! -d "$work_dir/staging_dir/host/stamp" ] ||
        [ "${#toolchain_build_dirs[@]}" -eq 0 ] || [ "${#toolchain_staging_dirs[@]}" -eq 0 ]; then
        printf 'FAIL: host tools or cross-toolchain directories are missing in %s\n' "$work_dir" >&2
        exit 1
    fi
    printf '==> Writing host tools and cross-toolchain archive to %s\n' "$host_cache_archive"
    # A build that was stopped while it wrote the archive leaves its
    # temporary file behind. The lock on --host-cache means no other build
    # is writing here now.
    find "$host_cache_dir" -maxdepth 1 -type f -name '.host-tools.*' -delete
    host_cache_tmp=$(mktemp "$host_cache_dir/.host-tools.XXXXXX")
    # CONFIG_AUTOREMOVE has already reduced build_dir/host to stamp files.
    # OpenWrt switches that option off for most of the toolchain, so its
    # build directories still hold sources and objects. Nothing outside the
    # toolchain stage reads them; the archive takes only their stamp files and
    # the links next to them.
    (
        cd "$work_dir"
        printf '%s\0' build_dir/host staging_dir/host "${toolchain_staging_dirs[@]#"$work_dir"/}"
        find "${toolchain_build_dirs[@]#"$work_dir"/}" -mindepth 1 -maxdepth 2 \
            \( -type l -o \( -type f -name '.*' -empty \) \) -print0
    ) | tar -C "$work_dir" --null --files-from=- -cf "$host_cache_tmp"
    printf '%s\n' "$host_cache_id" > "$host_cache_tmp.id"
    # Remove the old identity first, so an interrupted update never leaves an
    # identity next to an archive it does not describe.
    rm -f "$host_cache_id_file"
    mv -f -- "$host_cache_tmp" "$host_cache_archive"
    mv -f -- "$host_cache_tmp.id" "$host_cache_id_file"
    host_cache_tmp=''
    record_stage host_cache_save "$t0"
fi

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
images=("$target_bin_dir"/*onion_omega2p*initramfs*.bin)
shopt -u nullglob

if [ "${#manifests[@]}" -ne 1 ]; then
    printf 'FAIL: expected 1 onion_omega2p manifest in %s, found %d\n' \
        "$target_bin_dir" "${#manifests[@]}" >&2
    exit 1
fi
if [ "${#images[@]}" -ne 1 ]; then
    printf 'FAIL: expected 1 onion_omega2p initramfs image in %s, found %d\n' \
        "$target_bin_dir" "${#images[@]}" >&2
    exit 1
fi
manifest_file=${manifests[0]}

printf '==> Checking finished rootfs and manifest for Python\n'
bash "$script_dir/check-no-python.sh" --rootfs "$rootfs_dir" --manifest "$manifest_file"

printf '==> Checking image policy (SSH, root password, client-only networking)\n'
bash "$script_dir/check-image-policy.sh" --rootfs "$rootfs_dir" --manifest "$manifest_file"
record_stage checks "$t0"

# 8. Stage artifacts, verify checksums, then swap staged directory into output_dir.
stage_dir=$(mktemp -d "$(dirname -- "$output_dir")/.image-stage.XXXXXX")
cp -- "${images[@]}" "$manifest_file" "$stage_dir/"
cp -- "$work_dir/.config" "$stage_dir/openwrt.config"

deneb_commit=$(git -C "$repo_root" rev-parse HEAD 2>/dev/null || echo unknown)
deneb_worktree_dirty=false
if [ "$deneb_commit" != "unknown" ]; then
    if [ -n "$(git -C "$repo_root" status --porcelain -- image/)" ]; then
        deneb_commit="${deneb_commit}-dirty"
        deneb_worktree_dirty=true
    fi
fi

total_seconds=$(( $(date +%s) - build_start ))
{
    printf 'deneb_commit=%s\n' "$deneb_commit"
    printf 'deneb_worktree_dirty=%s\n' "$deneb_worktree_dirty"
    printf 'openwrt_tag=%s\n' "$OPENWRT_TAG"
    printf 'openwrt_commit=%s\n' "$OPENWRT_COMMIT"
    printf 'openwrt_packages_feed_commit=%s\n' "$OPENWRT_PACKAGES_FEED_COMMIT"
    printf 'disabled_services=dropbear\n'
    printf 'host_tools_source=%s\n' "$host_tools_source"
    cat "$timings_file"
    printf 'total_seconds=%d\n' "$total_seconds"
} > "$stage_dir/build-metadata.txt"

(
    cd "$stage_dir"
    sums_tmp=$(mktemp)
    trap 'rm -f "$sums_tmp"' EXIT
    LC_ALL=C sha256sum -- * > "$sums_tmp"
    chmod 0644 "$sums_tmp"
    mv "$sums_tmp" SHA256SUMS
    sha256sum --check SHA256SUMS
)

chmod 0755 "$stage_dir"
rm -rf -- "$output_dir"
mv -- "$stage_dir" "$output_dir"
stage_dir=''

printf '==> Build complete in %ds. Artifacts in %s:\n' "$total_seconds" "$output_dir"
ls -lh "$output_dir"
