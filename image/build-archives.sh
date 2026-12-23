#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Functions for the archives that image/build.sh keeps between builds
# (--host-cache and --build-cache). This file is sourced, not run: by
# image/build.sh, by image/build-archives-selftest.sh, and by
# .github/workflows/image.yml for its cache keys.
#
# An archive is two files in one directory: NAME.tar, and NAME.id with the
# identity of the build that wrote it. A build uses an archive only when the
# identity is its own.

# Raise this number when the commands in image/build.sh that build the host
# tools, the cross-toolchain, the kernel or the packages change, or when the
# content or layout of an archive changes. The number is part of every
# identity and of the cache keys in .github/workflows/image.yml, so every
# existing archive is then ignored and replaced.
BUILD_ARCHIVE_FORMAT=2

# archive_host_description
# Print the identity lines that do not depend on the OpenWrt tree: the format
# number above, the system, and the compiler, linker and C library that build
# the host tools.
archive_host_description() {
    local host_os host_cc host_ld host_libc
    # shellcheck source=/dev/null
    host_os=$( (. /etc/os-release 2>/dev/null && printf '%s-%s' "${ID:-unknown}" "${VERSION_ID:-unknown}") || printf unknown)
    host_cc=$(gcc -dumpfullversion 2>/dev/null || printf unknown)
    host_ld=$(ld --version 2>/dev/null | sed -n 1p)
    host_libc=$(getconf GNU_LIBC_VERSION 2>/dev/null || printf unknown)
    printf 'format=%s\nhost_os=%s\nhost_arch=%s\nhost_cc=%s\nhost_ld=%s\nhost_libc=%s\n' \
        "$BUILD_ARCHIVE_FORMAT" "$host_os" "$(uname -m)" "$host_cc" "${host_ld:-unknown}" "$host_libc"
}

# archive_patches_sha256 PATCHES_DIR
# Include the renderer and artwork staged into the panel driver in the target key
# only. The host toolchain never sees them.
archive_patches_sha256() {
    local dir=$1 names
    shopt -s nullglob
    names=("$dir"/*.patch)
    shopt -u nullglob
    if [ "${#names[@]}" -eq 0 ]; then
        printf 'none\n'
        return 0
    fi
    (
        cd "$dir" || exit 1
        set -- *.patch
        if [ -f 006-ili9341-deneb-splash.patch ]; then
            set -- "$@" ../splash/deneb-activity.h ../splash/deneb-splash.h ../splash/prepare.sh \
                ../../assets/branding/deneb-boot-320x240.png ../../assets/branding/deneb-splash.rgb565.sha256 \
                ../../tools/png-to-rgb565.c ../../common/lodepng/lodepng.{c,h}
        fi
        LC_ALL=C sha256sum -- "$@"
    ) | sha256sum | awk '{print $1}'
}

# archive_patch_paths PATCH_FILE
# Print the paths that the file headers of a patch name, as "patch -p1"
# reads them. Some lines give no path that can be trusted, and are printed
# as "?": a "diff --git" line that does not split into two names; the lines
# of a rename, a copy or a binary patch, which change files without naming
# each one in a header; and the "***" and "Index:" lines of other patch
# formats.
archive_patch_paths() {
    awk '
        function strip(path) {
            sub(/\t.*$/, "", path)
            if (path == "/dev/null") return ""
            if (path !~ /\//) return "?"
            sub(/^[^\/]*\//, "", path)
            return path == "" ? "?" : path
        }
        function emit(path) { if (path != "") print path }
        /^(--- |\+\+\+ )/ { emit(strip(substr($0, 5))); next }
        /^diff --git / {
            if (NF == 4) { emit(strip($3)); emit(strip($4)) } else print "?"
            next
        }
        /^(rename|copy) (from|to) |^GIT binary patch|^Binary files |^\*\*\* |^Index: / { print "?" }
    ' "$1"
}

# archive_patch_reaches_host_tools PATCH_FILE
# Succeed when the patch may change what the tools and toolchain stages
# build from, and fail when every path it names is one that those stages of
# the pinned OpenWrt do not build from:
#
#   package/                              built after the toolchain
#   target/linux/BOARD/image/             used when the image is put together
#   target/linux/BOARD/dts/               the same
#   target/linux/BOARD/base-files/        part of the base-files package
#   target/linux/BOARD/SUBTARGET/base-files/
#   target/linux/BOARD/patches-VERSION/   the kernel of the target, see below
#   target/linux/BOARD/files/, files-VERSION/
#   target/linux/BOARD/config-VERSION, target/linux/BOARD/SUBTARGET/config-VERSION
#
# BOARD is never "generic". The toolchain takes its kernel headers from the
# kernel sources with the files and patches of target/linux/generic/ and of
# toolchain/kernel-headers/, and with no kernel configuration of a target:
# toolchain/kernel-headers/Makefile sets "FILES_DIR :=" and
# "PATCH_DIR := ./patches". Check those two lines again when the OpenWrt pin
# moves to another release.
#
# The rule goes by what those stages build from, not by what make reads.
# make reads package/Makefile, and the list of packages that OpenWrt makes
# from the other package Makefiles, in every stage. A patch under package/
# that sets a variable or a rule there for the tools or the toolchain to use
# is not noticed. A change with such a patch has to raise
# BUILD_ARCHIVE_FORMAT.
#
# Everything else counts as reaching the tools: include/, rules.mk, scripts/,
# tools/, toolchain/, target/linux/generic/, the Makefile and target.mk of a
# target, a path with "..", a path that archive_patch_paths printed as "?",
# and a patch that names no path at all.
archive_patch_reaches_host_tools() {
    local path seen=0
    local board_dirs='^target/linux/[^/]+/(image|dts|base-files|files|files-[^/]+|patches-[^/]+)/.'
    local subtarget_base_files='^target/linux/[^/]+/[^/]+/base-files/.'
    local kernel_config='^target/linux/[^/]+(/[^/]+)?/config-[^/]+$'
    while IFS= read -r path; do
        seen=1
        case "$path" in
            ../* | */../* | */..) return 0 ;;
            target/linux/generic/*) return 0 ;;
            package/?*) continue ;;
        esac
        if [[ $path =~ $board_dirs || $path =~ $subtarget_base_files || $path =~ $kernel_config ]]; then
            continue
        fi
        return 0
    done < <(archive_patch_paths "$1")
    [ "$seen" -eq 0 ]
}

# archive_host_patches_sha256 PATCHES_DIR
# Print one hash over the names and contents of the patches in PATCHES_DIR
# that reach the tools or the toolchain (archive_patch_reaches_host_tools),
# or "none" when there is no such patch.
archive_host_patches_sha256() {
    local dir=$1 file names=()
    shopt -s nullglob
    for file in "$dir"/*.patch; do
        if archive_patch_reaches_host_tools "$file"; then
            names+=("${file##*/}")
        fi
    done
    shopt -u nullglob
    if [ "${#names[@]}" -eq 0 ]; then
        printf 'none\n'
        return 0
    fi
    (cd "$dir" && LC_ALL=C sha256sum -- "${names[@]}") | sha256sum | awk '{print $1}'
}

# archive_toolchain_config_sha256 CONFIG_FILE
# Print one hash over the options of a resolved OpenWrt .config that select or
# configure the host tools and the cross-toolchain: architecture, C library,
# compiler, binutils, kernel version (for the kernel headers), hardening, and
# the build-tree options the restore depends on. Package, kernel
# configuration, device and image-format options are left out: they do not
# reach the tools or the toolchain.
archive_toolchain_config_sha256() {
    local options
    options=$(grep -E \
        '^CONFIG_(ARCH|CPU_TYPE|CPU_SUBTYPE|TARGET_BOARD|TARGET_SUBTARGET|TARGET_ARCH_PACKAGES|TARGET_OPTIMIZATION|TARGET_SUFFIX|EXTRA_OPTIMIZATION|EXTRA_[A-Z0-9_]+_CONFIG_OPTIONS|LINUX_[0-9_]+|GCC_[A-Za-z0-9_]+|BINUTILS_[A-Za-z0-9_]+|LIBC[A-Za-z0-9_]*|USE_[A-Za-z0-9_]+|MUSL_[A-Za-z0-9_]+|GLIBC_[A-Za-z0-9_]+|GDB[A-Za-z0-9_]*|SOFT_FLOAT|SSP_SUPPORT|PKG_[A-Za-z0-9_]+|TOOLCHAIN[A-Za-z0-9_]*|EXTERNAL_TOOLCHAIN[A-Za-z0-9_]*|NATIVE_TOOLCHAIN|BPF_TOOLCHAIN[A-Za-z0-9_]*|DEVEL|AUTOREBUILD|AUTOREMOVE|CCACHE[A-Za-z0-9_]*|BUILD_SUFFIX|HOST_[A-Za-z0-9_]+)=' \
        "$1" | LC_ALL=C sort) || true
    if [ -z "$options" ]; then
        printf 'FAIL: %s holds no toolchain options\n' "$1" >&2
        return 1
    fi
    printf '%s\n' "$options" | sha256sum | awk '{print $1}'
}

# archive_identity OPENWRT_COMMIT PATCHES_DIR CONFIG_FILE WORK_DIR
# Print the identity of a build: what its host tools and cross-toolchain are
# made from. Of the patches, only those that reach the tools or the toolchain
# are part of it (archive_host_patches_sha256). The work directory is part of
# it because the built tools contain absolute paths.
archive_identity() {
    local patches config
    patches=$(archive_host_patches_sha256 "$2") || return 1
    config=$(archive_toolchain_config_sha256 "$3") || return 1
    archive_host_description
    printf 'openwrt_commit=%s\nhost_patches_sha256=%s\ntoolchain_config_sha256=%s\nwork_dir=%s\n' \
        "$1" "$patches" "$config" "$4"
}

# build_tree_identity IDENTITY PATCHES_DIR PACKAGES_FEED_COMMIT
# Print the identity of a finished build tree: the identity above, every
# patch, and the commit of the packages feed. The kernel and the packages are
# built from all of the patches and from the feed. The tools and the
# toolchain are built without the feed, so their archive does not depend on
# it.
build_tree_identity() {
    local patches
    patches=$(archive_patches_sha256 "$2") || return 1
    printf '%s\npatches_sha256=%s\npackages_feed_commit=%s\n' "$1" "$patches" "$3"
}

# archive_state DIR NAME IDENTITY
# Print "missing" when DIR holds no complete archive NAME, "different" when
# it holds one written by a build with another identity, "usable" otherwise.
archive_state() {
    local dir=$1 name=$2 identity=$3
    if [ ! -f "$dir/$name.tar" ] || [ ! -f "$dir/$name.id" ]; then
        printf 'missing\n'
    elif [ "$(cat "$dir/$name.id")" != "$identity" ]; then
        printf 'different\n'
    else
        printf 'usable\n'
    fi
}

# archive_print_identities DIR NAME IDENTITY
# Print the identity of archive NAME next to IDENTITY, for the build log.
archive_print_identities() {
    printf '    archive:\n'
    sed 's/^/      /' "$1/$2.id"
    printf '    this build:\n'
    printf '%s\n' "$3" | sed 's/^/      /'
}

# archive_discard_partial DIR NAME
# Delete what a stopped archive_write left behind.
archive_discard_partial() {
    find "$1" -maxdepth 1 -type f -name ".$2.*" -delete
}

# archive_write WORK_DIR DIR NAME IDENTITY MEMBERS_FILE [TAR_OPTION...]
# Write archive NAME from the paths listed in MEMBERS_FILE (NUL-separated,
# relative to WORK_DIR). The identity file is removed first and written last,
# so a stopped write never leaves an identity next to an archive it does not
# describe.
archive_write() {
    local work_dir=$1 dir=$2 name=$3 identity=$4 members=$5 tmp
    shift 5
    tmp=$(mktemp "$dir/.$name.XXXXXX") || return 1
    if ! tar -C "$work_dir" --null "$@" --files-from="$members" -cf "$tmp" ||
        ! printf '%s\n' "$identity" > "$tmp.id"; then
        rm -f "$tmp" "$tmp.id"
        return 1
    fi
    rm -f "$dir/$name.id"
    mv -f -- "$tmp" "$dir/$name.tar" && mv -f -- "$tmp.id" "$dir/$name.id"
}

# Name of the file that marks a work directory in which an archive_extract
# did not finish.
ARCHIVE_EXTRACT_MARKER=.deneb-archive-extract-unfinished

# archive_extract WORK_DIR DIR NAME
# Unpack archive NAME into WORK_DIR. A marker file is in WORK_DIR for as long
# as that takes. A stopped extraction leaves stamp files without the files
# they stand for, and the marker is how the next build can tell
# (archive_extract_unfinished).
archive_extract() {
    : > "$1/$ARCHIVE_EXTRACT_MARKER" || return 1
    tar -C "$1" -xf "$2/$3.tar" || return 1
    rm -f "$1/$ARCHIVE_EXTRACT_MARKER"
}

# archive_extract_unfinished WORK_DIR
# Succeed when an archive_extract into WORK_DIR was stopped or failed.
archive_extract_unfinished() {
    [ -e "$1/$ARCHIVE_EXTRACT_MARKER" ]
}

# work_dir_checkout WORK_DIR COMMIT
# Put the OpenWrt checkout in WORK_DIR back to COMMIT, ready for the patches.
# A reset alone keeps the files that the patches of an earlier build created.
# patch then refuses to create them again, and a kernel patch from another
# Deneb revision would stay in use. Every untracked file that OpenWrt does
# not ignore was staged by an earlier build, and each build stages its own
# again. The build's marker files (.deneb-*) stay, and so does everything
# OpenWrt ignores: the downloads, the build trees and the configuration.
work_dir_checkout() {
    git -C "$1" checkout --detach --force "$2" || return 1
    git -C "$1" reset --hard "$2" || return 1
    git -C "$1" clean -fdq -e '/.deneb-*'
}

# work_dir_apply_patches WORK_DIR PATCH_DIR LABEL_ROOT
# Apply the patches in PATCH_DIR to WORK_DIR in lexical order. A patch is
# named in the log relative to LABEL_ROOT.
work_dir_apply_patches() {
    local work_dir=$1 patch_dir=$2 label_root=$3 patch_file
    local -a patch_files
    [ -d "$patch_dir" ] || return 0
    shopt -s nullglob
    patch_files=("$patch_dir"/*.patch)
    shopt -u nullglob
    for patch_file in "${patch_files[@]}"; do
        printf '==> Applying patch %s\n' "${patch_file#"$label_root"/}"
        patch -d "$work_dir" -p1 --batch --forward < "$patch_file" || return 1
    done
}

# The identity of the host tools and cross-toolchain that a work directory
# holds, written before the first of them is built or right after they are
# restored. A later build in the same directory reuses them, so it must have
# the same identity.
WORK_DIR_TOOLS_ID=.deneb-host-tools.id

# work_dir_tools_mark WORK_DIR IDENTITY
# Record that the tools in WORK_DIR are, or are about to be, those of
# IDENTITY.
work_dir_tools_mark() {
    printf '%s\n' "$2" > "$1/$WORK_DIR_TOOLS_ID"
}

# work_dir_tools_state WORK_DIR IDENTITY
# For a work directory that already holds built tools, print "same" when
# they were recorded with IDENTITY, "different" when with another one, and
# "unmarked" when nothing was recorded: a build from before the record
# existed made them.
work_dir_tools_state() {
    if [ ! -f "$1/$WORK_DIR_TOOLS_ID" ]; then
        printf 'unmarked\n'
    elif [ "$(cat "$1/$WORK_DIR_TOOLS_ID")" != "$2" ]; then
        printf 'different\n'
    else
        printf 'same\n'
    fi
}

# host_tools_members WORK_DIR
# Print, NUL-separated and relative to WORK_DIR, what the tools and toolchain
# stages leave behind: their install trees under staging_dir/ and their stamp
# files under build_dir/. CONFIG_AUTOREMOVE has already reduced build_dir/host
# to stamp files. OpenWrt switches that option off for most of the toolchain,
# so its build directories still hold sources and objects. Nothing outside
# the toolchain stage reads them; only their stamp files and the links next
# to them are listed.
host_tools_members() {
    local work_dir=$1 toolchain_build_dirs toolchain_staging_dirs
    shopt -s nullglob
    toolchain_build_dirs=("$work_dir"/build_dir/toolchain-*)
    toolchain_staging_dirs=("$work_dir"/staging_dir/toolchain-*)
    shopt -u nullglob
    if [ ! -d "$work_dir/build_dir/host" ] || [ ! -d "$work_dir/staging_dir/host/stamp" ] ||
        [ "${#toolchain_build_dirs[@]}" -eq 0 ] || [ "${#toolchain_staging_dirs[@]}" -eq 0 ]; then
        printf 'FAIL: host tools or cross-toolchain directories are missing in %s\n' "$work_dir" >&2
        return 1
    fi
    (
        cd "$work_dir" || exit 1
        printf '%s\0' build_dir/host staging_dir/host "${toolchain_staging_dirs[@]#"$work_dir"/}"
        find "${toolchain_build_dirs[@]#"$work_dir"/}" -mindepth 1 -maxdepth 2 \
            \( -type l -o \( -type f -name '.*' -empty \) \) -print0
    )
}

# host_tools_archive_write WORK_DIR DIR IDENTITY
# Write the archive "host-tools" from the built tools and toolchain in
# WORK_DIR. An archive already in DIR stays as it is when this fails before
# the new one is complete.
host_tools_archive_write() {
    local work_dir=$1 dir=$2 identity=$3 members status=0
    archive_discard_partial "$dir" host-tools
    members=$(mktemp "$dir/.host-tools.XXXXXX") || return 1
    if host_tools_members "$work_dir" > "$members"; then
        archive_write "$work_dir" "$dir" host-tools "$identity" "$members" || status=1
    else
        status=1
    fi
    rm -f "$members"
    return "$status"
}

# host_tools_refresh_stamps WORK_DIR
# Make the restored stamp files of the tools and the toolchain newer than the
# fresh checkout, so OpenWrt skips both stages the same way it skips them in
# a work directory that was built before. scripts/ext-tools.sh is OpenWrt's
# own helper for this.
host_tools_refresh_stamps() {
    local work_dir=$1 restored_toolchains toolchain_staging toolchain_name
    shopt -s nullglob
    restored_toolchains=("$work_dir"/staging_dir/toolchain-*)
    shopt -u nullglob
    if [ "${#restored_toolchains[@]}" -eq 0 ]; then
        printf 'FAIL: %s holds no cross-toolchain\n' "$work_dir/staging_dir" >&2
        return 1
    fi
    (cd "$work_dir" && ./scripts/ext-tools.sh --refresh) || return 1
    for toolchain_staging in "${restored_toolchains[@]}"; do
        toolchain_name=${toolchain_staging##*/}
        (cd "$work_dir" && ./scripts/ext-tools.sh \
            --host-build-dir "build_dir/$toolchain_name" \
            --host-staging-dir-stamp "staging_dir/$toolchain_name/stamp" \
            --refresh) || return 1
    done
}

# build_tree_members WORK_DIR
# Print, NUL-separated and relative to WORK_DIR, what a finished build leaves
# behind apart from the sources: the tools and the toolchain as above, the
# kernel build directory, the stamp files and the installed files of every
# package, and the built packages and images.
#
# The key pair of the build (private-key.pem, public-key.pem) is not listed.
# OpenWrt signs the package index with it, not the single packages, and it
# writes and signs that index again in every build. A build that starts from
# the tree therefore makes a key pair of its own, and nobody who can read
# the archive gets a private key.
build_tree_members() {
    local work_dir=$1
    host_tools_members "$work_dir" || return 1
    (
        cd "$work_dir" || exit 1
        shopt -s nullglob
        target_build_dirs=(build_dir/target-*)
        target_staging_dirs=(staging_dir/target-*)
        if [ "${#target_build_dirs[@]}" -eq 0 ] || [ "${#target_staging_dirs[@]}" -eq 0 ] ||
            [ ! -d bin ]; then
            printf 'FAIL: the kernel and package build is missing in %s\n' "$work_dir" >&2
            exit 1
        fi
        printf '%s\0' "${target_build_dirs[@]}" "${target_staging_dirs[@]}" bin
        for optional in build_dir/hostpkg staging_dir/hostpkg staging_dir/packages; do
            if [ -d "$optional" ]; then
                printf '%s\0' "$optional"
            fi
        done
    )
}

# build_tree_archive_write WORK_DIR DIR IDENTITY
# Write the archive "build-tree" from the finished build in WORK_DIR. An
# archive already in DIR stays as it is when this fails before the new one is
# complete.
#
# .dep_files is OpenWrt's list of the kernel's source files with their file
# times. It never matches another checkout and would make OpenWrt unpack and
# build the kernel again; without it OpenWrt compares the times of those
# files with the kernel's stamp and writes a new list.
#
# No file named private-key.pem goes into the archive, wherever it is (see
# build_tree_members).
build_tree_archive_write() {
    local work_dir=$1 dir=$2 identity=$3 members status=0
    archive_discard_partial "$dir" build-tree
    members=$(mktemp "$dir/.build-tree.XXXXXX") || return 1
    if build_tree_members "$work_dir" > "$members"; then
        archive_write "$work_dir" "$dir" build-tree "$identity" "$members" \
            --exclude=.dep_files --exclude=private-key.pem || status=1
    else
        status=1
    fi
    rm -f "$members"
    return "$status"
}

# checkout_set_file_times WORK_DIR TIME
# Give the files of the OpenWrt checkout in WORK_DIR, of the feed checkouts
# under WORK_DIR/feeds, and of the downloaded source archives the file time
# TIME (seconds since 1970).
#
# OpenWrt rebuilds a package, the kernel or a tool when one of these files is
# newer than its stamp. A fresh checkout is newer than every stamp in an
# archive, although an archive is only used with the same commit and patches.
# With TIME older than the archive, OpenWrt sees the files as the build that
# wrote the archive saw them. This does not hide a change: with
# CONFIG_AUTOREMOVE the name of a stamp carries a hash of the content of the
# files it stands for, so changed content asks for a stamp that does not
# exist.
#
# Files that image/build.sh writes for each build (.config, files/) are not
# in a checkout and keep their time: OpenWrt puts the root filesystem
# together again because .config is new.
checkout_set_file_times() {
    local work_dir=$1 time=$2 repo
    for repo in "$work_dir" "$work_dir"/feeds/*/; do
        if [ -e "$repo/.git" ]; then
            (
                cd "$repo" || exit 1
                git ls-files -z --cached --others --exclude-standard |
                    xargs -0 -r touch -c -h -d "@$time"
            ) || return 1
        fi
    done
    if [ -d "$work_dir/dl/" ]; then
        find -L "$work_dir/dl" -maxdepth 1 -type f -exec touch -c -d "@$time" {} + || return 1
    fi
}

# build_tree_restore WORK_DIR DIR TIME
# Put the archive "build-tree" into the fresh checkout WORK_DIR, whose files
# get the time TIME first (see checkout_set_file_times). The archive keeps
# the file times of the build that wrote it, so OpenWrt then rebuilds what
# changed since that build and nothing else.
build_tree_restore() {
    checkout_set_file_times "$1" "$3" || return 1
    archive_extract "$1" "$2" build-tree
}
