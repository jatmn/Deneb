#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Generate the panel artwork only in the disposable OpenWrt build tree.
set -euo pipefail
repo=$(cd "$(dirname "$0")/../.." && pwd)
out=${1:?fbtft overlay directory required}
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

cc -O2 -DLODEPNG_NO_COMPILE_ENCODER -DLODEPNG_NO_COMPILE_DISK -DLODEPNG_NO_COMPILE_CPP \
    -I"$repo/common/lodepng" -o "$tmp/convert" \
    "$repo/tools/png-to-rgb565.c" "$repo/common/lodepng/lodepng.c"
"$tmp/convert" < "$repo/assets/branding/deneb-boot-320x240.png" > "$tmp/deneb-splash.rgb565"
(cd "$tmp" && sha256sum --strict -c "$repo/assets/branding/deneb-splash.rgb565.sha256")

# Kernel XZ_SINGLE can decode this CRC32 stream directly into screen_buffer.
xz --threads=1 --check=crc32 --lzma2=dict=256KiB -c "$tmp/deneb-splash.rgb565" > "$tmp/boot.xz"
mkdir -p "$out"
cp "$repo"/image/splash/deneb-*.h "$out/"
LC_ALL=C od -An -v -tu1 "$tmp/boot.xz" | awk '{ for (i=1; i<=NF; i++) printf "%s,", $i; print "" }' \
    > "$out/deneb-art.inc"
