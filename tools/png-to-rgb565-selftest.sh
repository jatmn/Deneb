#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# Hold both splash converters, tools/png-to-rgb565.c and
# tools/png-to-rgb565.ps1, to the same generated PNG fixtures: every scanline
# filter in RGB and RGBA, and every input they must reject. The expected
# RGB565 bytes come from the fixture pixels, not from either PNG decoder.
#
# The PowerShell half needs pwsh. Without it that half is skipped, unless
# --require-powershell is given.

set -eu

require_powershell=0
case "${1:-}" in
    '') ;;
    --require-powershell) require_powershell=1 ;;
    *) echo "Usage: $0 [--require-powershell]" >&2; exit 2 ;;
esac

repo_root=$(cd "$(dirname "$0")/.." && pwd)
lodepng_dir=$repo_root/common/lodepng
work_dir=$(mktemp -d)
cleanup() {
    rm -rf "$work_dir"
}
trap cleanup EXIT

fail() {
    echo "png-to-rgb565 self-test: $*" >&2
    exit 1
}

cat > "$work_dir/fixture.c" <<'EOF'
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lodepng.h"

#define W 320u
#define H 240u

int main(int argc, char **argv)
{
    static unsigned char rgba[W * H * 4u];
    static unsigned char rgb[W * H * 3u];
    static unsigned char rgb565[W * H * 2u];
    static unsigned char filters[H];
    const unsigned char *raw = rgba;
    const char *name = argc == 2 ? argv[1] : "";
    LodePNGState state;
    unsigned char *png = NULL;
    size_t png_size = 0;
    unsigned width = W;
    unsigned height = H;
    unsigned seed = 0x12345678u;
    unsigned i;

    /* Smooth and noisy rows, so every filter and Paeth branch has work. */
    for (i = 0; i < W * H; i++) {
        unsigned x = i % W;
        unsigned y = i / W;
        unsigned char *p = rgba + i * 4u;

        seed = seed * 1664525u + 1013904223u;
        if (y % 3u == 0) {
            p[0] = (unsigned char)(seed >> 24);
            p[1] = (unsigned char)(seed >> 16);
            p[2] = (unsigned char)(seed >> 8);
        } else {
            p[0] = (unsigned char)(x + y);
            p[1] = (unsigned char)(x * 2u);
            p[2] = (unsigned char)(255u - y);
        }
        p[3] = (unsigned char)(seed >> 4);
        memcpy(rgb + i * 3u, p, 3);
        rgb565[i * 2u] = (unsigned char)(((p[1] >> 2) << 5) | (p[2] >> 3));
        rgb565[i * 2u + 1u] = (unsigned char)((p[0] & 0xf8u) | (p[1] >> 5));
    }
    for (i = 0; i < H; i++)
        filters[i] = (unsigned char)(i % 5u);

    if (strcmp(name, "expected") == 0)
        return fwrite(rgb565, 1, sizeof(rgb565), stdout) == sizeof(rgb565) ? 0 : 1;

    lodepng_state_init(&state);
    state.encoder.auto_convert = 0;
    state.encoder.filter_palette_zero = 0;
    state.encoder.filter_strategy = LFS_PREDEFINED;
    state.encoder.predefined_filters = filters;
    state.info_raw.colortype = LCT_RGBA;
    state.info_png.color.colortype = LCT_RGBA;

    if (strncmp(name, "rgb-", 4) == 0 || strncmp(name, "rgba-", 5) == 0) {
        const char *filter = strchr(name, '-') + 1;

        if (name[3] == '-') {
            raw = rgb;
            state.info_raw.colortype = LCT_RGB;
            state.info_png.color.colortype = LCT_RGB;
        }
        if (filter[0] >= '0' && filter[0] <= '4' && filter[1] == '\0')
            memset(filters, filter[0] - '0', sizeof(filters));
        else if (strcmp(filter, "mixed") != 0)
            return 2;
    } else if (strcmp(name, "depth16") == 0) {
        state.info_png.color.colortype = LCT_RGB;
        state.info_png.color.bitdepth = 16;
    } else if (strcmp(name, "grey") == 0) {
        state.info_png.color.colortype = LCT_GREY;
    } else if (strcmp(name, "interlaced") == 0) {
        state.encoder.filter_strategy = LFS_ZERO;
        state.info_png.interlace_method = 1;
    } else if (strcmp(name, "small") == 0) {
        width = 160;
        height = 120;
    } else if (strcmp(name, "badcrc") != 0) {
        return 2;
    }

    if (lodepng_encode(&png, &png_size, raw, width, height, &state) != 0)
        return 1;
    /* The 12-byte IEND chunk is last, so this is the image data checksum. */
    if (strcmp(name, "badcrc") == 0)
        png[png_size - 13u] ^= 1u;
    return fwrite(png, 1, png_size, stdout) == png_size ? 0 : 1;
}
EOF

cc -O2 -DLODEPNG_NO_COMPILE_DECODER -DLODEPNG_NO_COMPILE_DISK -DLODEPNG_NO_COMPILE_CPP \
    -I"$lodepng_dir" -o "$work_dir/fixture" "$work_dir/fixture.c" "$lodepng_dir/lodepng.c"
cc -O2 -DLODEPNG_NO_COMPILE_ENCODER -DLODEPNG_NO_COMPILE_DISK -DLODEPNG_NO_COMPILE_CPP \
    -I"$lodepng_dir" -o "$work_dir/png-to-rgb565" \
    "$repo_root/tools/png-to-rgb565.c" "$lodepng_dir/lodepng.c"

accepted='rgb-0 rgb-1 rgb-2 rgb-3 rgb-4 rgb-mixed rgba-0 rgba-1 rgba-2 rgba-3 rgba-4 rgba-mixed'
rejected='depth16 grey interlaced small badcrc truncated empty'

"$work_dir/fixture" expected > "$work_dir/expected.rgb565"
[ "$(wc -c < "$work_dir/expected.rgb565")" -eq 153600 ] || fail "bad expected image"
for name in $accepted depth16 grey interlaced small badcrc; do
    "$work_dir/fixture" "$name" > "$work_dir/$name.png" || fail "cannot generate $name"
done
head -c 2000 "$work_dir/rgba-mixed.png" > "$work_dir/truncated.png"
: > "$work_dir/empty.png"

convert_c() {
    "$work_dir/png-to-rgb565" < "$1" > "$2"
}

convert_powershell() {
    pwsh -NoProfile -NonInteractive -File "$repo_root/tools/png-to-rgb565.ps1" \
        -PngPath "$1" -OutputPath "$2"
}

check_converter() {
    label=$1
    convert=$2
    for name in $accepted; do
        output=$work_dir/$label-$name.rgb565
        "$convert" "$work_dir/$name.png" "$output" ||
            fail "$label converter failed on $name"
        cmp -s "$output" "$work_dir/expected.rgb565" ||
            fail "$label converter produced wrong pixels for $name"
    done
    for name in $rejected; do
        output=$work_dir/$label-$name.rgb565
        if "$convert" "$work_dir/$name.png" "$output" 2>/dev/null; then
            fail "$label converter accepted $name"
        fi
    done
}

check_converter C convert_c
if command -v pwsh >/dev/null 2>&1; then
    check_converter PowerShell convert_powershell
    printf 'png-to-rgb565 self-test: PASS (C and PowerShell)\n'
elif [ "$require_powershell" -eq 1 ]; then
    fail "pwsh is required but was not found"
else
    printf 'png-to-rgb565 self-test: PASS (C only; pwsh not found)\n'
fi
