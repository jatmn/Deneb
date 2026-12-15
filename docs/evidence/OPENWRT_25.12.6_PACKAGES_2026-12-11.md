# Step 1 piece 6 — Deneb components on the RAM image

2026-12-11 · **SOURCE + HOST**. The printer stayed off. The
[December 12 supervised RAM boot](OPENWRT_25.12.6_MONITOR_2026-12-12.md)
covers **TARGET** results for a later combined image.

## What starts

The test profile enabled status-only `deneb-printsvc` at S94 and
`deneb-ui` at S96. The UI subscribed on loopback, displayed
RAM status and touch feedback, and omitted menus, the RPC socket and
automatic frame light control.

**Cold, idle, supervised use only.** The monitor locked `/dev/ttyS1`
at 250000 baud and allowed only `M115`, `M105` and `M114` queries.
It could neither program the controller nor stop a print or turn off
heaters, even on a fault.

Web API, discovery, lighttpd, Digital Factory and SSH were disabled at
boot. The [controller file](../../motion-controller/stock/README.md)
and notices were data only. The [static audit](../../image/check-image-policy.sh)
checked files, startup links, monitor strings and controller identity.
Runtime safety was outside its scope.

## Host evidence

The OpenWrt 25.12.6 ramips/mt76x8 SDK matched the release SHA-256
(`739cc7cdf28661e3e3a9c65a36ef40de2e66e2900e593c71888074ef6bf40eef`).
All five MIPS packages built. Two failures had separate causes.

- Optional SDK rrdtool lacked a zlib header. The Web package built
  directly with the staged toolchain and ZeroMQ.
- The [first full build](https://github.com/jatmn/Deneb/actions/runs/48940244858)
  failed on lighttpd. The SDK reproduced its fallback to libpcre with
  PCRE2 off. Disabling the separate Meson PCRE selector removed it.

The [incremental image](https://github.com/jatmn/Deneb/actions/runs/48941346860),
[full build](https://github.com/jatmn/Deneb/actions/runs/48941344390)
and [host CI](https://github.com/jatmn/Deneb/actions/runs/48941342029)
passed on `5aac922fd0fe719382fa46ca2b67eb008ab3b718`. The clean full
build reused host tools and rebuilt the target in 639 s. The Actions
digest, five member names, four checksums and metadata matched. The
manifest included all five Deneb packages, libzmq-nc, lighttpd 1.4.85
and mod_proxy. Growth over [piece 5](OPENWRT_25.12.6_CONTROLS_2026-12-11.md#target--ram-boot)
was 1,308,480 bytes.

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

Four processes shared `libzmq.so.5`. The feed supplied a separate C++
runtime unlike the [earlier experiment](MIPS_SHARED_ZMQ_EVALUATION_2026-12-04.md).
Only the connector linked Mbed TLS 4 privately, preserving OpenWrt 3.6
libraries. Target flash and RSS comparisons were unmeasured.

Print service, connector, UI and Web suites passed. Socket tests covered
all three packets, simulated temperatures and rejection of job, movement,
heating and malformed commands. The UI smoke build used Linux drivers.
The four-client proxy test used lighttpd 1.4.85 without PCRE2.

## 2026-12-12 · HOST — losing the controller link

The two changed packages cross-built with the SDK **after** the image
and size measurements above. All 14 print-service and 12 UI tests passed.

| Status-only monitor condition | Observed behavior |
| --- | --- |
| Open or read failure, hangup or five seconds missing either sensor's report | `controller_unavailable`, **Offline**, both readings hidden, pending queries discarded |
| Retry | Delays of 1, 2, 4 then 8 s, capped at 8 s. Live status required fresh nozzle and bed reports |
| Controller fault | Latched fault, polling stopped. **Last reported temperatures** showed dashes for a sensor absent on this link and preserved measured zero |

Socket pairs, a failing read and simulated time exercised retries,
partial reports, timeouts, recovery and faults. LVGL and serialized
reports through the UI decoder checked the badge, snapshot notice
and both labels. A real ZeroMQ loop with private IPC and a pseudo-terminal
showed live values, loss on hangup, continued unavailability with only
the replacement link's nozzle report, recovery on its bed report and
a persistent simulated thermal fault.

## Printer acceptance procedure

**PLANNED for this profile.** Require an owner present and a checksummed
manual full build. Follow the [RAM-only precautions](OPENWRT_25.12.6_CONTROLS_2026-12-11.md#target--ram-boot)
for USB timing and the six-region baseline. Keep recovery files off the
stick. No motion, heating or GPIO experiments. Stop on any alert or
unexpected command.

1. Verify read-only flash, no mounted MTD, both expected startup processes
   and no active network services listed above.
2. Confirm touch feedback and that the service owns the motion UART.
   Match the displayed readings to actual controller reports published by
   the service. A screen of defaults fails.
3. Record image size, available RAM and per-process memory. Remove USB
   and leave reset released. Returning to installed firmware requires
   separate owner approval. Compare the same six regions afterward and
   retain only sanitized observations.
