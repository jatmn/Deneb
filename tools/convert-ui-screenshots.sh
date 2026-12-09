#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# Convert every PPM_DIR/NAME.ppm written by `deneb-ui --screenshot-dir` to
# OUTPUT_DIR/NAME.png and print each PNG path:
#
#     sh tools/convert-ui-screenshots.sh PPM_DIR OUTPUT_DIR
#
# tools/capture-ui-screens.ps1 runs this inside WSL. The converter is
# tools/ppm-to-png.c, compiled into PPM_DIR. A PNG replaces an existing one
# only after its conversion succeeds.

set -eu

if [ "$#" -ne 2 ]; then
    echo "Usage: $0 PPM_DIR OUTPUT_DIR" >&2
    exit 2
fi
ppm_dir=$1
output_dir=$2
repo_root=$(cd "$(dirname "$0")/.." && pwd)
lodepng_dir=$repo_root/common/lodepng

partial=
cleanup() {
    [ -z "$partial" ] || rm -f "$partial"
}
trap cleanup EXIT

cc -O2 -DLODEPNG_NO_COMPILE_DECODER -DLODEPNG_NO_COMPILE_DISK -DLODEPNG_NO_COMPILE_CPP \
    -I"$lodepng_dir" -o "$ppm_dir/ppm-to-png" \
    "$repo_root/tools/ppm-to-png.c" "$lodepng_dir/lodepng.c"

mkdir -p "$output_dir"
for ppm in "$ppm_dir"/*.ppm; do
    name=$(basename "$ppm" .ppm).png
    # Same directory as the destination, so the final move is a rename.
    partial=$output_dir/.$name.partial
    "$ppm_dir/ppm-to-png" < "$ppm" > "$partial"
    mv "$partial" "$output_dir/$name"
    partial=
    printf '%s\n' "$output_dir/$name"
done
