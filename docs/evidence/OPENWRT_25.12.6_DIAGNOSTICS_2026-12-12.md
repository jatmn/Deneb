# Guided checks in the RAM monitor

**SOURCE + HOST, 2026-12-12.** The printer test is pending. Five of the
[previous 20 first contacts](OPENWRT_25.12.6_TOUCH_2026-12-11.md) missed
the tolerance. The [previous reset capture](OPENWRT_25.12.6_CONTROLS_2026-12-11.md)
started during a press. Neither result changes with this host test.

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
6.5 seconds. The displayed durations
are from the first high sample to the first low sample, subject to sampling
and scheduling error.

The [framebuffer driver](../../ui/src/drivers/fb_driver.c) copies the
changed area into mapped memory, requests asynchronous sync and signals
flush completion to LVGL. A full frame takes about 130 ms on the SPI
wire. That time alone does not measure the interval between GPIO reads.
Keep the 100 ms cutoff to avoid counting a hold across a long blind
interval. A stall can require another press in the same session. Record
`max_gap_ms` and any retries on the printer.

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

## Pending printer test

Use a verified manual full build and the supervised RAM procedure from
the [monitor test](OPENWRT_25.12.6_MONITOR_2026-12-12.md). Compare the
six regions before and after. Once the stick is out and live readings
are visible, tap **Run checks**. Tap the five gold dots with one finger,
lifting after each. Follow the prompts for the brief tap and hold of the
physical reset button. Leave it released. Report any unexpected action
or sound. **Back to status** ends the view and allows a retry in RAM.

Keep the console capture private. Record first-contact errors, the two
durations, controller updates, available memory and whether the boot ID
stayed unchanged. Keep misses and incomplete attempts in the results.
A successful pass describes that run only.
