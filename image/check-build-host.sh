#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Fail when a finished root filesystem carries a trace of the machine that
# built it. Such a trace makes the image differ between two builds of one
# commit:
#   1. a file or directory that its group or everyone may write. A source
#      tree checked out under umask 002 has such modes, and OpenWrt copies
#      them into the image. A directory with the sticky bit is exempt: a
#      package sets that on purpose (mode 1777) and no umask produces it;
#   2. a file that holds the path of a build directory.
#
# --file names a file outside the root filesystem to search for build paths
# as well. The build passes the kernel's unstripped vDSO: the vDSO's build
# ID, which stays in the kernel image, is a hash over that file.
#
# A build path matches as whole path components: /build matches /build and
# /build/x, not /build_dir or /builder. It matches after any text, so that
# -I/build is found. A short path such as /build can therefore also match
# a relative path with the same components, such as src/build/x.
#
# usage: image/check-build-host.sh --rootfs DIR --build-path PATH [--build-path PATH]... [--file FILE]...

set -euo pipefail

usage() {
    printf 'usage: %s --rootfs DIR --build-path PATH [--build-path PATH]... [--file FILE]...\n' "$0" >&2
    exit 2
}

rootfs=''
build_paths=()
extra_files=()

while [ "$#" -gt 0 ]; do
    case "$1" in
        --rootfs)
            [ "$#" -ge 2 ] || usage
            rootfs=$2
            shift 2
            ;;
        --build-path)
            [ "$#" -ge 2 ] || usage
            build_paths+=("$2")
            shift 2
            ;;
        --file)
            [ "$#" -ge 2 ] || usage
            extra_files+=("$2")
            shift 2
            ;;
        *)
            usage
            ;;
    esac
done

[ -n "$rootfs" ] || usage
[ "${#build_paths[@]}" -gt 0 ] || usage
for build_path in "${build_paths[@]}"; do
    # A relative or one-letter path would match text that names no build
    # directory.
    case "$build_path" in
        /?*) ;;
        *)
            printf 'FAIL: a build path must be absolute and not the root directory: %s\n' "$build_path" >&2
            exit 2
            ;;
    esac
    case "$build_path" in
        *$'\n'*)
            printf 'FAIL: a build path must not hold a line break\n' >&2
            exit 2
            ;;
    esac
done

while [ "$rootfs" != "/" ] && [ "${rootfs%/}" != "$rootfs" ]; do
    rootfs=${rootfs%/}
done
if [ ! -d "$rootfs" ] || [ -L "$rootfs" ]; then
    printf 'FAIL: rootfs directory does not exist: %s\n' "$rootfs" >&2
    exit 1
fi

for extra_file in "${extra_files[@]}"; do
    if [ ! -f "$extra_file" ] || [ -L "$extra_file" ]; then
        printf 'FAIL: file to search does not exist: %s\n' "$extra_file" >&2
        exit 1
    fi
done

for tool in find grep sed stat; do
    if ! command -v "$tool" >/dev/null 2>&1; then
        printf 'FAIL: required host tool is missing: %s\n' "$tool" >&2
        exit 1
    fi
done

failures=0
shown_limit=20

list_file=$(mktemp)
trap 'rm -f -- "$list_file"' EXIT

# 1. Modes. A link has no mode of its own in the image. A sticky
# directory is writable on purpose.
if ! find "$rootfs" \( -type f -o \( -type d ! -perm -1000 \) \) -perm /022 -print0 > "$list_file"; then
    printf 'FAIL: could not read every path under %s\n' "$rootfs" >&2
    exit 1
fi
shown=0
while IFS= read -r -d '' path; do
    failures=$((failures + 1))
    if [ "$shown" -lt "$shown_limit" ]; then
        rel=${path#"$rootfs"}
        printf 'FAIL [mode]: %s is writable by its group or by everyone (mode %s)\n' \
            "${rel:-/}" "$(stat -c %a -- "$path")" >&2
        shown=$((shown + 1))
    fi
done < "$list_file"
if [ "$failures" -gt "$shown" ]; then
    printf 'FAIL [mode]: %d more such paths\n' "$((failures - shown))" >&2
fi
if [ "$failures" -gt 0 ]; then
    printf 'FAIL: these modes come from a source tree checked out under a umask other than 022. Build again with --clean.\n' >&2
fi

# 2. Build paths, in any file, text or binary. After the path comes a
# slash, the end of the line, or a character that is no part of a file name.
grep_args=()
for build_path in "${build_paths[@]}"; do
    escaped=$(printf '%s' "$build_path" | sed 's/[][\\.^$*+?(){}|]/\\&/g')
    grep_args+=(-e "$escaped(/|[^A-Za-z0-9._+~-]|\$)")
done
status=0
LC_ALL=C grep -rlEaZ "${grep_args[@]}" -- "$rootfs" > "$list_file" || status=$?
if [ "$status" -gt 1 ]; then
    printf 'FAIL: could not read every file under %s\n' "$rootfs" >&2
    exit 1
fi
while IFS= read -r -d '' path; do
    failures=$((failures + 1))
    rel=${path#"$rootfs"}
    printf 'FAIL [build-path]: %s holds the path of a build directory\n' "$rel" >&2
done < "$list_file"

for extra_file in "${extra_files[@]}"; do
    status=0
    LC_ALL=C grep -qEa "${grep_args[@]}" -- "$extra_file" || status=$?
    if [ "$status" -gt 1 ]; then
        printf 'FAIL: could not read %s\n' "$extra_file" >&2
        exit 1
    fi
    if [ "$status" -eq 0 ]; then
        failures=$((failures + 1))
        printf 'FAIL [build-path]: %s holds the path of a build directory\n' "$extra_file" >&2
    fi
done

if [ "$failures" -ne 0 ]; then
    printf 'FAIL: %d trace(s) of the build machine\n' "$failures" >&2
    exit 1
fi

printf 'PASS: no trace of the build machine in %s\n' "$rootfs"
