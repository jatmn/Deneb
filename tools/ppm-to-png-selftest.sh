#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# Check that tools/ppm-to-png.c is lossless on the PPM form deneb-ui writes,
# and that it rejects PPM variants deneb-ui does not write.

set -eu

repo_root=$(cd "$(dirname "$0")/.." && pwd)
lodepng_dir=$repo_root/common/lodepng
work_dir=$(mktemp -d)
cleanup() {
    rm -rf "$work_dir"
}
trap cleanup EXIT

fail() {
    echo "ppm-to-png self-test: $*" >&2
    exit 1
}

# Decode a PNG on stdin back to the PPM form deneb-ui writes.
cat > "$work_dir/png-to-ppm.c" <<'EOF'
#include <stdio.h>

#include "lodepng.h"

int main(void)
{
    static unsigned char png[1u << 20];
    unsigned char *rgb = NULL;
    unsigned width = 0;
    unsigned height = 0;
    size_t size = fread(png, 1, sizeof(png), stdin);
    size_t pixels;

    if (lodepng_decode24(&rgb, &width, &height, png, size) != 0)
        return 1;
    pixels = (size_t)width * height * 3u;
    printf("P6\n%u %u\n255\n", width, height);
    return fwrite(rgb, 1, pixels, stdout) == pixels ? 0 : 1;
}
EOF

cc -O2 -DLODEPNG_NO_COMPILE_ENCODER -DLODEPNG_NO_COMPILE_DISK -DLODEPNG_NO_COMPILE_CPP \
    -I"$lodepng_dir" -o "$work_dir/png-to-ppm" "$work_dir/png-to-ppm.c" "$lodepng_dir/lodepng.c"
cc -O2 -DLODEPNG_NO_COMPILE_DECODER -DLODEPNG_NO_COMPILE_DISK -DLODEPNG_NO_COMPILE_CPP \
    -I"$lodepng_dir" -o "$work_dir/ppm-to-png" \
    "$repo_root/tools/ppm-to-png.c" "$lodepng_dir/lodepng.c"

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
for name in screen odd; do
    "$work_dir/ppm-to-png" < "$work_dir/$name.ppm" > "$work_dir/$name.png" ||
        fail "converter failed on $name"
    "$work_dir/png-to-ppm" < "$work_dir/$name.png" > "$work_dir/$name.back.ppm" ||
        fail "converter wrote an unreadable PNG for $name"
    cmp -s "$work_dir/$name.ppm" "$work_dir/$name.back.ppm" ||
        fail "converter changed pixels for $name"
done

write_ppm greymap 'P5\n37 21\n255\n' 2331
write_ppm deep 'P6\n37 21\n65535\n' 4662
write_ppm truncated 'P6\n37 21\n255\n' 2330
write_ppm huge 'P6\n4097 1\n255\n' 12291
# No whitespace after the header: the first pixel byte takes its place.
write_ppm glued 'P6\n37 21\n255' 2332
: > "$work_dir/empty.ppm"
for name in greymap deep truncated huge glued empty; do
    if "$work_dir/ppm-to-png" < "$work_dir/$name.ppm" > "$work_dir/$name.png" 2>/dev/null; then
        fail "converter accepted $name"
    fi
    [ ! -s "$work_dir/$name.png" ] || fail "converter wrote output for rejected $name"
done

printf 'ppm-to-png self-test: PASS\n'
