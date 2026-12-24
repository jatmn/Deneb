#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Host checks for the console touchscreen helpers:
#
# - tools/panel-touch.sh writes the expected input events under dash and,
#   when installed, BusyBox ash, refuses points off the screen, and stays
#   pasteable: one complete command of at most 250 characters per line;
# - its calibration inverts touch_map_point() of
#   ui/src/drivers/touch_driver.h for every column and every row;
# - tools/panel-capture.sh turns a console log with carriage returns into
#   the exact pixels of the framebuffer and skips damaged captures.
#
# No printer is used. Whether the touchscreen reacts is a printer test.

set -euo pipefail

repo_root=$(cd "$(dirname "$0")/.." && pwd)
helper=$repo_root/tools/panel-touch.sh
work_dir=$(mktemp -d)
trap 'rm -rf -- "$work_dir"' EXIT

fail() {
    echo "panel-touch self-test: $*" >&2
    exit 1
}

shells=(dash)
if command -v busybox >/dev/null 2>&1 && busybox ash -c : 2>/dev/null; then
    shells+=("busybox ash")
fi

# Run helper commands in one shell with the touch device replaced by a file.
# Whole-second sleeps are skipped; the short pause keeps its real form.
run() {
    local shell=$1
    shift
    # shellcheck disable=SC2086,SC2016  # "busybox ash" is two words; the script runs in that shell.
    PANEL_TOUCH_DEVICE=$work_dir/events PANEL_FB_DEVICE=$work_dir/fb.raw PANEL_FB_SYSFS=$work_dir/sysfs \
        $shell -c 'sleep() { case $1 in *.*) command sleep "$1" ;; esac; }; . "$1"; shift; "$@"' sh "$helper" "$@"
}
events() {
    od -An -v -tx1 -w16 "$work_dir/events" | sed 's/^ //'
}

# Print the size of each write that a command makes to its stdout. A pipe in
# packet mode keeps the writes apart, however late they are read.
cat > "$work_dir/writes.c" <<'EOT'
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    int ends[2];
    char data[64];
    ssize_t size;

    if (argc < 2 || pipe2(ends, O_DIRECT))
        return 1;
    if (!fork()) {
        dup2(ends[1], 1);
        close(ends[0]);
        close(ends[1]);
        execvp(argv[1], argv + 1);
        _exit(127);
    }
    close(ends[1]);
    while ((size = read(ends[0], data, sizeof(data))) > 0)
        printf("%zd ", size);
    return 0;
}
EOT
cc -O2 -o "$work_dir/writes" "$work_dir/writes.c"

zero='00 00 00 00 00 00 00 00'
press="$zero 01 00 4a 01 01 00 00 00"
release="$zero 01 00 4a 01 00 00 00 00"
report="$zero 00 00 00 00 00 00 00 00"

for shell in "${shells[@]}"; do
    # Screen 160,200 is raw ABS_X 195 and ABS_Y 160 on the swapped panel.
    run "$shell" panel_tap 160 200
    expected="$zero 03 00 00 00 c3 00 00 00
$zero 03 00 01 00 a0 00 00 00
$press
$report
$release
$report"
    [[ $(events) == "$expected" ]] || fail "$shell: wrong events for a tap at 160 200"

    # The top row is raw -5: a negative value must fill all four bytes.
    run "$shell" panel_tap 319 0
    [[ $(events | sed -n 1,2p) == "$zero 03 00 00 00 fb ff ff ff
$zero 03 00 01 00 3f 01 00 00" ]] || fail "$shell: wrong position for a tap at 319 0"

    # The kernel refuses part of an event. The image's printf writes early
    # when a byte is 10 (row 15, columns 10 and 266): print in two pieces.
    # shellcheck disable=SC2016,SC2086  # As in run.
    writes=$("$work_dir/writes" $shell -c 'printf() { command printf "$@" | { dd bs=9 count=1 2>/dev/null; cat; }; }
        . "$1"; panel_press 266 15; panel_release' sh "$helper")
    [[ $writes == '16 16 16 16 16 16 ' ]] || fail "$shell: a tap was written in pieces of $writes"
    run "$shell" panel_tap 266 15
    [[ $(events | sed -n 1,2p) == "$zero 03 00 00 00 0a 00 00 00
$zero 03 00 01 00 0a 01 00 00" ]] || fail "$shell: wrong position for a tap at 266 15"

    # shellcheck disable=SC2016,SC2086  # As in run.
    if PANEL_TOUCH_DEVICE=/dev/full $shell -c '. "$1"; panel_tap 266 15' sh "$helper" 2> "$work_dir/errors"; then
        fail "$shell: a failed write looks like a tap"
    fi
    grep -q '^panel-touch: ' "$work_dir/errors" || fail "$shell: a failed write gives no message"

    for point in "320 5" "5 240" "-1 5" "08 5" "1e2 5" "5" "5 1000000000000000000000"; do
        : > "$work_dir/events"
        # shellcheck disable=SC2086  # The point is two arguments.
        if run "$shell" panel_tap $point 2>/dev/null; then fail "$shell: accepted a tap at '$point'"; fi
        [[ ! -s $work_dir/events ]] || fail "$shell: wrote events for a refused tap at '$point'"
    done
    if run "$shell" panel_drag 10 10 320 10 2>/dev/null; then fail "$shell: accepted a drag off the screen"; fi
    [[ ! -s $work_dir/events ]] || fail "$shell: wrote events for a refused drag"

    # A drag presses at its start, moves in steps of at most 12 pixels and
    # releases only after reaching its end.
    run "$shell" panel_drag 160 225 160 93
    mapfile -t lines < <(events)
    [[ ${lines[0]} == "$zero 03 00 00 00 dc 00 00 00" && ${lines[2]} == "$press" ]] ||
        fail "$shell: a drag does not start with a press at its first point"
    [[ ${lines[-2]} == "$release" && ${lines[-1]} == "$report" ]] || fail "$shell: a drag does not end with a release"
    [[ $(printf '%s\n' "${lines[@]}" | grep -c "^$press\$") == 1 ]] || fail "$shell: a drag presses more than once"
    # Twelve moves from raw 220 down to raw 88, eleven pixels apart.
    moves=$(printf '%s\n' "${lines[@]}" | awk '$9 == "03" && $11 == "00" { print $13 }' | tr '\n' ' ')
    [[ $moves == "dc d1 c6 bb b0 a5 9a 8f 84 79 6e 63 58 " ]] || fail "$shell: unexpected drag positions: $moves"
done

# Pasteable: short lines, and every line a complete command on its own.
awk 'length > 250 { exit 1 }' "$helper" || fail "a line of the helper is longer than 250 characters"
while IFS= read -r line; do
    dash -n -c "$line" 2>/dev/null || fail "not a complete command on one line: $line"
done < "$helper"

# The helper's raw values must map back to the same pixel through the
# touchscreen's own transform. The two axes are independent, so every
# column and every row along two diagonals covers the screen.
cat > "$work_dir/map.c" <<'EOF'
#include <stdio.h>

#include "touch_driver.h"

int main(void)
{
    int sx, sy, raw_x, raw_y, x, y, count = 0;

    while (scanf("%d %d %d %d", &sx, &sy, &raw_x, &raw_y) == 4) {
        touch_map_point(raw_x, raw_y, &x, &y);
        if (x != sx || y != sy) {
            printf("screen %d %d: raw %d %d maps to %d %d\n", sx, sy, raw_x, raw_y, x, y);
            return 1;
        }
        count++;
    }
    return count == 320 + 240 ? 0 : 2;
}
EOF
cc -O2 -I"$repo_root/ui/src/drivers" -o "$work_dir/map" "$work_dir/map.c"
# shellcheck disable=SC2016  # The loop runs in the helper's shell.
run dash eval 'x=0; while [ $x -le 319 ]; do y=$((x * 239 / 319)); echo "$x $y $(panel_raw $x $y)"; x=$((x + 1)); done
    y=0; while [ $y -le 239 ]; do x=$((319 - y * 319 / 239)); echo "$x $y $(panel_raw $x $y)"; y=$((y + 1)); done' > "$work_dir/points"
"$work_dir/map" < "$work_dir/points" || fail "the helper's calibration disagrees with touch_driver.h"

# A frame with every 16-bit value pattern that matters: each channel's
# extremes and a ramp. Expected PPM bytes are computed here, independently.
mkdir "$work_dir/sysfs" "$work_dir/out"
echo 320,240 > "$work_dir/sysfs/virtual_size"
echo 16 > "$work_dir/sysfs/bits_per_pixel"
awk 'BEGIN {
    for (i = 0; i < 320 * 240; i++) {
        v = (i < 4) ? (i == 0 ? 0 : i == 1 ? 63488 : i == 2 ? 2016 : 31) : (i * 7) % 65536
        printf "\\x%02x\\x%02x\n", v % 256, int(v / 256)
    }
}' | while IFS= read -r pixel; do printf '%b' "$pixel"; done > "$work_dir/fb.raw"
{
    printf 'P6\n320 240\n255\n'
    od -An -v -tu1 -w2 "$work_dir/fb.raw" | awk '{
        v = $1 + $2 * 256; r = int(v / 2048); g = int(v / 32) % 64; b = v % 32
        printf "\\x%02x\\x%02x\\x%02x\n", r * 8 + int(r / 4), g * 4 + int(g / 16), b * 8 + int(b / 4)
    }' | while IFS= read -r pixel; do printf '%b' "$pixel"; done
} > "$work_dir/expected.ppm"
# Pure red, green and blue must come out at full strength.
[[ $(od -An -v -tx1 -j18 -N9 "$work_dir/expected.ppm" | tr -d ' \n') == ff000000ff000000ff ]] ||
    fail "the expected image is wrong"

if ! command -v hexdump >/dev/null 2>&1; then
    # The printer has BusyBox hexdump. Without one here, print its format.
    hexdump() { od -An -v -tx1 -w40 | tr -d ' '; }
    export -f hexdump
    shells=(bash)
fi

# The log as a serial console saves it: prompts, carriage returns, a good
# capture, one cut short, one with a console message inside, and a
# capture at another depth.
{
    printf 'root@deneb:~# panel_capture\r\n'
    run "${shells[-1]}" panel_capture | sed 's/$/\r/'
    printf 'root@deneb:~# panel_capture\r\n'
    run "${shells[-1]}" panel_capture | sed -n '1,3p;$p'
    run "${shells[-1]}" panel_capture | sed '4i [  812.4] usb 1-1: USB disconnect'
    echo 24 > "$work_dir/sysfs/bits_per_pixel"
    run "${shells[-1]}" panel_capture
    printf 'PANEL_CAPTURE_BEGIN 320,240 16\n1f8b08\n'
} > "$work_dir/console.log"

status=0
bash "$repo_root/tools/panel-capture.sh" "$work_dir/console.log" "$work_dir/out" \
    > "$work_dir/listed" 2> "$work_dir/errors" || status=$?
[[ $status == 1 ]] || fail "damaged captures must give exit status 1, got $status"
[[ $(cat "$work_dir/listed") == "$work_dir/out/capture-001.png" ]] || fail "expected exactly the first capture as a PNG"
[[ $(find "$work_dir/out" -mindepth 1 | wc -l) == 1 ]] || fail "a damaged capture left a file behind"
for reason in "capture 002: not a complete gzip stream" "capture 003: a line is not hexadecimal" \
    "capture 004: 24 bits per pixel" "capture 005: no end marker"; do
    grep -q "$reason" "$work_dir/errors" || fail "missing report: $reason"
done

# Decode the PNG and compare every pixel with the expected image.
cat > "$work_dir/png-to-ppm.c" <<'EOF'
#include <stdio.h>
#include <stdlib.h>

#include "lodepng.h"

int main(int argc, char **argv)
{
    unsigned char *rgb = NULL;
    unsigned width = 0, height = 0;

    if (argc != 2 || lodepng_decode24_file(&rgb, &width, &height, argv[1]))
        return 1;
    printf("P6\n%u %u\n255\n", width, height);
    fwrite(rgb, 3, (size_t)width * height, stdout);
    free(rgb);
    return 0;
}
EOF
cc -O2 -DLODEPNG_NO_COMPILE_ENCODER -DLODEPNG_NO_COMPILE_CPP -I"$repo_root/common/lodepng" \
    -o "$work_dir/png-to-ppm" "$work_dir/png-to-ppm.c" "$repo_root/common/lodepng/lodepng.c"
"$work_dir/png-to-ppm" "$work_dir/out/capture-001.png" > "$work_dir/decoded.ppm"
cmp -s "$work_dir/decoded.ppm" "$work_dir/expected.ppm" || fail "the PNG differs from the framebuffer"

# A log without a capture is an error, and the log is never executed.
echo 'PANEL_CAPTURE_END; touch '"$work_dir"'/ran' > "$work_dir/empty.log"
if bash "$repo_root/tools/panel-capture.sh" "$work_dir/empty.log" "$work_dir/out" 2>/dev/null; then
    fail "a log without a capture must fail"
fi
[[ ! -e $work_dir/ran ]] || fail "the log was executed"

echo "panel-touch self-test: PASS (${shells[*]})"
