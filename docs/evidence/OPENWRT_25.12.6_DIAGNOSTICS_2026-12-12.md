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
