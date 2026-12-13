# Guided checks in the RAM monitor

**SOURCE + HOST + TARGET, 2026-12-12.** On one printer, build `961ed38`
passed all five touch targets and both reset timings with live controller
reports. The RAM copy was accepted on partial CRC readings. Five of the
[previous 20 first contacts](OPENWRT_25.12.6_TOUCH_2026-12-11.md) missed
the tolerance. The [previous reset capture](OPENWRT_25.12.6_CONTROLS_2026-12-11.md)
started during a press. Those earlier results still stand.

## SOURCE — one supervised session

The [status-only screen](../../ui/src/screens/screen_ram_checks.c) offers
**Run checks**. It reads the existing controller subscription, a second
read-only handle to the touch device and the two named GPIO values. It
samples available memory once from `/proc/meminfo` at entry. It requires
the backlight output to read high and never changes it. It sends no
commands and saves no calibration.

[Scoring](../../ui/src/ram_checks.c) uses the same five positions as the
earlier test. At the first report with BTN_TOUCH down, it maps raw
`(x, y)` to `(y, clamp(x + 5, 0, 239))` using the UI calibration.
Each axis must be within 15 pixels of the target. Movement cannot repair
a miss. The next target appears on release. A lost report or multiple
contacts stop the check.

Reset sampling starts after the fifth release. The timer requests a
sample every 20 ms. Each press needs an observed low before the rising
edge and a return to low. A gap over 100 ms discards the partial press.
The guide asks for a retry when a gap interrupts a press and records
the largest gap while armed. It keeps checking for release through the
final controller acknowledgement. The short interval must be at least
50 ms and under 3 seconds. For the hold, high samples must span at least
6.5 seconds. The displayed durations run from the first high sample
to the first low sample, subject to sampling
and scheduling error.

The [framebuffer driver](../../ui/src/drivers/fb_driver.c) copies the
changed area into mapped memory, requests asynchronous sync and signals
flush completion to LVGL. A full frame takes about 130 ms on the SPI
wire. That time alone does not measure the interval between GPIO reads.
The 100 ms cutoff prevents counting a hold across a long blind
interval. A stall can require another press in the same session. The UI logs
the longest gap while armed as `max_gap_ms`.

The UI requires idle status, no running or cancelling manual operation,
no manual heating or stopping request, zero heater targets, both readings above
0 and below 50 °C, and no fault. It waits for the controller acknowledgement
count to advance before showing the first target and again after both
presses. The [service](../../printsvc/src/service.c) issues M105 and M114
probes every second at idle. The [previous monitor run](OPENWRT_25.12.6_MONITOR_2026-12-12.md)
saw the counter rise from 188 to 200 across seven idle reports.
A counter regression, five seconds without an update to either
status or acknowledgements, or three minutes overall stops the check.
These are diagnostic limits for a cold printer.

## HOST — synthetic inputs

The [UI test](../../ui/tests/test_ram_checks.c) renders on a 320 × 240
stub display, reads synthetic Linux input events from a pipe and samples
temporary files in place of GPIO. It checks all five dot centres, a
15-pixel pass and a 16-pixel miss followed by movement to centre. The
initially held button is ignored. A 400 ms tap and a 6,520 ms hold count
only after release. A simulated 140 ms gap prompts a retry. A new press
on the final acknowledgement stops the check. The test also covers manual work, stale
status, a stalled counter, faults, invalid axes, a low backlight reading,
exit and retry. All 15 UI tests passed in both host configurations.
Both status-only and interactive builds cross-linked for MIPS. The
image-policy self-test rejected a monitor without the result marker.

A separate host replay fed the 20 earlier raw points to the scorer in
their original order. It reproduced 1, 1, 1 and 2 misses across the four
passes, with maximum absolute errors of 20 pixels in X and 18 in Y.

The host test also feeds 320 synthetic points through the production
touch driver and the pinned LVGL evdev reader. The diagnostic mapping
matched the reported pointer position for every pair, covering every
raw value on each axis and clipping at the bottom edge.
Disabling the axis swap in a temporary driver copy failed the comparison.

## HOST — full image

The [manual full build](https://github.com/jatmn/Deneb/actions/runs/49040786087)
used clean commit `961ed3837fb881ea7ac42336fad39f5c8f37b939`, reused
host tools and built the target from source in 645 seconds of build
script time. The subsequent LVGL comparison is a host test only.

| Item | Result |
| --- | --- |
| RAM image | 10,545,441 bytes (`0xa0e921`) |
| SHA-256 | `4513d1b3c6399074793d033ead340b40946b10a4164356bd479aea29e16affd6` |
| CRC-32 | `7d130cbc` |

The archive matched the Actions digest and all four files matched
`SHA256SUMS`. The RAM audit accepted the appended 10,209-byte printer
tree. An offline check located the native RGB565 artwork and confirmed
the guided prompts in the packaged MIPS UI. Compared with `990bce4`,
the package manifest was identical and the image grew by 5,600 bytes.
All eight host simulations passed with the new image name, length and
CRC. The runner stopped before handoff on a silent load or bad CRC.

## TARGET — supervised RAM boot of `961ed38`

The test used one printer. The six baseline comparisons passed on
installed Linux 4.14.81. The new file on USB matched the full image
SHA-256 on readback after remounting read-only and dropping caches.
USB storage was absent at reboot. The owner held reset until the
bootloader prompt, released it and reinserted the stick.

The USB load took 439 seconds including the runner's quiet interval.
The incomplete byte count was consistent with the image length.
**Partial CRC-32 only.** Three replies retained `d13cbc`, `7d13cbc`
and `7d13cb` in order. The other reply was unreadable. Those digits
are consistent with `7d130cbc` under the agreed missing-digit rule.
None returned the complete checksum, and none retained the zero.
The RAM copy therefore has less assurance than the file on USB.

Linux 6.12.112 answered on the console. The UI held the 320 × 240,
16-bit framebuffer and `/dev/input/event0`. The status-only print
service held `/dev/ttyS1`, [configured for 250,000 baud](../../printsvc/src/config.h).
A checksum-verified subscriber in temporary
RAM read seven consecutive idle reports. Each showed 27.9 °C at
the nozzle and 25.1 °C at the bed, zero targets and no fault. The
acknowledgement count rose from 132 to 144 in steps of two.

The first snapshot showed 72,912 KiB available of 123,396 KiB.
Resident memory was 3,288 KiB for the monitor and 3,844 KiB for the
UI. No Dropbear, lighttpd, Deneb API, mDNS, Digital Factory, dnsmasq,
hostapd or odhcpd process was present. All eight MTD flags read
`0x800`. No MTD device or USB storage was mounted.

### Guided results on one printer

The owner reported that the prompts progressed as expected. One run
completed with five releases. GPIO 16's interrupt count rose from 0 to
187. All five first contacts were within 15 pixels on each axis. The
largest absolute error was 12 pixels on each axis.

| Target | Raw X, Y | Display X, Y | Error X, Y (pixels) |
| --- | --- | --- | --- |
| Upper left (25, 25) | 23, 33 | 33, 28 | +8, +3 |
| Upper right (294, 25) | 8, 306 | 306, 13 | +12, −12 |
| Centre (160, 120) | 107, 159 | 159, 112 | −1, −8 |
| Lower left (25, 214) | 216, 26 | 26, 221 | +1, +7 |
| Lower right (294, 214) | 207, 306 | 306, 212 | +12, −2 |

The two complete reset intervals measured **105 ms** and **6,815 ms**.
The largest gap between samples while armed was 139 ms. This exceeds
the 100 ms cutoff. The scorer discards a partial press on such a gap,
so neither accepted interval spans that gap. The summary does not
locate the gap or count retries. Only two complete pulses were logged.

At entry the UI reported 73,616 KiB available. It saw 46 advances in
the controller acknowledgement count, from 1,688 to 1,780. The boot
ID and both process IDs were unchanged across the checks. Uptime
advanced from 48.40 to 951.98 seconds. The backlight stayed high in
both snapshots and reset read low afterward. No unexpected action or
sound was reported. This pass covers one run on this printer. It leaves
the earlier five misses in the record and cannot distinguish fingertip
placement from sensor error.

### Return and flash comparison

After the owner confirmed the stick was out and authorized the return,
the runner checked for USB storage and read reset low before rebooting
once. Installed Linux 4.14.81 returned with no USB storage attached.

All six SHA-256 comparisons matched before and after the test and
agreed with the [baseline](OPENWRT_25.12.6_DISPLAY_2026-12-11.md#target--bootloader-observations).
The comparison covered U-Boot, its environment, factory, kernel, user
and the first 324 blocks of 65,536 bytes of firmware (up to `0x1440000`
exclusive). It excludes the installed system's writable overlay.

No flash writes, motion, heating, manual pin changes or network changes
were requested. Returning from RAM used the existing installation.
USB recovery and reinstallation remain untested.
