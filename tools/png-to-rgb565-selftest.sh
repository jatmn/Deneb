#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# Hold the splash converter, tools/png-to-rgb565.c, to generated PNG fixtures:
# every scanline filter in RGB and RGBA, and every input it must reject. The
# expected RGB565 bytes come from the fixture pixels, not from the PNG decoder.

set -eu

if [ "$#" -ne 0 ]; then
    echo "Usage: $0" >&2
    exit 2
fi

repo_root=$(cd "$(dirname "$0")/.." && pwd)
lodepng_dir=$repo_root/common/lodepng
work_dir=$(mktemp -d)
trap 'rm -rf "$work_dir"' EXIT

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

enum { MIXED = 5 };
static unsigned char rgba[W * H * 4u];

static void encode(const char *path, LodePNGColorType color, unsigned depth,
                   unsigned width, unsigned height, unsigned filter)
{
    unsigned char filters[H];
    LodePNGState state;
    unsigned char *png = NULL;
    size_t size = 0;
    lodepng_state_init(&state);
    state.encoder.auto_convert = 0;
    state.encoder.filter_palette_zero = 0;
    state.info_png.interlace_method = !strcmp(path, "interlaced.png");
    state.encoder.filter_strategy = state.info_png.interlace_method ? LFS_ZERO : LFS_PREDEFINED;
    state.encoder.predefined_filters = filters;
    for (unsigned i = 0; i < H; i++)
        filters[i] = filter == MIXED ? i % 5 : filter;
    state.info_png.color.colortype = color;
    state.info_png.color.bitdepth = depth;
    if (lodepng_encode(&png, &size, rgba, width, height, &state) != 0)
        exit(1);
    /* The image data checksum precedes the final 12-byte IEND chunk. */
    if (!strcmp(path, "badcrc.png"))
        png[size - 13u] ^= 1u;
    FILE *out = fopen(path, "wb");
    if (!out || fwrite(png, 1, size, out) != size || fclose(out))
        exit(1);
    lodepng_state_cleanup(&state);
    free(png);
}

int main(void)
{
    static unsigned char rgb565[W * H * 2u];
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
        rgb565[i * 2u] = (unsigned char)(((p[1] >> 2) << 5) | (p[2] >> 3));
        rgb565[i * 2u + 1u] = (unsigned char)((p[0] & 0xf8u) | (p[1] >> 5));
    }

    static const char *const suffix[] = {"0", "1", "2", "3", "4", "mixed"};
    for (unsigned filter = 0; filter <= MIXED; filter++) {
        char path[32];
        snprintf(path, sizeof(path), "rgb-%s.png", suffix[filter]);
        encode(path, LCT_RGB, 8, W, H, filter);
        snprintf(path, sizeof(path), "rgba-%s.png", suffix[filter]);
        encode(path, LCT_RGBA, 8, W, H, filter);
    }
    encode("depth16.png", LCT_RGB, 16, W, H, MIXED);
    encode("grey.png", LCT_GREY, 8, W, H, MIXED);
    encode("interlaced.png", LCT_RGBA, 8, W, H, MIXED);
    encode("small.png", LCT_RGBA, 8, 160, 120, MIXED);
    encode("home.png", LCT_RGBA, 8, 116, 116, MIXED);
    encode("badcrc.png", LCT_RGBA, 8, W, H, MIXED);
    return fwrite(rgb565, 1, sizeof(rgb565), stdout) != sizeof(rgb565);
}
EOF

cc -O2 -DLODEPNG_NO_COMPILE_DECODER -DLODEPNG_NO_COMPILE_DISK -DLODEPNG_NO_COMPILE_CPP \
    -I"$lodepng_dir" -o "$work_dir/fixture" "$work_dir/fixture.c" "$lodepng_dir/lodepng.c"
# Compile the decoder once for the boot and Home converters.
decoder_cc() {
    cc -O2 -DLODEPNG_NO_COMPILE_ENCODER -DLODEPNG_NO_COMPILE_DISK -DLODEPNG_NO_COMPILE_CPP \
        -I"$lodepng_dir" "$@"
}
decoder_cc -c "$lodepng_dir/lodepng.c" -o "$work_dir/decoder.o"
decoder_cc -o "$work_dir/png-to-rgb565" "$repo_root/tools/png-to-rgb565.c" "$work_dir/decoder.o"

accepted='rgb-0 rgb-1 rgb-2 rgb-3 rgb-4 rgb-mixed rgba-0 rgba-1 rgba-2 rgba-3 rgba-4 rgba-mixed'
rejected='depth16 grey interlaced small home badcrc truncated empty'

(cd "$work_dir" && ./fixture > expected.rgb565) || fail "cannot generate PNG fixtures"
[ "$(wc -c < "$work_dir/expected.rgb565")" -eq 153600 ] || fail "bad expected image"
head -c 2000 "$work_dir/rgba-mixed.png" > "$work_dir/truncated.png"
: > "$work_dir/empty.png"

for name in $accepted; do
    output=$work_dir/$name.rgb565
    "$work_dir/png-to-rgb565" < "$work_dir/$name.png" > "$output" ||
        fail "converter failed on $name"
    cmp -s "$output" "$work_dir/expected.rgb565" ||
        fail "converter produced wrong pixels for $name"
done
for name in $rejected; do
    if "$work_dir/png-to-rgb565" < "$work_dir/$name.png" \
        > "$work_dir/$name.rgb565" 2>/dev/null; then
        fail "converter accepted $name"
    fi
done
# The smaller fixture encodes the first 116*116 pixels of the same buffer.
decoder_cc -DDENEB_HOME_MARK -o "$work_dir/home-convert" "$repo_root/tools/png-to-rgb565.c" "$work_dir/decoder.o"
"$work_dir/home-convert" < "$work_dir/home.png" > "$work_dir/home.rgb565"
head -c 26912 "$work_dir/expected.rgb565" > "$work_dir/home-expected.rgb565"
cmp "$work_dir/home-expected.rgb565" "$work_dir/home.rgb565" || fail "wrong Home pixels"
if "$work_dir/home-convert" < "$work_dir/rgb-mixed.png" > /dev/null 2>&1; then
    fail "Home converter accepted a splash"
fi

# Exercise export rollback without needing librsvg or touching the checkout.
(
    cd "$work_dir"
    mkdir -p tools assets/branding ui/src/assets bin
    ln -s "$repo_root/common" common
    cp "$repo_root/tools/render-deneb-mark.sh" "$repo_root/tools/png-to-rgb565.c" tools/
    icon=assets/branding/deneb-mark-192.png
    home=ui/src/assets/deneb_logo_116.inc
    : > assets/branding/deneb-mark.svg
    echo original-icon > "$icon"
    echo original-home > "$home"
    # Stand in for the renderer with the generated PNG fixture.
    printf '%s\n' '#!/bin/sh' 'cat home.png' > bin/rsvg-convert
    cat > bin/mv <<'EOF'
#!/bin/sh
if [ "$3" = ui/src/assets/deneb_logo_116.inc ]; then
    cmp -s home.png assets/branding/deneb-mark-192.png || exit 1
    exit 72
fi
exec /usr/bin/mv "$@"
EOF
    chmod +x bin/mv bin/rsvg-convert
    result=0
    PATH="$work_dir/bin:$PATH" bash tools/render-deneb-mark.sh --write || result=$?
    [ "$result" -eq 72 ] || fail "did not exercise the second rename"
    [ "$(cat "$icon")" = original-icon ] || fail "site icon was not restored"
    [ "$(cat "$home")" = original-home ] || fail "Home export was modified"
)
printf 'png-to-rgb565 self-test: PASS\n'
