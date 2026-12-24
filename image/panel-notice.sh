#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Convert the panel notice of the controller repair to the framebuffer's
# format, in the staged package only. build.sh --controller-repair runs it.
#
# usage: image/panel-notice.sh PACKAGE_FILES_DIR
set -euo pipefail
repo=$(cd "$(dirname "$0")/.." && pwd)
files=${1:?package files directory required}
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT

cc -O2 -DLODEPNG_NO_COMPILE_ENCODER -DLODEPNG_NO_COMPILE_DISK -DLODEPNG_NO_COMPILE_CPP \
    -I"$repo/common/lodepng" -o "$tmp/convert" \
    "$repo/tools/png-to-rgb565.c" "$repo/common/lodepng/lodepng.c"
"$tmp/convert" < "$files/controller-update-320x240.png" > "$tmp/notice"
[[ $(stat -c %s -- "$tmp/notice") == 153600 ]]
install -m0644 "$tmp/notice" "$files/controller-update.rgb565"
