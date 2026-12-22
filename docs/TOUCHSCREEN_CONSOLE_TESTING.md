# Testing the touchscreen from the console

A printer test often needs many screens opened and looked at. This page
describes how to do that from the printer's root shell, so the person at
the printer is asked only for what needs hands or approval. Operator
screen descriptions live at https://deneb3d.dev/docs/touchscreen/.

**Evidence.** The method has **TARGET** evidence from one printer in the
RAM preview
([record](https://github.com/jatmn/Deneb/blob/eb63657f/docs/evidence/SLICER_PREVIEW_MATERIAL_RAM_2026-12-18.md#target--material-picker)).
The two tools below have **TARGET** evidence from the same printer, also
in the RAM preview: 190 captures in 48 console runs
([record](evidence/RAM_PREVIEW_ROUND1_2026-12-22.md#how-the-screens-were-read)),
258 captures in 43 runs
([record](evidence/RAM_PREVIEW_FOLLOWUP_2026-12-22.md#how-the-screens-were-read))
and 127 captures in 18 runs
([record](evidence/RAM_PREVIEW_THIRD_BOOT_2026-12-22.md#how-the-screens-were-read)).
Neither the method nor the tools have run against an installed image.

## What it does and does not check

A tap from the console enters the touchscreen program through the same
kernel input device as a finger, and a capture is the framebuffer the
panel draws from. That checks what a screen shows and what a control does.

It does not check the glass or the finger: touch accuracy, missed or
double touches, brightness, the backlight, viewing angle and whether
text is comfortable to read still need a person at the printer.

**Run checks** in the RAM preview cannot be done from the console. Its
touch step counts fingers from the touch controller's own reports, which
the helper does not send, and stops at the first console tap
([record](evidence/RAM_PREVIEW_FOLLOWUP_2026-12-22.md#target--run-checks)).
It needs a hand, and its last two steps need the reset button.

## Safety

**A tap from the console is a tap.** It needs the same authorization as
the control it touches. Do not tap anything that heats, moves, prints,
resets, installs, formats or changes network settings unless the owner
has authorized exactly that. Reading screens and moving between them
needs only the authorization for the session itself.

- Look at a capture before every tap whose target you have not just
  seen. Screens change, lists scroll and prompts appear.
- After a tap, capture again and confirm the screen is the one you
  expected before the next tap. Stop when it is not.
- Keep captures private until you have checked them. A screen can show
  addresses, network names, a printer ID or a certificate fingerprint.

## What you need

- A root shell on a Deneb image: the serial console at 115200 8N1, or
  SSH where it has been [started](../image/README.md#ssh-during-step-1-testing).
- A way to save what the console prints to a file on the host.
- On the host: `bash`, `cc`, `gzip`, `awk`, `sed` and `od`.

The RAM preview image has what the printer side uses: BusyBox `ash`,
`printf`, `gzip` and `hexdump`.

## Load the helpers

[`tools/panel-touch.sh`](../tools/panel-touch.sh) defines shell functions
and changes nothing until one is called. Load it into the shell you are
using. It lives in RAM and is gone after a reboot.

Over SSH:

```sh
ssh root@PRINTER 'cat > /tmp/panel-touch.sh' < tools/panel-touch.sh
```

then, on the printer, `. /tmp/panel-touch.sh`.

Over a serial console, paste the file at the prompt. Each line is one
complete command of at most 250 characters, so the prompt returns after
every line. A program that drives the console can send the lines one at
a time and wait for the prompt each time.

## Tap, drag and capture

Coordinates are screen pixels: `0 0` is the top left corner, `319 239`
the bottom right.

```sh
panel_capture               # print the screen into the console log
panel_tap 160 120           # press and release at x y
panel_drag 160 225 160 93   # press at x y, move to x y, release
```

`panel_tap` and `panel_drag` refuse a point that is not on the screen
and write nothing. A drag takes a few seconds: it holds for a second at
each end so the list does not keep moving. How far a list scrolls is not
exactly the length of the drag, so capture afterwards and read the new
positions from the image.

The touchscreen draws a red dot at the last touch and keeps it for a
minute. A capture taken after a tap shows where it landed.

## Turn captures into images

Save the console output, then run on the host:

```sh
bash tools/panel-capture.sh console.log captures/
```

[`tools/panel-capture.sh`](../tools/panel-capture.sh) writes
`capture-001.png`, `capture-002.png` and so on in log order and prints
each path. A capture that was cut short or damaged on the way is
reported and skipped, and the exit status is then 1. Take that capture
again. Serial adapters do drop bytes, see
[unreliable USB serial adapters](../image/README.md#unreliable-usb-serial-adapters).
The log is treated as data. Nothing in it is run.

A full screen is 153,600 bytes. `gzip` shrinks it before it is printed,
and each remaining byte takes two characters. At 115200 baud the console
carries about 11,500 characters a second.

## A typical round

1. Ask the owner once for what needs them: the approval for the
   session, and any step with media, power or the reset button.
2. Capture. Find the control in the image and note its pixel position.
3. Tap it, capture, and check that the expected screen opened.
4. Repeat. Keep the console log and the images as the test record.

For a first tap on a new build, aim at an empty part of the screen and
check in the next capture that the red dot is where you aimed.

## How it works

The touchscreen program reads Linux input events from
`/dev/input/event0`. The kernel accepts the same event records written
to that device and passes them on as if the touch controller had
reported them. On the printer's 32-bit kernel a record is 16 bytes:
eight bytes of time, which the kernel ignores on a write, then a type, a
code and a value, least significant byte first.

A tap is two reports. The first sets the position (`EV_ABS` with `ABS_X`
and `ABS_Y`), presses (`EV_KEY` with `BTN_TOUCH` 1) and ends with
`EV_SYN`. The second releases (`BTN_TOUCH` 0) and ends with `EV_SYN`.
The helper waits a moment between them, because the program reads all
waiting events at once and would otherwise see only the release.

The panel reports its axes swapped and offset. The helper turns a screen
position into the raw values that
[`touch_map_point()`](../ui/src/drivers/touch_driver.h) maps back to
that position. The helper keeps its own copy of the four calibration
numbers. [`tools/panel-touch-selftest.sh`](../tools/panel-touch-selftest.sh)
compiles the driver header and fails when any column or row disagrees.

A capture is `/dev/fb0`, 320 × 240 pixels of 16 bits, compressed with
`gzip` and printed in hexadecimal between two marker lines.

## Other panels and builds

The method needs only a Linux input device that the program reads and a
framebuffer. For another panel or a changed calibration, set
`PANEL_TOUCH_DEVICE`, `PANEL_FB_DEVICE` and the `PANEL_TOUCH_` values
after loading the helper, and confirm the first tap with the red dot.
`/proc/bus/input/devices` lists the input devices and the events each
supports. The helper sends single-touch events only. A 64-bit kernel
uses a larger record and is not supported.

Stock UltiMaker firmware is outside this page.
