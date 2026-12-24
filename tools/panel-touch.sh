#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# Touchscreen test helpers for a root shell on a Deneb image. They stand in
# for a finger and an eye during a printer test: see
# docs/TOUCHSCREEN_CONSOLE_TESTING.md. Load the file in the printer's shell,
# then call the functions:
#
#     . /tmp/panel-touch.sh
#     panel_tap 160 120              press and release at screen x y
#     panel_drag 160 225 160 93      press at x y, move to x y, release
#     panel_capture                  print the screen for tools/panel-capture.sh
#
# Coordinates are screen pixels: 0 to 319 across and 0 to 239 down. A tap or
# drag acts exactly like a finger, so it needs the same authorization as the
# control it touches.
#
# The file can also be pasted into a serial console. Every line is one
# complete command of at most 250 characters, so the shell returns to its
# prompt after each one. tools/panel-touch-selftest.sh enforces that, and
# that the calibration below agrees with ui/src/drivers/touch_driver.h.

PANEL_TOUCH_DEVICE=${PANEL_TOUCH_DEVICE:-/dev/input/event0}
PANEL_FB_DEVICE=${PANEL_FB_DEVICE:-/dev/fb0}
PANEL_FB_SYSFS=${PANEL_FB_SYSFS:-/sys/class/graphics/fb0}
PANEL_TOUCH_SWAP_AXES=1
PANEL_TOUCH_MIN_X=0
PANEL_TOUCH_MAX_X=319
PANEL_TOUCH_MIN_Y=-5
PANEL_TOUCH_MAX_Y=234

# One byte of a number, as a printf octal escape.
panel_byte() { printf '\\%03o' $(($1 & 255)); }

# The eight bytes after the timestamp: type, code and value, little-endian.
panel_body() { panel_byte "$1"; panel_byte $(($1 >> 8)); panel_byte "$2"; panel_byte $(($2 >> 8)); panel_word "$3"; }
panel_word() { panel_byte "$1"; panel_byte $(($1 >> 8)); panel_byte $(($1 >> 16)); panel_byte $(($1 >> 24)); }

# One input_event of a 32-bit kernel on stdout. The kernel ignores the
# eight timestamp bytes of a written event, and refuses part of an event.
# printf writes early when a byte is 10, a newline, so dd joins the pieces.
# Its statistics are of no use, but a failed write must be seen.
# shellcheck disable=SC2059  # The format is the escape string built above.
panel_event() { printf "\0\0\0\0\0\0\0\0$(panel_body "$1" "$2" "$3")" | dd bs=16 count=1 iflag=fullblock 2>/dev/null || { echo 'panel-touch: a touch event was not written' >&2; return 1; }; }

# The raw ABS_X and ABS_Y values that the touchscreen maps to screen x y.
panel_across() { echo $((PANEL_TOUCH_MIN_X + ($1 * (PANEL_TOUCH_MAX_X - PANEL_TOUCH_MIN_X) + 318) / 319)); }
panel_down() { echo $((PANEL_TOUCH_MIN_Y + ($1 * (PANEL_TOUCH_MAX_Y - PANEL_TOUCH_MIN_Y) + 238) / 239)); }
panel_raw() { if [ "$PANEL_TOUCH_SWAP_AXES" = 1 ]; then echo "$(panel_down "$2") $(panel_across "$1")"; else echo "$(panel_across "$1") $(panel_down "$2")"; fi; }

# Refuse anything but whole pixels on the screen.
panel_pixel() { case $1 in ''|*[!0-9]*|0?*) return 1 ;; esac; [ "${#1}" -le 3 ] && [ "$1" -le "$2" ]; }
panel_point() { panel_pixel "$1" 319 && panel_pixel "$2" 239 && return 0; echo "panel-touch: $1 $2 is not on the 320 x 240 screen" >&2; return 1; }

# Events on stdout: a position (EV_ABS ABS_X, ABS_Y), a press or release
# (EV_KEY BTN_TOUCH) and the end of a report (EV_SYN).
# shellcheck disable=SC2046  # panel_raw prints two words on purpose.
panel_position() { set -- $(panel_raw "$1" "$2"); panel_event 3 0 "$1"; panel_event 3 1 "$2"; }
panel_press() { panel_position "$1" "$2"; panel_event 1 330 1; panel_event 0 0 0; }
panel_move() { panel_position "$1" "$2"; panel_event 0 0 0; }
panel_release() { panel_event 1 330 0; panel_event 0 0 0; }

# The touchscreen reads every waiting event at once and keeps only the last
# state, so a press must be seen before the release is written. Wait a
# moment: long enough for that, shorter than a long press. A BusyBox sleep
# may refuse or ignore fractions of a second, so twenty subshells always
# run as well.
panel_spin() { panel_k=0; while [ "$panel_k" -lt 20 ]; do : "$(:)"; panel_k=$((panel_k + 1)); done; }
panel_pause() { sleep 0.1 2>/dev/null; panel_spin; }

panel_tap() { panel_point "$1" "$2" || return 1; { panel_press "$1" "$2"; panel_pause; panel_release; } > "$PANEL_TOUCH_DEVICE"; }

# A slow drag in steps of at most 12 pixels, held for a second at each end
# so that the list does not keep moving after the release.
panel_span() { panel_d=$(($3 - $1)); [ "$panel_d" -lt 0 ] && panel_d=$((-panel_d)); panel_e=$(($4 - $2)); [ "$panel_e" -lt 0 ] && panel_e=$((-panel_e)); [ "$panel_e" -gt "$panel_d" ] && panel_d=$panel_e; echo $((panel_d / 12 + 1)); }
panel_step() { panel_move $(($1 + ($3 - $1) * panel_i / panel_n)) $(($2 + ($4 - $2) * panel_i / panel_n)); }
panel_steps() { panel_n=$(panel_span "$@"); panel_i=1; while [ "$panel_i" -le "$panel_n" ]; do panel_step "$@"; panel_pause; panel_i=$((panel_i + 1)); done; }
panel_drag_events() { panel_press "$1" "$2"; sleep 1; panel_steps "$@"; sleep 1; panel_release; }
panel_drag() { panel_point "$1" "$2" || return 1; panel_point "$3" "$4" || return 1; panel_drag_events "$@" > "$PANEL_TOUCH_DEVICE"; }

# The framebuffer as gzip in hexadecimal between two marker lines. The first
# marker carries the width, height and bits per pixel when the kernel
# reports them.
panel_geometry() { echo "$(cat "$PANEL_FB_SYSFS/virtual_size" 2>/dev/null || echo 320,240) $(cat "$PANEL_FB_SYSFS/bits_per_pixel" 2>/dev/null || echo 16)"; }
panel_capture() { echo "PANEL_CAPTURE_BEGIN $(panel_geometry)"; gzip -c "$PANEL_FB_DEVICE" | hexdump -v -e '40/1 "%02x" "\n"'; echo PANEL_CAPTURE_END; }
