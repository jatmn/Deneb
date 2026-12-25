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
#   --dl-dir DIR       Optional OpenWrt tarball download cache directory, outside --work-dir
#   --host-cache DIR   Optional directory holding an archive of the built host
#                      tools and cross-toolchain; reused when it matches this
#                      build, created after the toolchain stage otherwise
#   --build-cache DIR  Optional directory holding an archive of a finished
#                      build tree; a build that built everything writes it
#                      once its checks pass
#   --incremental      Start from the archive in --build-cache when it matches
#                      this build, and rebuild only what changed
#   --stock-ram-verifier  Build the separate Step 2 read-only diagnostic
#   --jobs N           Parallel make jobs (default: nproc)
#   --clean            Delete any existing --work-dir before fetching
#   --verbose          Pass V=s to OpenWrt make
#
# Environment:
#   DENEB_RELEASE_VERSION  MAJOR.MINOR.PATCH for a release build from a clean
#                      checkout at vMAJOR.MINOR.PATCH. Unset or empty: a test
#                      build named 0.0.0-test+COMMIT12.

set -euo pipefail

# The image must not depend on the caller's umask. git gives the files of
# the OpenWrt checkout the modes the umask allows, and OpenWrt copies some of
# them into the root filesystem as they are. Under umask 002 those files
# are writable by their group in the image. image/check-build-host.sh
# checks the finished root filesystem. Files staged from a Deneb checkout
# with changes keep that checkout's modes, so staging sets them again.
umask 022

script_dir=$(cd -- "$(dirname -- "$0")" && pwd)
repo_root=$(cd -- "$script_dir/.." && pwd)

# Capture both revisions before loading the pins or staging build inputs.
export GIT_NO_REPLACE_OBJECTS=1
deneb_commit=$(git -C "$repo_root" rev-parse --verify HEAD)
lvgl_commit=$(git -C "$repo_root" rev-parse --verify "$deneb_commit:ui/lib/lvgl")

work_dir="$repo_root/build/openwrt"
output_dir="$repo_root/build/image"
dl_dir=''
host_cache_dir=''
build_cache_dir=''
incremental=0
stock_ram_verifier=0
interactive_ram=0
ethernet_ram=0
install_candidate=0
installed_rootfs=0
installed_layout=0
install_image=0
release_check=0
controller_repair=0
avr_probe=0
avr_program=0
jobs=$(nproc 2>/dev/null || echo 1)
clean_work=0
verbose=0

usage() {
    cat >&2 <<'EOF'
usage: image/build.sh [OPTIONS]
  --work-dir DIR     OpenWrt checkout/build directory (default: <repo>/build/openwrt)
  --output-dir DIR   Output directory for images and checksums (default: <repo>/build/image)
  --dl-dir DIR       Optional OpenWrt tarball download cache directory, outside --work-dir
  --host-cache DIR   Optional directory holding an archive of the built host
                     tools and cross-toolchain; reused when it matches this
                     build, created after the toolchain stage otherwise
  --build-cache DIR  Optional directory holding an archive of a finished
                     build tree; a build that built everything writes it
                     once its checks pass
  --incremental      Start from the archive in --build-cache when it matches
                     this build, and rebuild only what changed
  --avr-probe        Full build for supervised controller readback only
  --avr-program      Full build for supervised stock controller programming
  --install-candidate  Full interactive preview plus a read-only SquashFS candidate
  --installed-rootfs  Build the installed services as a filesystem archive only
  --installed-layout  Check firmware fit and both signed formats without exporting them
  --install-image     The installed layout with a writable firmware partition.
                      Exports the image a supervised install would write
  --release-check     Enable manual stable version checks in either installed profile
  --controller-repair  Test builds only, installed profiles only: let the first
                      boot write the carried firmware to a motion controller
                      that holds other firmware. Not proven on a printer
  --interactive-ram  Full build with interactive menus and a read-only Web dashboard
  --ethernet-ram     Separate interactive RAM preview with wired DHCP at boot
  --stock-ram-verifier  Build the Step 2 diagnostic in a fresh work directory
                        without --incremental or --build-cache
  --jobs N           Parallel make jobs (default: nproc)
  --clean            Delete any existing --work-dir before fetching
  --verbose          Pass V=s to OpenWrt make
Set DENEB_RELEASE_VERSION=MAJOR.MINOR.PATCH at the matching vMAJOR.MINOR.PATCH tag.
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
        --build-cache)
            if [ "$#" -lt 2 ] || [ -z "$2" ]; then usage; fi
            build_cache_dir=$2
            shift 2
            ;;
        --incremental)
            incremental=1
            shift
            ;;
        --avr-program)
            avr_program=1
            shift
            ;;
        --avr-probe)
            avr_probe=1
            shift
            ;;
        --install-candidate)
            install_candidate=1
            shift
            ;;
        --installed-rootfs)
            installed_rootfs=1
            shift
            ;;
        --installed-layout)
            installed_layout=1
            shift
            ;;
        --install-image)
            install_image=1
            shift
            ;;
        --release-check)
            release_check=1
            shift
            ;;
        --controller-repair)
            controller_repair=1
            shift
            ;;
        --interactive-ram)
            interactive_ram=1
            shift
            ;;
        --ethernet-ram)
            ethernet_ram=1
            shift
            ;;
        --stock-ram-verifier)
            stock_ram_verifier=1
            shift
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

# Reuse all interactive preview restrictions, including the fresh tree
# and target-cache exclusion.
if (( interactive_ram + install_candidate + ethernet_ram + installed_rootfs + installed_layout + install_image > 1 )); then
    echo 'FAIL: select only one image profile' >&2
    exit 2
fi
# The installable image is the installed layout with one partition writable.
if (( install_image )); then installed_layout=1; fi
if (( installed_layout )); then installed_rootfs=1; fi
if (( release_check && !installed_rootfs )); then
    echo 'FAIL: --release-check requires --installed-rootfs, --installed-layout or --install-image' >&2
    exit 2
fi
if (( controller_repair && !installed_rootfs )); then
    echo 'FAIL: --controller-repair requires --installed-rootfs, --installed-layout or --install-image' >&2
    exit 2
fi
if (( controller_repair )) && [[ -n ${DENEB_RELEASE_VERSION-} ]]; then
    echo 'FAIL: --controller-repair is for test builds, never for a release' >&2
    exit 2
fi
if (( install_candidate || ethernet_ram )); then
    interactive_ram=1
fi
if (( avr_program )) && { (( avr_probe || interactive_ram || installed_rootfs || stock_ram_verifier || incremental )) || [[ -n $build_cache_dir ]]; }; then
    echo 'FAIL: --avr-program needs a full build without another diagnostic profile or target cache' >&2
    exit 1
fi
if (( avr_probe )) && { (( interactive_ram || installed_rootfs || stock_ram_verifier || incremental )) || [[ -n $build_cache_dir ]]; }; then
    echo 'FAIL: --avr-probe needs a full build without another diagnostic profile or target cache' >&2
    exit 1
fi
if (( interactive_ram || installed_rootfs )) && { (( stock_ram_verifier || incremental )) || [[ -n $build_cache_dir ]]; }; then
    profile=--interactive-ram
    if (( installed_rootfs )); then profile=--installed-rootfs; fi
    if (( installed_layout )); then profile=--installed-layout; fi
    if (( install_image )); then profile=--install-image; fi
    if (( ethernet_ram )); then profile=--ethernet-ram; fi
    if (( install_candidate )); then profile=--install-candidate; fi
    echo "FAIL: $profile needs a full build without a target cache or stock verifier" >&2
    exit 2
fi
if [ "$stock_ram_verifier" -eq 1 ] && { [ "$incremental" -eq 1 ] || [ -n "$build_cache_dir" ]; }; then
    printf 'FAIL: --stock-ram-verifier needs a full build without a target cache\n' >&2
    exit 2
fi
if [ "$incremental" -eq 1 ] && [ -z "$build_cache_dir" ]; then
    printf 'FAIL: --incremental needs --build-cache DIR\n' >&2
    exit 2
fi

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

# Check the actual signing operation before the long build. No key is saved.
if (( installed_layout )) && ! openssl genpkey -algorithm ED25519 |
    openssl pkeyutl -sign -rawin -inkey /dev/stdin -in "$script_dir/config.seed" >/dev/null; then
    echo 'FAIL: --installed-layout requires OpenSSL 3 with Ed25519 signing support' >&2
    exit 1
fi
for tool in git make patch readelf strings sha256sum rsync find awk grep realpath flock tar od cmp tail stat jq cc; do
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
    # --clean deletes the work directory, and every build removes what an
    # earlier one left untracked in it. Downloads kept there would be lost.
    if is_same_or_ancestor "$work_dir" "$dl_dir"; then
        printf 'FAIL: --dl-dir (%s) must not be --work-dir (%s) or inside it\n' "$dl_dir" "$work_dir" >&2
        exit 1
    fi
    mkdir -p "$dl_dir"
fi
if [ -n "$host_cache_dir" ]; then
    host_cache_dir=$(realpath -m -- "$host_cache_dir")
    check_managed_dir "--host-cache" "$host_cache_dir"
    if is_same_or_ancestor "$work_dir" "$host_cache_dir" || is_same_or_ancestor "$host_cache_dir" "$work_dir"; then
        printf 'FAIL: --work-dir (%s) and --host-cache (%s) must not overlap\n' "$work_dir" "$host_cache_dir" >&2
        exit 1
    fi
    # The finished outputs replace --output-dir as a whole.
    if is_same_or_ancestor "$output_dir" "$host_cache_dir" || is_same_or_ancestor "$host_cache_dir" "$output_dir"; then
        printf 'FAIL: --output-dir (%s) and --host-cache (%s) must not overlap\n' "$output_dir" "$host_cache_dir" >&2
        exit 1
    fi
    mkdir -p "$host_cache_dir"
fi
if [ -n "$build_cache_dir" ]; then
    build_cache_dir=$(realpath -m -- "$build_cache_dir")
    check_managed_dir "--build-cache" "$build_cache_dir"
    if is_same_or_ancestor "$work_dir" "$build_cache_dir" || is_same_or_ancestor "$build_cache_dir" "$work_dir"; then
        printf 'FAIL: --work-dir (%s) and --build-cache (%s) must not overlap\n' "$work_dir" "$build_cache_dir" >&2
        exit 1
    fi
    if is_same_or_ancestor "$output_dir" "$build_cache_dir" || is_same_or_ancestor "$build_cache_dir" "$output_dir"; then
        printf 'FAIL: --output-dir (%s) and --build-cache (%s) must not overlap\n' "$output_dir" "$build_cache_dir" >&2
        exit 1
    fi
    # Each directory has its own lock file next to it.
    if [ -n "$host_cache_dir" ] && [ "$host_cache_dir" = "$build_cache_dir" ]; then
        printf 'FAIL: --host-cache and --build-cache (%s) must be different directories\n' "$build_cache_dir" >&2
        exit 1
    fi
    mkdir -p "$build_cache_dir"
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
if [ -n "$build_cache_dir" ]; then
    build_cache_lock="${build_cache_dir}.lock"
    exec 6>"$build_cache_lock"
    if ! flock -n 6; then
        printf 'FAIL: another image build is already using --build-cache %s (lock: %s)\n' "$build_cache_dir" "$build_cache_lock" >&2
        exit 1
    fi
fi

if [ "$clean_work" -eq 1 ] && [ -e "$work_dir" ]; then
    rm -rf -- "$work_dir"
fi

if [[ -e $work_dir/.deneb-avr-probe ]] || { (( avr_probe || avr_program )) && [[ -d $work_dir/build_dir ]]; }; then
    echo 'FAIL: use a fresh work directory or --clean for an AVR diagnostic' >&2
    exit 1
fi
if [[ -e $work_dir/.deneb-installed-rootfs ]] || { (( installed_rootfs )) && [[ -d $work_dir/build_dir ]]; }; then
    echo 'FAIL: use a fresh work directory or --clean for the installed filesystem' >&2
    exit 1
fi
if [[ -d $work_dir/build_dir ]] && { (( interactive_ram )) || [[ -f $work_dir/.deneb-interactive-ram ]]; }; then
    echo 'FAIL: use a fresh work directory or --clean across the interactive RAM boundary' >&2
    exit 1
fi
# A reset of the OpenWrt checkout leaves untracked overlays in place.
ramips="$work_dir/target/linux/ramips"
stock_patch="$ramips/patches-6.12/952-deneb-stock.patch"
stock_header="$ramips/files/arch/mips/kernel/deneb-stock.h"
if [ -e "$stock_patch" ] || [ -e "$stock_header" ] ||
   { [ "$stock_ram_verifier" -eq 1 ] && [ -e "$work_dir/build_dir" ]; }; then
    printf 'FAIL: use a fresh work directory or --clean for the stock RAM verifier boundary\n' >&2
    exit 1
fi

# Take clean inputs from Git once. Later checkout changes cannot mix
# revisions of patches, packages, artwork, build helpers or notices.
snapshot=$(mktemp -d)
trap 'rm -rf -- "$snapshot"' EXIT
deneb_worktree_dirty=false
checkout=$repo_root
source_changes=$(bash "$script_dir/source-tree.sh" status "$repo_root" "$deneb_commit")
stage_args=()
if [[ -n $source_changes ]]; then
    bash "$script_dir/stage-packages.sh" --check-local
    deneb_worktree_dirty=true
    deneb_commit="${deneb_commit}-dirty"
else
    git -C "$checkout" cat-file blob "$deneb_commit:image/source-tree.sh" > "$snapshot/source-tree.sh"
    bash "$snapshot/source-tree.sh" snapshot "$checkout" "$deneb_commit" | tar -xf - -C "$snapshot"
    repo_root="$snapshot/deneb"
    script_dir="$repo_root/image"
fi
# shellcheck source=image/openwrt-pin.sh
. "$script_dir/openwrt-pin.sh"
# shellcheck source=image/build-archives.sh
. "$script_dir/build-archives.sh"
# shellcheck source=image/version.sh
. "$script_dir/version.sh"
# One version for every program, the image's version file, signed metadata
# and the build outputs. Refuse a bad DENEB_RELEASE_VERSION before building.
deneb_version=$(deneb_version_resolve "${DENEB_RELEASE_VERSION-}" "${deneb_commit%-dirty}" "$deneb_worktree_dirty")
deneb_release_tag=$(deneb_version_tag "$deneb_version" "$deneb_commit" "$checkout")
printf '==> Deneb version %s\n' "$deneb_version"

# A restore from --host-cache or --build-cache that was stopped leaves stamp
# files without the files they stand for. OpenWrt would take such a work
# directory for a built one.
if archive_extract_unfinished "$work_dir"; then
    printf 'FAIL: an earlier build stopped while it restored an archive into %s\n' "$work_dir" >&2
    printf '      Run again with --clean, or delete that directory.\n' >&2
    exit 1
fi

if [[ $deneb_worktree_dirty == false ]]; then
    if [[ ! -f $checkout/ui/lib/lvgl/lvgl.h ]]; then
        echo 'Initialize the pinned UI dependency with git submodule update --init ui/lib/lvgl' >&2
        exit 1
    fi
    mkdir -p "$repo_root/ui/lib/lvgl"
    git -C "$checkout/ui/lib/lvgl" archive "$lvgl_commit" src '*.h' LICENCE.txt |
        tar -xf - -C "$repo_root/ui/lib/lvgl"
    stage_args+=("$deneb_version")
fi

build_start=$(date +%s)
timings_file=$(mktemp)
stage_dir=''
cleanup() {
    rm -rf -- "$snapshot"
    rm -f "$timings_file"
    if [ -n "$host_cache_dir" ] && [ -d "$host_cache_dir" ]; then
        archive_discard_partial "$host_cache_dir" host-tools
    fi
    if [ -n "$build_cache_dir" ] && [ -d "$build_cache_dir" ]; then
        archive_discard_partial "$build_cache_dir" build-tree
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
work_dir_checkout "$work_dir" "$OPENWRT_COMMIT"
actual_commit=$(git -C "$work_dir" rev-parse HEAD)
if [ "$actual_commit" != "$OPENWRT_COMMIT" ]; then
    printf 'FAIL: OpenWrt HEAD is %s, expected %s\n' "$actual_commit" "$OPENWRT_COMMIT" >&2
    exit 1
fi
record_stage fetch "$t0"

# 2. Apply Deneb OpenWrt patches in lexical order.
t0=$(date +%s)
work_dir_apply_patches "$work_dir" "$script_dir/patches" "$repo_root"
if [ "$stock_ram_verifier" -eq 1 ]; then
    install -Dm644 "$script_dir/stock-ram/952-deneb-stock.patch" "$stock_patch"
    install -Dm644 "$script_dir/stock-ram/deneb-stock.h" "$stock_header"
fi
record_stage patches "$t0"

# Note now, before any OpenWrt make runs, whether this work directory already
# holds built host tools.
host_tools_source=built
if [ -d "$work_dir/staging_dir/host/stamp" ]; then
    host_tools_source=work-dir
fi
# The same for the kernel and the packages. "built" will mean that this run
# built all of them from nothing, which is a full build.
target_build_source=built
shopt -s nullglob
existing_target_stamps=("$work_dir"/staging_dir/target-*/stamp)
shopt -u nullglob
if [ "${#existing_target_stamps[@]}" -gt 0 ]; then
    target_build_source=work-dir
fi

# 3. Verify the pinned feed before installing the upstream recipes.
t0=$(date +%s)
cat > "$work_dir/feeds.conf" <<EOF
src-git packages ${OPENWRT_PACKAGES_FEED_REPO}^${OPENWRT_PACKAGES_FEED_COMMIT}
EOF
# OpenWrt keeps a feed that it has fetched from the same address. Make the next
# build here fetch it again.
refetch_feed_next_time() { printf 'changed by Deneb\n' > "$work_dir/feeds/packages.tmp/location"; }
(cd "$work_dir" && ./scripts/feeds update packages) || { refetch_feed_next_time; exit 1; }
actual_packages_commit=$(git -C "$work_dir/feeds/packages" rev-parse HEAD)
if [ "$actual_packages_commit" != "$OPENWRT_PACKAGES_FEED_COMMIT" ]; then
    refetch_feed_next_time
    printf 'FAIL: packages feed HEAD is %s, expected %s\n' \
        "$actual_packages_commit" "$OPENWRT_PACKAGES_FEED_COMMIT" >&2
    exit 1
fi
(cd "$work_dir" && ./scripts/feeds install -p packages libzmq-nc lighttpd)
# lighttpd 1.4.85 still probes both PCRE libraries with with_pcre2=false.
# Disable the separate Meson selector and omit the two unused base modules.
lighttpd_recipe="$work_dir/feeds/packages/net/lighttpd/Makefile"
sed -i -e 's/-Dwith_pcre2=[$](if .*false)/-Dwith_pcre2=false -Dwith_pcre=disabled/' \
       -e 's/^BASE_MODULES:=dirlisting h2$/BASE_MODULES:=/' "$lighttpd_recipe"
grep -qF -- '-Dwith_pcre=disabled' "$lighttpd_recipe"
# Deneb's changes to lighttpd itself.
install -m 644 -t "${lighttpd_recipe%/*}/patches" "$script_dir"/patches/lighttpd/*.patch
# The next build here can be one of a revision without these changes.
refetch_feed_next_time
bash "$script_dir/stage-packages.sh" "$work_dir" "${stage_args[@]}"
staged_version=$(deneb_version_read "$work_dir/deneb-src/version") || staged_version=''
if [[ $staged_version != "$deneb_version" ]]; then
    printf 'FAIL: staged version %s, expected %s\n' "${staged_version:-none}" "$deneb_version" >&2
    exit 1
fi
profile_args=()
ramboot_args=()
if (( avr_probe || avr_program )); then
    touch "$work_dir/.deneb-avr-probe"
    avr_recipe="$work_dir/package/deneb/deneb-avr/Makefile"
    if (( avr_program )); then
        avr_mode=DENEB_AVR_PROGRAM_STOCK
        profile_args+=(--avr-program)
    else
        avr_mode=DENEB_AVR_PROBE_ONLY
        profile_args+=(--avr-probe)
    fi
    sed -i "s/^DENEB_AVR_MODE:=DENEB_AVR_INSPECT_ONLY$/DENEB_AVR_MODE:=$avr_mode/" "$avr_recipe"
    grep -Fxq "DENEB_AVR_MODE:=$avr_mode" "$avr_recipe"
    # Both manual profiles use the same GPIO 17 release level and ownership.
    ramboot_args+=(--avr-probe)
fi
if (( installed_rootfs )); then
    touch "$work_dir/.deneb-installed-rootfs"
    sed -i 's/^DENEB_INSTALLED:=OFF$/DENEB_INSTALLED:=ON/' "$work_dir/package/deneb/interactive.mk"
    grep -Fxq 'DENEB_INSTALLED:=ON' "$work_dir/package/deneb/interactive.mk"
    profile_args+=(--installed-rootfs)
    if (( release_check )); then
        sed -i 's/^override DENEB_STABLE_CHECK:=OFF$/override DENEB_STABLE_CHECK:=ON/' "$work_dir/package/deneb/interactive.mk"
        grep -Fxq 'override DENEB_STABLE_CHECK:=ON' "$work_dir/package/deneb/interactive.mk"
        profile_args+=(--release-check)
    fi
    if (( controller_repair )); then
        sed -i 's/^override DENEB_CONTROLLER_REPAIR:=OFF$/override DENEB_CONTROLLER_REPAIR:=ON/' "$work_dir/package/deneb/interactive.mk"
        grep -Fxq 'override DENEB_CONTROLLER_REPAIR:=ON' "$work_dir/package/deneb/interactive.mk"
        bash "$script_dir/panel-notice.sh" "$work_dir/package/deneb/deneb-avr/files"
        profile_args+=(--controller-repair)
    fi
elif (( interactive_ram )); then
    touch "$work_dir/.deneb-interactive-ram"
    sed -i 's/^DENEB_RAM_PREVIEW:=OFF$/DENEB_RAM_PREVIEW:=ON/' "$work_dir/package/deneb/interactive.mk"
    grep -Fxq 'DENEB_RAM_PREVIEW:=ON' "$work_dir/package/deneb/interactive.mk"
    if (( ethernet_ram )); then
        profile_args+=(--ethernet-ram)
        ramboot_args+=(--ethernet-ram)
    else
        profile_args+=(--interactive-ram)
    fi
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
if (( installed_rootfs )); then
    # Both installed profiles export the filesystem archive only.
    sed -i -e 's/^CONFIG_TARGET_ROOTFS_INITRAMFS=y$/# CONFIG_TARGET_ROOTFS_INITRAMFS is not set/' \
        -e 's/^CONFIG_TARGET_INITRAMFS_COMPRESSION_LZMA=y$/CONFIG_TARGET_ROOTFS_TARGZ=y/' "$work_dir/.config"
fi
if (( ethernet_ram || installed_rootfs )); then
    # Skip OpenWrt's temporary router address before netifd starts DHCP.
    # This affects Linux preinit only. Bootloader recovery is unchanged.
    printf '\nCONFIG_PREINITOPT=y\nCONFIG_TARGET_PREINIT_DISABLE_FAILSAFE=y\n' >> "$work_dir/.config"
fi
if (( ethernet_ram )); then
    # The supervised service sampler reads private memory from smaps_rollup.
    printf 'CONFIG_KERNEL_PROC_PAGE_MONITOR=y\n' >> "$work_dir/.config"
fi
if (( install_candidate || installed_layout )); then
    sed -i 's/^# CONFIG_TARGET_ROOTFS_SQUASHFS is not set$/CONFIG_TARGET_ROOTFS_SQUASHFS=y/' "$work_dir/.config"
fi
# With these empty, Linux records the build machine's user and host name
# and the image changes with the machine. Use OpenWrt's buildbot values.
kernel_identity=(CONFIG_KERNEL_BUILD_USER='"builder"' CONFIG_KERNEL_BUILD_DOMAIN='"buildhost"')
printf '\n%s\n' "${kernel_identity[@]}" >> "$work_dir/.config"
(cd "$work_dir" && make defconfig)
for option in "${kernel_identity[@]}"; do
    grep -Fxq -- "$option" "$work_dir/.config" || { echo "FAIL: resolved .config lacks $option" >&2; exit 1; }
done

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
require_config_y CONFIG_TARGET_ramips_mt76x8_DEVICE_ultimaker_um2-connect
if (( installed_rootfs )); then
    forbid_config_y CONFIG_TARGET_ROOTFS_INITRAMFS
    require_config_y CONFIG_TARGET_ROOTFS_TARGZ
    require_config_y CONFIG_PACKAGE_libuci
    require_config_y CONFIG_PACKAGE_uci
    # Installed UFP jobs stream the model through BusyBox unzip -p.
    forbid_config_y CONFIG_BUSYBOX_CUSTOM
    require_config_y CONFIG_BUSYBOX_DEFAULT_UNZIP
    require_config_y CONFIG_BUSYBOX_DEFAULT_FEATURE_UNZIP_CDF
else
    require_config_y CONFIG_TARGET_ROOTFS_INITRAMFS
    require_config_y CONFIG_TARGET_INITRAMFS_COMPRESSION_LZMA
fi
if (( ethernet_ram || installed_rootfs )); then
    require_config_y CONFIG_TARGET_PREINIT_DISABLE_FAILSAFE
    if (( ethernet_ram )); then require_config_y CONFIG_KERNEL_PROC_PAGE_MONITOR; fi
    require_config_y CONFIG_PACKAGE_netifd
    require_config_y CONFIG_PACKAGE_swconfig
    require_config_y CONFIG_BUSYBOX_DEFAULT_UDHCPC
fi
if (( interactive_ram || installed_rootfs )); then
    require_config_y CONFIG_PACKAGE_kmod-fs-ext4
    require_config_y CONFIG_PACKAGE_kmod-fs-vfat
    require_config_y CONFIG_PACKAGE_kmod-usb-storage
fi
if (( install_candidate || installed_layout )); then
    require_config_y CONFIG_TARGET_ROOTFS_SQUASHFS
else
    forbid_config_y CONFIG_TARGET_ROOTFS_SQUASHFS
fi
require_config_y CONFIG_PACKAGE_dropbear
require_config_y CONFIG_LIGHTTPD_CRYPTOLIB_MBEDTLS
require_config_y CONFIG_PACKAGE_wpa-supplicant-mbedtls
for package in deneb-{ui,printsvc,web,dfsvc,controller-firmware,avr} libzmq-nc lighttpd lighttpd-mod-proxy lighttpd-mod-mbedtls px5g-mbedtls; do
    require_config_y "CONFIG_PACKAGE_$package"
done
# The host tools archive depends on CONFIG_AUTOREMOVE: it reduces the tool
# build directories to their stamp files and names those stamps after the
# content of the sources, not after file times.
require_config_y CONFIG_AUTOREMOVE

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
# A checkout with changes is staged as it is, with the modes its umask gave.
chmod -R u+rwX,go=rX -- "$work_dir/files"
# The image reports the version its programs were built with.
install -Dm0644 "$work_dir/deneb-src/version" "$work_dir/files/$deneb_version_file"
chmod 0600 "$work_dir/files/etc/shadow" "$work_dir/files/etc/config/wireless"
if (( ethernet_ram )); then
    install -Dm0755 "$repo_root/tools/sample-image-services.sh" "$work_dir/files/usr/bin/deneb-sample-services"
fi
record_stage configure "$t0"

# 4a. Start from a finished build tree (--build-cache with --incremental).
#
# A build that built everything writes the archive (see 7b). It holds what
# that build left behind apart from the sources: the tools and the toolchain,
# the kernel build directory, the stamp files and installed files of every
# package, and the built packages. It does not hold the key pair of that
# build: this build makes its own and signs the package index with it. After
# the restore OpenWrt rebuilds what changed since then and nothing else: a
# package when its files or its options changed, kernel files when the kernel
# configuration changed, and the root filesystem and the image always.
#
# The identity that guards the host tools archive (see 4b) guards this one
# too, together with every patch and the commit of the packages feed. A build
# that starts from the archive never writes it, so every incremental build is
# one step away from a build that built everything.
build_identity=$(archive_identity "$OPENWRT_COMMIT" "$script_dir/patches" "$work_dir/.config" "$work_dir")
tree_identity=$(build_tree_identity "$build_identity" "$script_dir/patches" "$OPENWRT_PACKAGES_FEED_COMMIT")

# A work directory that was built in before keeps its tools and toolchain:
# OpenWrt sees their stamp files and builds neither again, whatever has
# changed since. They are reused only when they were made from the inputs of
# this build. Otherwise a patch to the toolchain would not reach the image,
# and --host-cache would save the old toolchain under the new identity.
if [ "$host_tools_source" = work-dir ]; then
    case "$(work_dir_tools_state "$work_dir" "$build_identity")" in
        same) ;;
        unmarked)
            printf 'FAIL: %s holds host tools and a toolchain from a build that did not record what they were made from. Build again with --clean.\n' "$work_dir" >&2
            exit 1
            ;;
        different)
            printf 'FAIL: %s holds host tools and a toolchain made for a different build. Build again with --clean.\n' "$work_dir" >&2
            printf '    work directory:\n' >&2
            sed 's/^/      /' "$work_dir/$WORK_DIR_TOOLS_ID" >&2
            printf '    this build:\n' >&2
            printf '%s\n' "$build_identity" | sed 's/^/      /' >&2
            exit 1
            ;;
    esac
fi
if [ "$incremental" -eq 1 ]; then
    t0=$(date +%s)
    if [ "$target_build_source" = work-dir ] || [ "$host_tools_source" = work-dir ]; then
        printf '==> Work directory was built in before; not restoring from %s\n' "$build_cache_dir"
    else
        case "$(archive_state "$build_cache_dir" build-tree "$tree_identity")" in
            missing)
                printf '==> No build tree archive in %s; this build builds everything\n' "$build_cache_dir"
                ;;
            different)
                printf '==> Ignoring the build tree archive in %s: it was made for a different build; this build builds everything\n' "$build_cache_dir"
                archive_print_identities "$build_cache_dir" build-tree "$tree_identity"
                ;;
            usable)
                printf '==> Restoring the build tree from %s\n' "$build_cache_dir"
                # Older than anything a build has written: the time of the
                # pinned OpenWrt commit.
                build_tree_restore "$work_dir" "$build_cache_dir" \
                    "$(git -C "$work_dir" log -1 --format=%ct "$OPENWRT_COMMIT")"
                host_tools_source=build-cache
                target_build_source=build-cache
                ;;
        esac
    fi
    record_stage build_cache_restore "$t0"
fi

# 4b. Reuse built host tools and cross-toolchain from --host-cache.
#
# The archive holds what the tools and toolchain stages leave behind: their
# install trees under staging_dir/ and their stamp files under build_dir/.
# OpenWrt then skips both stages the same way it skips them in a work
# directory that was built before. scripts/ext-tools.sh is OpenWrt's own
# helper for this: it makes the restored stamps newer than the fresh checkout.
#
# An archive is used only when it was made from the same inputs. Its identity
# (archive_identity in image/build-archives.sh) names them: the OpenWrt
# commit, and the patches that reach the tools or the toolchain; the host
# system, its compiler, its linker and its C library, which build the tools;
# the options of the resolved configuration that select or configure the
# toolchain; and the work directory, because the built tools contain absolute
# paths. Anything else is ignored and replaced after the toolchain stage. A
# patch to a package, to the kernel of the target or to its image is not one
# of those inputs, so the archive outlives it
# (archive_patch_reaches_host_tools).
if [ -n "$host_cache_dir" ]; then
    t0=$(date +%s)
    if [ "$host_tools_source" = build-cache ]; then
        printf '==> Host tools came with the build tree; not restoring from %s\n' "$host_cache_dir"
    elif [ "$host_tools_source" = work-dir ]; then
        printf '==> Work directory already holds host tools; not restoring from %s\n' "$host_cache_dir"
    else
        case "$(archive_state "$host_cache_dir" host-tools "$build_identity")" in
            missing)
                printf '==> No host tools archive in %s; it is created after the toolchain stage\n' "$host_cache_dir"
                ;;
            different)
                printf '==> Ignoring the host tools archive in %s: it was made for a different build\n' "$host_cache_dir"
                archive_print_identities "$host_cache_dir" host-tools "$build_identity"
                ;;
            usable)
                printf '==> Restoring host tools and cross-toolchain from %s\n' "$host_cache_dir"
                archive_extract "$work_dir" "$host_cache_dir" host-tools
                host_tools_refresh_stamps "$work_dir"
                host_tools_source=host-cache
                ;;
        esac
    fi
    record_stage host_cache_restore "$t0"
fi

# The tools this work directory holds from here on are those of this build:
# restored from an archive with this identity, or built below.
work_dir_tools_mark "$work_dir" "$build_identity"

# 4c. Stage Deneb printer device trees into the OpenWrt target DTS directory.
# Done after build_tree_restore so checkout_set_file_times never backdates
# staged DTS files behind a restored build tree.
if [ ! -d "$script_dir/dts" ]; then
    printf 'FAIL: device-tree directory not found: %s\n' "$script_dir/dts" >&2
    exit 1
fi
shopt -s nullglob
dts_files=("$script_dir"/dts/*.dts "$script_dir"/dts/*.dtsi)
shopt -u nullglob
if [ "${#dts_files[@]}" -eq 0 ]; then
    printf 'FAIL: no .dts or .dtsi files found in %s\n' "$script_dir/dts" >&2
    exit 1
fi
for dts_file in "${dts_files[@]}"; do
    printf '==> Staging device tree %s\n' "${dts_file#"$repo_root"/}"
    cp -- "$dts_file" "$work_dir/target/linux/ramips/dts/"
done

if (( avr_probe || avr_program || installed_rootfs )); then
    cat "$script_dir/avr-probe.dtsi" >> "$ramips/dts/mt7628an_ultimaker_um2-connect.dts"
fi
if (( ethernet_ram || installed_rootfs )); then
    cat "$script_dir/ethernet-ram.dtsi" >> "$ramips/dts/mt7628an_ultimaker_um2-connect.dts"
fi
if (( install_image )); then
    cat "$script_dir/install.dtsi" >> "$ramips/dts/mt7628an_ultimaker_um2-connect.dts"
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
if [ -n "$host_cache_dir" ] && [ "$host_tools_source" != host-cache ] && [ "$host_tools_source" != build-cache ]; then
    t0=$(date +%s)
    printf '==> Writing host tools and cross-toolchain archive to %s\n' "$host_cache_dir"
    # The lock on --host-cache means no other build is writing here now.
    host_tools_archive_write "$work_dir" "$host_cache_dir" "$build_identity"
    record_stage host_cache_save "$t0"
fi

t0=$(date +%s)
printf '==> Building kernel, packages, rootfs, and images (-j%s)\n' "$jobs"
disabled_services="dropbear lighttpd deneb-web deneb-api deneb-mdns deneb-dfsvc"
if (( installed_rootfs )); then
    # deneb-web creates the TLS identity and owns the API startup.
    disabled_services="dropbear lighttpd deneb-api deneb-dfsvc"
fi
(cd "$work_dir" && make -j"$jobs" DISABLED_SERVICES="$disabled_services" "${make_opts[@]}")
record_stage world "$t0"

rootfs_dir="$work_dir/build_dir/target-mipsel_24kc_musl/root-ramips"
kernel_build_dir="$work_dir/build_dir/target-mipsel_24kc_musl/linux-ramips_mt76x8"
target_bin_dir="$work_dir/bin/targets/ramips/mt76x8"
installed_db="$work_dir/build_dir/target-mipsel_24kc_musl/root.orig-ramips"
apk="$work_dir/staging_dir/host/bin/apk"
find_manifest() {
    shopt -s nullglob
    manifests=("$target_bin_dir"/*ultimaker_um2-connect*.manifest)
    shopt -u nullglob
    if [ "${#manifests[@]}" -ne 1 ]; then
        printf 'FAIL: expected 1 ultimaker_um2-connect manifest in %s, found %d\n' \
            "$target_bin_dir" "${#manifests[@]}" >&2
        exit 1
    fi
    manifest_file=${manifests[0]}
}

# 6c. Write the licence notices and the source offer of the installed
# packages (image/notices.sh) into the root filesystem overlay. OpenWrt
# then assembles the root filesystem and the images again with them; every
# package is already built. Image/Manifest queries TARGET_DIR_ORIG before
# rootfs cleanup, so read that same installed database. The EXIT trap owns
# the stage until the final directory swap.
t0=$(date +%s)
find_manifest
stage_dir=$(mktemp -d "$(dirname -- "$output_dir")/.image-stage.XXXXXX")
bash "$script_dir/inventory.sh" --collect "$apk" "$installed_db" "$manifest_file" > "$stage_dir/packages.json"
# Record each package's recipe and the upstream archive the build used.
bash "$script_dir/inventory.sh" --sources "$apk" "$installed_db" "$work_dir" "$stage_dir/packages.json" \
    > "$stage_dir/sources.json"
notices_dir="$work_dir/files/usr/share/doc/deneb"
rm -rf -- "$notices_dir"
mkdir -p -- "$(dirname -- "$notices_dir")"
bash "$script_dir/notices.sh" "$stage_dir/packages.json" "$stage_dir/sources.json" "$work_dir" "$repo_root" \
    "$notices_dir" "$deneb_commit" "$OPENWRT_COMMIT" "$OPENWRT_PACKAGES_FEED_COMMIT" "$lvgl_commit"
record_stage notices "$t0"
t0=$(date +%s)
printf '==> Assembling the root filesystem and images with the licence notices\n'
(cd "$work_dir" && make -j"$jobs" DISABLED_SERVICES="$disabled_services" "${make_opts[@]}")
record_stage world_notices "$t0"

# 7. Run mandatory post-build audits on the finished rootfs and manifest.
t0=$(date +%s)

if [ ! -d "$rootfs_dir" ]; then
    printf 'FAIL: finished rootfs directory not found: %s\n' "$rootfs_dir" >&2
    exit 1
fi
if [ ! -d "$target_bin_dir" ]; then
    printf 'FAIL: target output directory not found: %s\n' "$target_bin_dir" >&2
    exit 1
fi

shopt -s nullglob
images=("$target_bin_dir"/*ultimaker_um2-connect*initramfs-ramboot.bin)
dtc_candidates=("$kernel_build_dir"/linux-*/scripts/dtc/dtc)
kernel_configs=("$kernel_build_dir"/linux-*/.config)
shopt -u nullglob
find_manifest

# The second pass must install the same packages and exactly these notices.
bash "$script_dir/inventory.sh" --collect "$apk" "$installed_db" "$manifest_file" > "$stage_dir/packages.check"
if ! cmp -s "$stage_dir/packages.json" "$stage_dir/packages.check"; then
    echo 'FAIL: the installed packages changed when the notices were added' >&2
    exit 1
fi
rm -- "$stage_dir/packages.check"
if ! diff -r -- "$notices_dir" "$rootfs_dir/usr/share/doc/deneb"; then
    echo 'FAIL: the root filesystem does not hold the generated licence notices' >&2
    exit 1
fi

printf '==> Checking finished rootfs and manifest for Python\n'
bash "$script_dir/check-no-python.sh" --rootfs "$rootfs_dir" --manifest "$manifest_file"

printf '==> Checking image policy (SSH, root password, client-only networking)\n'
bash "$script_dir/check-image-policy.sh" "${profile_args[@]}" --rootfs "$rootfs_dir" --manifest "$manifest_file"
printf '==> Checking the root filesystem and the vDSO for traces of the build machine\n'
shopt -s nullglob
vdso_debug=("$kernel_build_dir"/linux-*/arch/mips/vdso/vdso.so.dbg)
shopt -u nullglob
if [ "${#vdso_debug[@]}" -ne 1 ]; then
    printf 'FAIL: expected 1 unstripped vDSO in %s, found %d\n' "$kernel_build_dir" "${#vdso_debug[@]}" >&2
    exit 1
fi
bash "$script_dir/check-build-host.sh" --rootfs "$rootfs_dir" --file "${vdso_debug[0]}" \
    --build-path "$work_dir" --build-path "$(cd -- "$work_dir" && pwd -P)" \
    --build-path "$repo_root" --build-path "$(cd -- "$repo_root" && pwd -P)"
printf '==> Checking that the image and its programs report version %s\n' "$deneb_version"
deneb_version_check_rootfs "$rootfs_dir" "$deneb_version"
if (( ethernet_ram || installed_rootfs )); then
    # The pinned hooks honor pi_preinit_no_failsafe for both the temporary
    # address and Linux failsafe entry. Reject a board or package override.
    for hook in 10_indicate_preinit 30_failsafe_wait 40_run_failsafe_hook; do
        installed="$rootfs_dir/lib/preinit/$hook"
        if [[ ! -f $installed || -L $installed ]] ||
           ! cmp -s "$work_dir/package/base-files/files/lib/preinit/$hook" "$installed"; then
            echo "FAIL: unexpected wired preinit hook $hook" >&2
            exit 1
        fi
    done
fi

if [ "${#dtc_candidates[@]}" -ne 1 ] || [ ! -x "${dtc_candidates[0]}" ]; then
    printf 'FAIL: expected 1 built OpenWrt dtc binary under %s, found %d\n' \
        "$kernel_build_dir" "${#dtc_candidates[@]}" >&2
    exit 1
fi
dtc_bin=${dtc_candidates[0]}
dtb_file="$kernel_build_dir/image-mt7628an_ultimaker_um2-connect.dtb"
# OpenWrt v25.12.6 include/kernel.mk defines LINUX_KERNEL here. Kernel/CopyImage
# in include/kernel-defaults.mk converts linux-*/vmlinux (ELF) to this raw
# file with objcopy -O binary. The stripped ELF is vmlinux.elf.
raw_kernel="$kernel_build_dir/vmlinux"
if (( installed_rootfs )); then
    # The pinned OpenWrt Image/mkfs/targz produces the filesystem alone.
    archive="$kernel_build_dir/root.targz"
    if (( ${#images[@]} )) || [[ ! -s $archive || -L $archive ]]; then
        echo 'FAIL: expected only an installed filesystem archive' >&2
        exit 1
    fi
    tar -tzf "$archive" >/dev/null
    # Check the board and drivers in place before inspecting any combined output.
    installed_args=(--installed-components)
    if (( install_image )); then installed_args+=(--writable-firmware); fi
    bash "$script_dir/check-ramboot.sh" "${installed_args[@]}" \
        --kernel "$raw_kernel" --dtb "$dtb_file" --dtc "$dtc_bin"
else
    if [ "${#images[@]}" -ne 1 ]; then
        printf 'FAIL: expected 1 ultimaker_um2-connect initramfs RAM-boot image in %s, found %d\n' \
            "$target_bin_dir" "${#images[@]}" >&2
        exit 1
    fi
    ramboot_image=${images[0]}
    kernel_bin="$raw_kernel-initramfs"

    if [ ! -s "$kernel_bin" ]; then
        printf 'FAIL: raw initramfs kernel binary not found or empty: %s\n' "$kernel_bin" >&2
        exit 1
    fi
    if [ ! -s "$dtb_file" ]; then
        printf 'FAIL: compiled printer DTB not found or empty: %s\n' "$dtb_file" >&2
        exit 1
    fi

    printf '==> Checking RAM-boot image framing and compiled printer DTB\n'
    bash "$script_dir/check-ramboot.sh" "${ramboot_args[@]}" --image "$ramboot_image" --kernel "$kernel_bin" --dtb "$dtb_file" --dtc "$dtc_bin"
    ramboot_name=$(basename -- "$ramboot_image")
    suffix=$(bash "$script_dir/ram-profile.sh" "$stock_ram_verifier" "$avr_probe" "$avr_program" \
        "$interactive_ram" "$ethernet_ram" "$install_candidate")
    ramboot_name=${ramboot_name%.bin}$suffix.bin
    marker='Deneb stock RAM '
    if [ "$stock_ram_verifier" -eq 1 ]; then
        marker+='crc32=%08x sha256=%s'
    fi
    marker_status=0
    LC_ALL=C grep -aFq "$marker" "$kernel_bin" || marker_status=$?
    if [ "$marker_status" -ne "$((1 - stock_ram_verifier))" ]; then
        echo "FAIL: kernel does not match the requested stock RAM verifier mode" >&2
        exit 1
    fi
fi
shipped_kernel=$raw_kernel
if (( ! installed_rootfs )); then shipped_kernel=$kernel_bin; fi
banner=$(LC_ALL=C grep -aoE 'Linux version [0-9][^ ]* \([^)]*\)' -- "$shipped_kernel" | sort -u) || true
if [[ $banner != 'Linux version '*' (builder@buildhost)' || $banner == *$'\n'* ]]; then
    printf 'FAIL: kernel banner does not carry the fixed build identity: %s\n' "${banner:-none}" >&2
    exit 1
fi
if (( install_candidate || installed_layout )); then
    shopt -s nullglob
    candidates=("$target_bin_dir"/*ultimaker_um2-connect-squashfs-sysupgrade.bin)
    shopt -u nullglob
    [[ ${#candidates[@]} == 1 ]] || { echo 'FAIL: expected one printer SquashFS image' >&2; exit 1; }
    check_args=("${candidates[0]}" "$raw_kernel" "$dtb_file")
    if (( installed_layout )); then check_args+=("$rootfs_dir"); fi
    # Only the installable image may yield an install archive. The builder
    # of that archive audits the device tree with the compiler built here.
    if (( install_image )); then check_args=(--installable "${check_args[@]}"); fi
    DENEB_DTC=$dtc_bin bash "$repo_root/tools/check-install-candidate.sh" "${check_args[@]}"
fi

# Measure what the notices add to a SquashFS root filesystem, with
# OpenWrt's compression options for this target, with and without them.
notices_bytes=$(du -sb --apparent-size -- "$notices_dir" | cut -f1)
notices_squashfs_bytes=unmeasured
mksquashfs="$work_dir/staging_dir/host/bin/mksquashfs4"
if [[ -x $mksquashfs ]]; then
    block=$(sed -n 's/^CONFIG_TARGET_SQUASHFS_BLOCK_SIZE=//p' "$work_dir/.config")
    squashfs_bytes() {
        "$mksquashfs" "$rootfs_dir" "$stage_dir/size.sqfs" -nopad -noappend -root-owned -no-xattrs \
            -comp xz -Xpreset 9 -Xe -Xlc 0 -Xlp 2 -Xpb 2 -b "${block:-256}k" -quiet -no-progress "$@" >/dev/null
        stat -c %s -- "$stage_dir/size.sqfs"
    }
    with_notices=$(squashfs_bytes)
    without_notices=$(squashfs_bytes -e usr/share/doc/deneb)
    notices_squashfs_bytes=$((with_notices - without_notices))
    rm -f -- "$stage_dir/size.sqfs"
fi
printf '==> Licence notices: %s bytes, %s bytes in SquashFS\n' "$notices_bytes" "$notices_squashfs_bytes"
if [ "${#kernel_configs[@]}" -ne 1 ]; then
    printf 'FAIL: expected 1 kernel configuration under %s, found %d\n' \
        "$kernel_build_dir" "${#kernel_configs[@]}" >&2
    exit 1
fi
record_stage checks "$t0"

# 7b. Write the build tree archive. Only a build that built the kernel and
# every package from nothing writes it, and only here, after the build and
# its checks have passed: a stopped or failed build, or one that started from
# the archive, leaves the archive as it is.
if [ -n "$build_cache_dir" ] && [ "$target_build_source" = built ]; then
    t0=$(date +%s)
    printf '==> Writing the build tree archive to %s\n' "$build_cache_dir"
    # The lock on --build-cache means no other build is writing here now.
    build_tree_archive_write "$work_dir" "$build_cache_dir" "$tree_identity"
    record_stage build_cache_save "$t0"
fi

# 8. Stage artifacts, verify checksums, then swap staged directory into output_dir.
# The names say when the image can write the motion controller.
variant=''
if (( controller_repair )); then variant=-controller-repair; fi
if (( installed_rootfs )); then
    cp -- "$archive" "$stage_dir/deneb-installed-rootfs$variant.tar.gz"
else
    cp -- "$ramboot_image" "$stage_dir/$ramboot_name"
fi
if (( install_candidate )); then
    cp -- "${candidates[0]}" "$stage_dir/deneb-squashfs.candidate"
fi
if (( install_image )); then
    # The exact bytes that passed check-install-candidate.sh above.
    cp -- "${candidates[0]}" "$stage_dir/deneb-install-image$variant.bin"
fi
cp -- "$manifest_file" "$stage_dir/"
cp -- "$work_dir/.config" "$stage_dir/openwrt.config"
cp -- "${kernel_configs[0]}" "$stage_dir/kernel.config"
# The notices exactly as installed, as one reproducible archive.
tar --sort=name --mtime=@0 --owner=0 --group=0 --numeric-owner --mode=u=rwX,go=rX \
    -C "$(dirname -- "$notices_dir")" -cf - deneb | gzip -9n > "$stage_dir/notices.tar.gz"
# The version identity. It holds nothing that changes between builds of the
# same inputs. Record the image epoch. Individual packages can use their
# own source dates.
source_date_epoch=$(TOPDIR="$work_dir" "$work_dir/scripts/get_source_date_epoch.sh")
deneb_version_record "$deneb_version" "$deneb_commit" "$OPENWRT_TAG" "$OPENWRT_COMMIT" \
    "$OPENWRT_PACKAGES_FEED_COMMIT" "$source_date_epoch" > "$stage_dir/build-info.json"

total_seconds=$(( $(date +%s) - build_start ))
{
    printf 'deneb_commit=%s\n' "$deneb_commit"
    printf 'deneb_worktree_dirty=%s\n' "$deneb_worktree_dirty"
    printf 'deneb_version=%s\n' "$deneb_version"
    if [[ -n $deneb_release_tag ]]; then printf 'deneb_release_tag=%s\n' "$deneb_release_tag"; fi
    printf 'openwrt_tag=%s\n' "$OPENWRT_TAG"
    printf 'openwrt_commit=%s\n' "$OPENWRT_COMMIT"
    printf 'openwrt_packages_feed_commit=%s\n' "$OPENWRT_PACKAGES_FEED_COMMIT"
    printf 'device=ultimaker_um2-connect\n'
    if (( installed_rootfs )); then
        printf 'installed_rootfs=deneb-installed-rootfs%s.tar.gz\n' "$variant"
        printf 'release_check=%s\n' "$release_check"
        printf 'controller_repair=%s\n' "$controller_repair"
        if (( installed_layout )); then
            printf 'installed_layout_bytes=%s\n' "$(stat -c %s -- "${candidates[0]}")"
        fi
        if (( install_image )); then
            printf 'install_image=deneb-install-image%s.bin\n' "$variant"
            printf 'install_image_sha256=%s\n' "$(sha256sum < "${candidates[0]}" | cut -c1-64)"
        fi
    else
        printf 'ramboot_image=%s\n' "$ramboot_name"
        printf 'ramboot_bytes=%s\n' "$(stat -c '%s' -- "$ramboot_image")"
    fi
    printf 'stock_ram_verifier=%s\n' "$stock_ram_verifier"
    printf 'avr_probe=%s\n' "$avr_probe"
    printf 'avr_program=%s\n' "$avr_program"
    printf 'install_candidate=%s\n' "$install_candidate"
    printf 'interactive_ram=%s\n' "$interactive_ram"
    printf 'ethernet_ram=%s\n' "$ethernet_ram"
    printf 'disabled_services=%s\n' "$disabled_services"
    printf 'lvgl_commit=%s\n' "$lvgl_commit"
    printf 'host_tools_source=%s\n' "$host_tools_source"
    printf 'target_build_source=%s\n' "$target_build_source"
    printf 'notices_bytes=%s\n' "$notices_bytes"
    printf 'notices_squashfs_bytes=%s\n' "$notices_squashfs_bytes"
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
# The workflow keeps this image on the runner. Its digest in the log lets
# two builds be compared without the bytes.
if (( install_image )); then
    image_digest=$(sha256sum < "$output_dir/deneb-install-image$variant.bin" | cut -c1-64)
    if [[ ! $image_digest =~ ^[0-9a-f]{64}$ ]]; then
        echo 'FAIL: cannot hash the installable image' >&2
        exit 1
    fi
    printf '==> Installable image SHA-256 %s\n' "$image_digest"
fi
if (( controller_repair )); then
    echo '==> NOTE: test image: its first boot can write the motion controller'
fi
