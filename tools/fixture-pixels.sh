#!/bin/sh
# SPDX-License-Identifier: MPL-2.0

# Host converter checks. Each caller gets its own files and compiles the
# decoder with its original options.
repo_root=$(cd "$(dirname "$0")/.." && pwd)
lodepng_dir=$repo_root/common/lodepng
work_dir=$(mktemp -d)
trap 'rm -rf -- "$work_dir"' EXIT

fail() {
    script=${0##*/}
    echo "${script%-selftest.sh} self-test: $*" >&2
    exit 1
}

decoder_cc() {
    cc -O2 -DLODEPNG_NO_COMPILE_ENCODER -DLODEPNG_NO_COMPILE_CPP -I"$lodepng_dir" "$@"
}

build_ppm_reader() {
    decoder_cc "$@" "$repo_root/tools/fixtures/png-to-ppm.c" "$lodepng_dir/lodepng.c"
}

# Compare files after a successful conversion so a partial write cannot pass.
check_pixels() {
    "$1" < "$2" > "$3" || fail "converter failed on $2"
    cmp -s "$3" "$4" || fail "wrong pixels in $3 for $2"
}

reject_conversion() {
    if "$1" 2>/dev/null; then
        fail "converter accepted $2"
    fi
}
