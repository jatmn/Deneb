#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Turn every screen capture in a saved console log into a PNG:
#
#     bash tools/panel-capture.sh CONSOLE_LOG OUTPUT_DIR
#
# A capture is what `panel_capture` of tools/panel-touch.sh prints on the
# printer: the framebuffer as gzip in hexadecimal between a
# PANEL_CAPTURE_BEGIN and a PANEL_CAPTURE_END line. Captures are numbered in
# log order and written as OUTPUT_DIR/capture-NNN.png. One that is cut
# short, damaged or not 16 bits per pixel is reported and skipped, and the
# exit status is then 1. The log is data: nothing in it is run.
#
# The PNG encoder is tools/ppm-to-png.c with the vendored LodePNG, compiled
# into a private temporary directory.

set -euo pipefail

if [[ $# -ne 2 ]]; then
    echo "Usage: $0 CONSOLE_LOG OUTPUT_DIR" >&2
    exit 2
fi
log=$1
output_dir=$2
repo_root=$(cd "$(dirname "$0")/.." && pwd)
lodepng_dir=$repo_root/common/lodepng

[[ -f $log ]] || { echo "panel-capture: no such log: $log" >&2; exit 2; }

work_dir=$(mktemp -d)
partial=
cleanup() {
    [[ -z $partial ]] || rm -f -- "$partial"
    rm -rf -- "$work_dir"
}
trap cleanup EXIT

cc -O2 -DLODEPNG_NO_COMPILE_DECODER -DLODEPNG_NO_COMPILE_DISK -DLODEPNG_NO_COMPILE_CPP \
    -I"$lodepng_dir" -o "$work_dir/ppm-to-png" \
    "$repo_root/tools/ppm-to-png.c" "$lodepng_dir/lodepng.c"

# Split the log into one hexadecimal file and one geometry file per capture.
# Serial consoles add carriage returns and hexdump pads its last line with
# spaces. A line that is not hexadecimal marks the capture as damaged
# instead of being dropped, so a corrupted capture cannot decode by chance.
tr -d '\r' < "$log" | awk -v dir="$work_dir" '
    /^PANEL_CAPTURE_BEGIN/ {
        n++
        name = sprintf("%s/%03d", dir, n)
        geometry = ($2 == "" ? "320,240" : $2) " " ($3 == "" ? "16" : $3)
        print geometry > (name ".geometry")
        close(name ".geometry")
        printf "" > (name ".hex")
        active = 1
        next
    }
    /^PANEL_CAPTURE_END/ {
        if (active) { print "end" > (name ".complete"); close(name ".complete"); close(name ".hex") }
        active = 0
        next
    }
    active {
        sub(/ +$/, "")
        if ($0 ~ /^([0-9a-f][0-9a-f])+$/) print > (name ".hex")
        else if ($0 != "") { print "bad" > (name ".damaged"); close(name ".damaged") }
    }
    END { if (active) close(name ".hex") }
'

mkdir -p "$output_dir"
failed=0
found=0
number=
skip() {
    echo "panel-capture: capture $number: $1" >&2
    failed=1
}
for hex in "$work_dir"/*.hex; do
    [[ -e $hex ]] || break
    found=$((found + 1))
    name=${hex%.hex}
    number=${name##*/}
    if [[ ! -e $name.complete ]]; then skip "no end marker"; continue; fi
    if [[ -e $name.damaged ]]; then skip "a line is not hexadecimal"; continue; fi
    read -r size bits < "$name.geometry"
    width=${size%,*}
    height=${size#*,}
    if [[ ! $width =~ ^[1-9][0-9]{0,3}$ || ! $height =~ ^[1-9][0-9]{0,3}$ ]]; then
        skip "unreadable size '$size'"
        continue
    fi
    if [[ $bits != 16 ]]; then skip "$bits bits per pixel, expected 16"; continue; fi

    # Hexadecimal to bytes. The escapes are expanded by printf, which can
    # write the zero bytes a shell variable cannot hold.
    sed 's/../\\x&/g' "$hex" | while IFS= read -r line; do printf '%b' "$line"; done > "$name.gz"
    if ! gzip -dc < "$name.gz" > "$name.raw" 2>/dev/null; then skip "not a complete gzip stream"; continue; fi
    if [[ $(wc -c < "$name.raw") -ne $((width * height * 2)) ]]; then
        skip "$(wc -c < "$name.raw") bytes, expected $((width * height * 2))"
        continue
    fi

    # RGB565, low byte first, to the binary PPM that ppm-to-png reads. awk
    # writes one line of printf escapes per pixel row.
    {
        printf 'P6\n%d %d\n255\n' "$width" "$height"
        od -An -v -tu1 -w2 "$name.raw" | awk -v width="$width" '
            {
                v = $1 + $2 * 256
                r = int(v / 2048); g = int(v / 32) % 64; b = v % 32
                row = row sprintf("\\x%02x\\x%02x\\x%02x", r * 8 + int(r / 4), g * 4 + int(g / 16), b * 8 + int(b / 4))
                if (NR % width == 0) { print row; row = "" }
            }' | while IFS= read -r row; do printf '%b' "$row"; done
    } > "$name.ppm"

    png=$output_dir/capture-$number.png
    # Same directory as the destination, so the final move is a rename.
    partial=$output_dir/.capture-$number.partial
    "$work_dir/ppm-to-png" < "$name.ppm" > "$partial"
    mv "$partial" "$png"
    partial=
    echo "$png"
done

if [[ $found -eq 0 ]]; then
    echo "panel-capture: no capture in $log" >&2
    exit 1
fi
exit "$failed"
