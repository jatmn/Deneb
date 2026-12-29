#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# Check that tools/ppm-to-png.c is lossless on the PPM form deneb-ui writes
# and rejects PPM variants deneb-ui does not write, and that
# tools/convert-ui-screenshots.sh names its output after each screenshot and
# never replaces an existing PNG with a failed conversion.

set -eu

# shellcheck source=tools/fixture-pixels.sh
. "$(dirname "$0")/fixture-pixels.sh"

build_ppm_reader -DLODEPNG_NO_COMPILE_DISK -o "$work_dir/png-to-ppm"

# Any committed binary file serves as arbitrary pixel bytes, repeated to fill
# a full screen.
pixel_source=$repo_root/assets/branding/deneb-boot-320x240.png

# write_ppm NAME HEADER PIXEL_BYTES
write_ppm() {
    {
        printf '%b' "$2"
        cat "$pixel_source" "$pixel_source" "$pixel_source" | head -c "$3"
    } > "$work_dir/$1.ppm"
}

# 320x240 is the screen size; 37x21 is an arbitrary odd size.
write_ppm screen 'P6\n320 240\n255\n' 230400
write_ppm odd 'P6\n37 21\n255\n' 2331

# Directory names with a space, as a Windows checkout path may have.
ppm_dir="$work_dir/ppm dir"
output_dir="$work_dir/output dir"
mkdir "$ppm_dir" "$output_dir"
cp "$work_dir/screen.ppm" "$ppm_dir/home.ppm"
cp "$work_dir/odd.ppm" "$ppm_dir/print-menu.ppm"
printf 'stale' > "$output_dir/home.png"
expected_files='home.png
print-menu.png'
sh "$repo_root/tools/convert-ui-screenshots.sh" "$ppm_dir" "$output_dir" > "$work_dir/listing" ||
    fail "convert-ui-screenshots.sh failed"

# Exercise the same converter directly on valid and malformed input.
for name in screen odd; do
    "$ppm_dir/ppm-to-png" < "$work_dir/$name.ppm" > "$work_dir/$name.png" ||
        fail "converter failed on $name"
    check_pixels "$work_dir/png-to-ppm" "$work_dir/$name.png" "$work_dir/$name.back.ppm" "$work_dir/$name.ppm"
done

write_ppm greymap 'P5\n37 21\n255\n' 2331
write_ppm deep 'P6\n37 21\n65535\n' 4662
write_ppm truncated 'P6\n37 21\n255\n' 2330
write_ppm huge 'P6\n4097 1\n255\n' 12291
# No whitespace after the header: the first pixel byte takes its place.
write_ppm glued 'P6\n37 21\n255' 2332
: > "$work_dir/empty.ppm"
for name in greymap deep truncated huge glued empty; do
    reject_conversion "$ppm_dir/ppm-to-png" "$name" < "$work_dir/$name.ppm" > "$work_dir/$name.png"
    [ ! -s "$work_dir/$name.png" ] || fail "converter wrote output for rejected $name"
done

[ "$(cat "$work_dir/listing")" = "$output_dir/home.png
$output_dir/print-menu.png" ] || fail "convert-ui-screenshots.sh printed unexpected paths"
[ "$(ls -A "$output_dir")" = "$expected_files" ] || fail "unexpected files after conversion"
check_pixels "$work_dir/png-to-ppm" "$output_dir/home.png" "$work_dir/home.ppm" "$work_dir/screen.ppm"
check_pixels "$work_dir/png-to-ppm" "$output_dir/print-menu.png" "$work_dir/print-menu.ppm" "$work_dir/odd.ppm"

cp "$work_dir/truncated.ppm" "$ppm_dir/home.ppm"
cp "$output_dir/home.png" "$work_dir/home.before.png"
if sh "$repo_root/tools/convert-ui-screenshots.sh" "$ppm_dir" "$output_dir" >/dev/null 2>&1; then
    fail "convert-ui-screenshots.sh accepted a damaged screenshot"
fi
cmp -s "$output_dir/home.png" "$work_dir/home.before.png" ||
    fail "a failed conversion replaced an existing PNG"
[ "$(ls -A "$output_dir")" = "$expected_files" ] || fail "a failed conversion left a partial file"

printf 'ppm-to-png self-test: PASS\n'
