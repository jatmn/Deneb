#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Self-test for image/check-build-host.sh. A clean root filesystem passes.
# A file or directory that its group or everyone may write fails, and so
# does a text or binary file that holds a build path.
#
# usage: image/check-build-host-selftest.sh

set -euo pipefail

script_dir=$(cd -- "$(dirname -- "$0")" && pwd)
checker="$script_dir/check-build-host.sh"

# The fixtures set every mode themselves; the caller's umask must not
# decide the result.
umask 077

tmp=$(mktemp -d)
cleanup() {
    chmod -R u+rwx "$tmp" 2>/dev/null || true
    rm -rf "$tmp"
}
trap cleanup EXIT

build_a=/build/host-a/openwrt
build_b=/srv/checkout/deneb

seed_clean() {
    local dir=$1
    rm -rf "$dir"
    mkdir -p "$dir/etc/init.d" "$dir/usr/lib" "$dir/bin"
    printf 'Deneb\n' > "$dir/etc/banner"
    printf '#!/bin/sh\n' > "$dir/etc/init.d/boot"
    # A binary file with text around NUL bytes, and a path that only looks
    # like a build path.
    printf 'ELF\000/build/host-b/openwrt/libstdc++-v3/src/debug.cc\000tail' > "$dir/usr/lib/libstdc++.so.6"
    # A link shows mode 777 on the build machine and has no mode of its own
    # in the image.
    ln -s ../usr/lib/libstdc++.so.6 "$dir/bin/link"
    find "$dir" -type d -exec chmod 755 {} +
    find "$dir" -type f -exec chmod 644 {} +
    chmod 755 "$dir/etc/init.d/boot"
}

run_check() {
    local dir=$1
    shift
    bash "$checker" --rootfs "$dir" "$@" > "$tmp/out" 2> "$tmp/err"
}

expect_pass() {
    local name=$1 dir=$2
    shift 2
    if ! run_check "$dir" "$@"; then
        printf 'FAIL: %s: expected a pass\n' "$name" >&2
        cat "$tmp/err" >&2
        exit 1
    fi
    grep -Fq 'PASS: no trace of the build machine' "$tmp/out" || {
        printf 'FAIL: %s: no PASS line\n' "$name" >&2
        exit 1
    }
}

expect_fail() {
    local name=$1 dir=$2 want=$3 status=0
    shift 3
    run_check "$dir" "$@" || status=$?
    if [ "$status" -ne 1 ]; then
        printf 'FAIL: %s: expected exit 1, got %d\n' "$name" "$status" >&2
        cat "$tmp/out" "$tmp/err" >&2
        exit 1
    fi
    if ! grep -Fq -- "$want" "$tmp/err"; then
        printf 'FAIL: %s: expected the message: %s\n' "$name" "$want" >&2
        cat "$tmp/err" >&2
        exit 1
    fi
    if grep -Fq 'PASS' "$tmp/out"; then
        printf 'FAIL: %s: printed PASS with a finding\n' "$name" >&2
        exit 1
    fi
}

expect_usage() {
    local name=$1 status=0
    shift
    bash "$checker" "$@" > "$tmp/out" 2> "$tmp/err" || status=$?
    if [ "$status" -ne 2 ]; then
        printf 'FAIL: %s: expected exit 2, got %d\n' "$name" "$status" >&2
        exit 1
    fi
}

paths=(--build-path "$build_a" --build-path "$build_b")
root="$tmp/root"

seed_clean "$root"
expect_pass 'clean root filesystem' "$root" "${paths[@]}"
expect_pass 'clean root filesystem, trailing slash' "$root/" "${paths[@]}"

seed_clean "$root"
chmod 664 "$root/etc/banner"
expect_fail 'group-writable file' "$root" 'FAIL [mode]: /etc/banner is writable by its group or by everyone (mode 664)' "${paths[@]}"
grep -Fq 'Build again with --clean' "$tmp/err" || { echo 'FAIL: no advice for a mode finding' >&2; exit 1; }

# A package may ship a directory everyone may write, with the sticky bit.
seed_clean "$root"
mkdir "$root/tmp"
chmod 1777 "$root/tmp"
expect_pass 'sticky directory everyone may write' "$root" "${paths[@]}"
chmod 777 "$root/tmp"
expect_fail 'directory everyone may write, no sticky bit' "$root" 'FAIL [mode]: /tmp is writable by its group or by everyone (mode 777)' "${paths[@]}"
chmod 1775 "$root/tmp"
expect_pass 'sticky directory its group may write' "$root" "${paths[@]}"
seed_clean "$root"
chmod 1664 "$root/etc/banner"
expect_fail 'sticky file its group may write' "$root" 'FAIL [mode]: /etc/banner is writable by its group or by everyone (mode 1664)' "${paths[@]}"

seed_clean "$root"
chmod 646 "$root/etc/banner"
expect_fail 'world-writable file' "$root" 'FAIL [mode]: /etc/banner is writable by its group or by everyone (mode 646)' "${paths[@]}"

seed_clean "$root"
chmod 775 "$root/etc/init.d"
expect_fail 'group-writable directory' "$root" 'FAIL [mode]: /etc/init.d is writable by its group or by everyone (mode 775)' "${paths[@]}"

seed_clean "$root"
chmod 775 "$root"
expect_fail 'group-writable top directory' "$root" 'FAIL [mode]: / is writable by its group or by everyone (mode 775)' "${paths[@]}"

# More findings than the script lists one by one are still all counted.
seed_clean "$root"
for i in $(seq 1 25); do
    printf 'x\n' > "$root/etc/f$i"
    chmod 664 "$root/etc/f$i"
done
expect_fail 'many group-writable files' "$root" 'FAIL [mode]: 5 more such paths' "${paths[@]}"
grep -Fq 'FAIL: 25 trace(s) of the build machine' "$tmp/err" || { echo 'FAIL: wrong count for many findings' >&2; exit 1; }

seed_clean "$root"
printf 'ELF\000%s/build_dir/gcc/libstdc++-v3/src/debug.cc\000tail' "$build_a" > "$root/usr/lib/libstdc++.so.6"
chmod 644 "$root/usr/lib/libstdc++.so.6"
expect_fail 'build path in a binary file' "$root" 'FAIL [build-path]: /usr/lib/libstdc++.so.6 holds the path of a build directory' "${paths[@]}"

# The second path counts as much as the first.
seed_clean "$root"
printf 'built in %s\n' "$build_b" > "$root/etc/banner"
chmod 644 "$root/etc/banner"
expect_fail 'second build path in a text file' "$root" 'FAIL [build-path]: /etc/banner holds the path of a build directory' "${paths[@]}"
expect_pass 'that file with only the first path given' "$root" --build-path "$build_a"

# A path counts as whole components. The text after it decides.
write_banner() {
    printf '%b' "$1" > "$root/etc/banner"
    chmod 644 "$root/etc/banner"
}
short=(--build-path /bld)
seed_clean "$root"
write_banner 'openwrt/bld_dir/toolchain/gcc/libstdc++-v3/src/debug.cc\n'
expect_pass 'remapped path that only starts like the work directory' "$root" "${short[@]}"
write_banner 'made by /blder and /bld-2 and /bld.old and /bld+x and /bld~\n'
expect_pass 'longer names that start like the work directory' "$root" "${short[@]}"
write_banner 'cc -I/bld/include x.c\n'
expect_fail 'path after an option letter' "$root" 'FAIL [build-path]: /etc/banner' "${short[@]}"
write_banner 'dir=/bld\n'
expect_fail 'path at the end of a line' "$root" 'FAIL [build-path]: /etc/banner' "${short[@]}"
write_banner 'dir=/bld'
expect_fail 'path at the end of the file' "$root" 'FAIL [build-path]: /etc/banner' "${short[@]}"
write_banner 'dir="/bld" x\n'
expect_fail 'path before a quote' "$root" 'FAIL [build-path]: /etc/banner' "${short[@]}"
write_banner 'A\0000/bld\0000B'
expect_fail 'path before a NUL byte' "$root" 'FAIL [build-path]: /etc/banner' "${short[@]}"
write_banner '/bld:/usr/bin\n'
expect_fail 'path before a colon' "$root" 'FAIL [build-path]: /etc/banner' "${short[@]}"

# The characters of a path stand for themselves.
# shellcheck disable=SC2016
odd_path='/b.ild/c++/[x]/a|b/$HOME/(y)'
odd=(--build-path "$odd_path")
seed_clean "$root"
# shellcheck disable=SC2016
write_banner '/bXild/c++/[x]/a|b/$HOME/(y)/f and /b.ild/c/[x]/a|b/$HOME/(y)/f and /b.ild/c++/x/a|b/$HOME/(y)/f\n'
expect_pass 'text that a pattern would match and the path does not' "$root" "${odd[@]}"
write_banner "see $odd_path/f\n"
expect_fail 'path with pattern characters' "$root" 'FAIL [build-path]: /etc/banner' "${odd[@]}"

# A file outside the root filesystem is searched for build paths too.
seed_clean "$root"
printf 'ELF\000debug\000.\000arch/mips/vdso/vgettimeofday.c\000' > "$tmp/vdso.so.dbg"
expect_pass 'clean extra file' "$root" "${paths[@]}" --file "$tmp/vdso.so.dbg"
printf 'ELF\000debug\000%s/build_dir/linux\000' "$build_a" > "$tmp/vdso.so.dbg"
expect_fail 'build path in an extra file' "$root" "FAIL [build-path]: $tmp/vdso.so.dbg holds the path of a build directory" "${paths[@]}" --file "$tmp/vdso.so.dbg"
printf 'clean\n' > "$tmp/other.dbg"
expect_fail 'build path in the second extra file' "$root" "FAIL [build-path]: $tmp/vdso.so.dbg" "${paths[@]}" --file "$tmp/other.dbg" --file "$tmp/vdso.so.dbg"
status=0
run_check "$root" "${paths[@]}" --file "$tmp/no-such-file" || status=$?
if [ "$status" -ne 1 ] || ! grep -Fq 'file to search does not exist' "$tmp/err"; then
    echo 'FAIL: a missing extra file must fail' >&2
    exit 1
fi

# Both kinds are reported in one run.
seed_clean "$root"
printf 'built in %s\n' "$build_a" > "$root/etc/banner"
chmod 664 "$root/etc/banner"
expect_fail 'mode and build path together' "$root" 'FAIL [build-path]: /etc/banner holds the path of a build directory' "${paths[@]}"
grep -Fq 'FAIL [mode]: /etc/banner' "$tmp/err" || { echo 'FAIL: mode finding missing next to a build path' >&2; exit 1; }
grep -Fq 'FAIL: 2 trace(s) of the build machine' "$tmp/err" || { echo 'FAIL: wrong count for two findings' >&2; exit 1; }

# A file the check cannot read must not pass. Root reads every file, so
# this case needs an ordinary user.
if [ "$(id -u)" -ne 0 ]; then
    seed_clean "$root"
    chmod 000 "$root/etc/banner"
    status=0
    run_check "$root" "${paths[@]}" || status=$?
    if [ "$status" -ne 1 ] || ! grep -Fq 'could not read every file' "$tmp/err"; then
        printf 'FAIL: unreadable file: expected a failure, got %d\n' "$status" >&2
        cat "$tmp/err" >&2
        exit 1
    fi
fi

seed_clean "$root"
expect_usage 'no arguments'
expect_usage 'no build path' --rootfs "$root"
expect_usage 'no root filesystem' --build-path "$build_a"
expect_usage 'relative build path' --rootfs "$root" --build-path build/openwrt
expect_usage 'root directory as build path' --rootfs "$root" --build-path /
expect_usage 'empty build path' --rootfs "$root" --build-path ''
expect_usage 'unknown option' --rootfs "$root" --build-path "$build_a" --other
expect_usage 'file option without a file' --rootfs "$root" --build-path "$build_a" --file

status=0
bash "$checker" --rootfs "$tmp/missing" "${paths[@]}" > "$tmp/out" 2> "$tmp/err" || status=$?
[ "$status" -eq 1 ] || { echo 'FAIL: a missing root filesystem must fail' >&2; exit 1; }
ln -s "$root" "$tmp/rootlink"
status=0
bash "$checker" --rootfs "$tmp/rootlink" "${paths[@]}" > "$tmp/out" 2> "$tmp/err" || status=$?
[ "$status" -eq 1 ] || { echo 'FAIL: a link in place of the root filesystem must fail' >&2; exit 1; }

printf 'PASS: check-build-host self-test\n'
