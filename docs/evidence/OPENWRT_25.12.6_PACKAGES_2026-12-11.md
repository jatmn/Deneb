# Step 1 piece 6 — Deneb components on the RAM image

2026-12-11 · **SOURCE + HOST**. The printer was powered off for this work.
See the [supervised RAM boot on 2026-12-12](OPENWRT_25.12.6_MONITOR_2026-12-12.md)
for the combined image and **TARGET** results.

## What starts

OpenWrt starts the status-only build of `deneb-printsvc` at S94 and
`deneb-ui` at S96. The UI subscribes to native status on loopback.
It draws the real status screen, labels the RAM test, keeps touch feedback
and omits the menu, RPC socket and automatic frame light command.
The service opens `/dev/ttyS1` at 250000 baud and takes the existing
serial lock. Its packet encoder accepts only the exact firmware, temperature
and position queries (`M115`, `M105`, `M114`). It rejects control frames.
Even on a fault the monitor cannot send a stop or heater-off command.
It must only be used on a cold, idle printer under supervision. It cannot
manage an active print or protect against an independently heating controller.
There is no programming entry point in this service.

The Web API, discovery, lighttpd, Digital Factory and SSH stay off at
boot. The image carries the [unaltered controller file](../../motion-controller/stock/README.md)
and notices as data. Nothing applies it. The [package audit](../../image/check-image-policy.sh)
checks installed files, startup links, monitor strings and controller file
identity. These are static checks. They cannot establish runtime safety.

## Host evidence

The OpenWrt 25.12.6 ramips/mt76x8 SDK archive matched the release sums
(`739cc7cdf28661e3e3a9c65a36ef40de2e66e2900e593c71888074ef6bf40eef`).
The five recipes produced MIPS packages. The standalone SDK's optional
rrdtool dependency build failed on a missing zlib header. Compiling the Web
package directly with the staged toolchain and ZeroMQ succeeded. The
[first full build](https://github.com/jatmn/Deneb/actions/runs/48940244858)
failed building lighttpd. The SDK reproduced its fallback to libpcre
with PCRE2 off. Disabling the separate Meson PCRE selector removes it. The [incremental image](https://github.com/jatmn/Deneb/actions/runs/48941346860)
and [manual full build](https://github.com/jatmn/Deneb/actions/runs/48941344390)
both passed on `5aac922fd0fe719382fa46ca2b67eb008ab3b718`.
[Host CI](https://github.com/jatmn/Deneb/actions/runs/48941342029) passed too.

The full build recorded a clean source tree, reused host tools and rebuilt
the target in a 639-second build. I checked the downloaded archive against
the Actions digest, the five expected member names, all four SHA-256 entries
and the metadata. The manifest contains all five Deneb packages, libzmq-nc,
lighttpd 1.4.85 and mod_proxy. The image is 1,308,480 bytes larger than
the piece 5 RAM image.

| Full build output | Value |
| --- | --- |
| Actions ZIP SHA-256 | `37d016c7dc6e3611b6a9c853b88b5e89e9ad065e362bc006e5a3e18befbac480` |
| RAM image bytes | 10,504,065 |
| RAM image SHA-256 | `6474838651c78cf48dbdc53f1c104b6619125653aeba556493fb774c9e8ac132` |

| SDK executable | Stripped bytes |
| --- | ---: |
| deneb-ui | 495,704 |
| deneb-printsvc | 49,176 |
| deneb-api | 176,248 |
| deneb-mdns | 12,312 |
| deneb-dfsvc | 479,432 |

The four IPC clients or servers share the feed's `libzmq.so.5`. This avoids
four embedded copies. The feed builds its C++ runtime as a separate
dependency, differing from the [earlier size experiment](MIPS_SHARED_ZMQ_EVALUATION_2026-12-04.md).
The connector alone needs Mbed TLS 4, linked privately to avoid replacing
OpenWrt's 3.6 libraries. Target flash and RSS comparisons remain open.

The print service socket test checked the three packets, parsed simulated
temperatures and refused job, movement, heating and malformed commands.
The host suites passed for print service, connector, UI and Web. The
UI smoke build used the real Linux drivers. The four-client proxy test
ran with lighttpd 1.4.85 without PCRE2.

## 2026-12-12 · HOST — losing the controller link

The RAM monitor publishes `controller_unavailable` on a failed open, read
error, hangup or five seconds without either sensor's report. The screen
shows **Offline** and hides both readings. The monitor discards pending
queries and retries after 1, 2, 4 and then 8 seconds, capped at 8 seconds.
Only fresh nozzle and bed readings restore live status. A controller fault
remains latched and stops polling. The error screen labels the available
readings **Last reported temperatures**. A sensor that never reported on
the current link shows dashes, even if the other sensor reported normally.
Automatic reconnection is limited to the status-only build.

All 14 print-service and 12 UI host tests passed. The monitor test uses a
socket pair, a failing read and a simulated clock to check retry timing,
partial reports, timeouts, recovery and fault handling. The LVGL test
checks the badge, the snapshot notice and both temperature labels. The
fault fixture passes serialized reports through the UI state decoder to
distinguish an absent reading from a measured zero. A separate host run used the
real ZeroMQ loop with private IPC endpoints and a pseudo-terminal. A
subscriber observed live values, loss on hangup, continued unavailability
with only a nozzle report on the replacement link, recovery on the bed
report and a persistent simulated thermal fault.

Both changed packages cross-built with the SDK. The earlier full image and
size measurements above predate this change. A fresh manual full build is
required for the printer test.

## Printer acceptance procedure

Use a checksummed **manual full** build with an owner present. Follow the
[RAM-only procedure](OPENWRT_25.12.6_CONTROLS_2026-12-11.md#target--ram-boot),
including the six-region comparison and USB timing precautions. Never
stage a recovery file on that stick. No motion, heat or GPIO experiments.

1. Confirm read-only flash, no mounted MTD, both expected startup processes
   and no running network services listed above.
2. Verify the on-panel status screen and touch feedback. Confirm the
   service owns the motion UART, receives actual controller reports and
   publishes values reflected on screen. A screen of defaults fails.
3. Record image size, available RAM and per-process memory. Stop on any
   alert or unexpected command. With USB removed and reset released,
   return to installed firmware under separate owner approval and compare
   the same six regions. Record sanitized observations only.
