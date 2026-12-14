# Deneb Project Status

Last reconciled: 2026-12-12

This is the only human-maintained dashboard for current project state. For
navigation and documentation rules, see [README.md](README.md). Detailed test
history belongs in [evidence/](evidence/README.md). The order of work is the
[planned sequence](#planned-sequence) below. The gates of each step, the
direction, and the decisions the owner has not made yet are in
[PLATFORM_MODERNIZATION_ROADMAP.md](PLATFORM_MODERNIZATION_ROADMAP.md).

## Direction

The project owner set the direction on 2026-12-09: Deneb becomes one firmware
image that the project builds on Linux from public upstream sources, with no
UltiMaker application files and no Python. Old Deneb, the stock image with a
`.deneb` update package on top, is retired: no more releases, fixes, or
backward compatibility. A printer on UltiMaker firmware or old Deneb moves to
the image by a full wipe.
The image rollout comes first. When it is done, the remaining gaps against
UltiMaker firmware are closed and Deneb's own features are finished (step 7
of the [planned sequence](#planned-sequence)). Deneb's own controller firmware
is last.
The six goals are in
[the roadmap](PLATFORM_MODERNIZATION_ROADMAP.md#goals), and the full statement
and the rule for classifying work are in
[its Direction section](PLATFORM_MODERNIZATION_ROADMAP.md#direction). Read
them before picking up anything from the tables below.

## Current source and target boundary

- SOURCE claims refer to the repository tree containing this document.
- Printer package observed on 2026-07-10: `1a4a4afe-dirty`.
- The 2026-07-10 automation results prove only the named installed package, not
  later source changes. The [2026-12-12 RAM monitor](evidence/OPENWRT_25.12.6_DIAGNOSTICS_2026-12-12.md)
  tested the status screen, touch and reset on one printer. It did not
  exercise the interactive printing workflows. The [2026-12-14 RAM preview](evidence/USB_REVIEW_2026-12-14.md)
  tested setup, live readings and removal of a USB stick during file review
  on build `04eb752`. No print started.
- Subsequent source and host-test work has not been deployed or physically
  accepted on hardware:
  - [2026-11-09 state-machine repairs](evidence/STATE_MACHINE_REPAIRS_2026-11-09.md)
    covering command ACKs, manual operation results (`CANCEL_MANUAL`), pause
    prerequisites, fault precedence, connection ownership, and maintenance
    launch handling;
  - Pause `M400` drain before `M114` position capture and repeated-Pause
    snapshot preservation;
  - non-blocking streaming multipart uploads, event-driven Web/API polling, and
    four-SSE-client `lighttpd` proxy upload/cancellation host tests;
  - stock-extraction-free `.deneb` builds, OpenWrt `25.12.6` (GCC 14.3.0 /
    musl 1.2.5) MT7688 soft-float cross-toolchain and pinned native dependency
    refreshes (Mbed TLS 4.3.0 / TF-PSA-Crypto 1.3.0, lighttpd 1.4.85, LVGL v9.6
    maintenance, LodePNG 20261102), CycloneDX SBOMs, and archive-stage
    reproducibility tests;
  - **SOURCE + HOST**-tested STK500v2 motion-controller verifier and opt-in
    flash programmer (`deneb-motion-firmware-verify`, built for both host and
    target, with TTY `termios2` + `flock` ownership shared with
    `deneb-printsvc`, inherited reset GPIO pulse, and full post-write readback
    over simulated socket and Linux PTY peers);
  - Python-free SSH bootstrap installer (`packages/ssh-bootstrap/update.sh`
    patches the stock Cygnus files with POSIX `sh` and `awk`), covered by
    `tools/ssh-bootstrap-patch-selftest.sh`;
  - runtime-enforced print diagnostic log rotation and memory/CPU reduction
    passes across `printsvc`, `ui`, `web`, `dfsvc`, `mdns`, and `common`;
  - Cygnus Observatory touchscreen visual overhaul and regenerated 21-screen
    host catalog;
  - [2026-12-04 MIPS shared ZeroMQ evaluation](evidence/MIPS_SHARED_ZMQ_EVALUATION_2026-12-04.md),
    keeping the legacy `.deneb` lane static and scoping shared `libzmq.so.5`
    to Phase 3.

## Status vocabulary

| Status | Meaning |
| --- | --- |
| **SOURCE** | Implementation or packaging exists; no runtime claim. |
| **HOST** | Host tests or static/package audits passed; no hardware claim. |
| **TARGET** | The named workflow passed on the printer on a recorded package/date. |
| **FAILED** | Target evidence demonstrated incorrect or unsafe behavior. |
| **BLOCKED** | Work cannot proceed safely until a stated prerequisite is resolved. |
| **PLANNED** | Accepted future work with no completion claim. |

## Objectives at a glance

| Objective | Current state | What prevents completion |
| --- | --- | --- |
| Native touchscreen | **SOURCE + partial TARGET** | One printer passed [guided touch and reset checks](evidence/OPENWRT_25.12.6_DIAGNOSTICS_2026-12-12.md) and a later [single-file USB review and removal check](evidence/USB_REVIEW_2026-12-14.md). The interactive theme and timer changes, material workflow, leveling Cancel, update UX, printer diagnostics and Pause behavior still need testing on the image. |
| Native print service | **SOURCE + HOST + partial TARGET; experimental** | Completion and abort have bounded proof. The latest physical Pause failed. The [stationary policy](evidence/PAUSE_STOP_2026-12-11.md) has host tests only. Actual motion, heating, recovery and the extended memory soak remain open. |
| Remove stock coordinator | **SOURCE + partial TARGET; substantially implemented** | All 7 scoped workstreams have native implementation or an explicit retirement decision: 3 are complete and 4 are partial. The installer disables the stock coordinator by default, and clean reboot plus selected workflows ran with no live Python. Remaining gates are material load/unload, leveling Cancel, safe Pause/Resume, diagnostics, and broader recovery proof. |
| Fully remove Python from the firmware | **NOT COMPLETE** | Finished by the Deneb-built image, which replaces the read-only stock OpenWrt 18.06 squashfs that still contains Python 3.6 and `/home/cygnus`. Two things the image needs are open: (1) the application workflow matrix with the stock coordinator disabled, on a current build; (2) a target-proven native AVR programmer and recovery path (`deneb-motion-firmware-verify` has **SOURCE + HOST** TTY/`flock`/reset-GPIO, STK500v2 session, and opt-in `--write-flash` + readback coverage; stock-based installs still keep the Python `prog.sh.stock` as the cache-miss fallback pending supervised hardware acceptance). Retired with old Deneb, because it exists for the stock image alone: the Python-free bootstrap (`packages/ssh-bootstrap/update.sh` patches the stock Cygnus files with POSIX `sh` and `awk`, **SOURCE + HOST** only) and the stock rollback paths (including retained `/home/cygnus/menu/menu_settings.py`). In Git, the only `.py` file that remains is the desktop Cura plugin (`cura/`, external Cura API boundary). |
| First-class Web UI | **MVP + HOST + partial TARGET** | **HOST only** · [Browser tests](../web/tests/test_api_sse.cjs) cover a silent live connection, cancellation of stalled status requests and recovery without stale replies replacing fresh readings. [Proxy tests](../web/tests/test_proxy_upload.cjs) cover heartbeats for four clients, concurrent REST polling and completed or canceled uploads through `lighttpd`. Silent disconnects and the earlier four-client starvation failure still need testing on the printer. |
| Current distro and dependencies | **PLANNED** | Cross-builds now pin the OpenWrt `25.12.6` (GCC 14.3.0 / musl 1.2.5) MT7688 toolchain, and shared `libzmq.so.5` (`Cand 2M`) is evaluated and scoped to Phase 3. **TARGET** (2026-12-09, one printer): the unmodified upstream `v25.12.6` kernel with a printer device tree boots non-destructively from RAM; flash, SD, USB, UARTs, I2C, open-driver Wi-Fi, the display panel, and the backlight GPIO work, while the probe left the display driver, touch interrupt and backlight PWM unresolved ([probe](evidence/OPENWRT_6.12_TARGET_PROBE_2026-12-09.md)). The Deneb RAM image below now has display and touch evidence. Flash installation and rollback remain unproven. |
| Fully Deneb-owned firmware image | **IN PROGRESS (step 1 complete on one printer)** | Step 1 piece 1 added the pinned OpenWrt `v25.12.6` build recipe (`image/`), client-only network and SSH-off-at-boot defaults, no-Python and image-policy audits, and `.github/workflows/image.yml`. Piece 2 adds the committed printer device tree (`image/dts/mt7628an_ultimaker_um2-connect.dts`), the `ultimaker_um2-connect` OpenWrt device profile, the raw decompressed RAM-boot kernel + appended DTB artifact, and `image/check-ramboot.sh`, and proved non-destructive RAM boot to a Linux `6.12.112` serial console on one UltiMaker 2+ Connect with identical before/after hashes for every compared flash partition (all except the installed firmware's writable overlay) (**SOURCE + HOST + TARGET**, [2026-12-11 proof](evidence/OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md)). Piece 3 adds the ILI9341 framebuffer: the RAM-booted image drew a test frame on the panel with the expected geometry and colours, with the same flash hashes before and after (**SOURCE + HOST + TARGET**, [2026-12-11 proof](evidence/OPENWRT_25.12.6_DISPLAY_2026-12-11.md)). Piece 4 adds [FT5422 input and GPIO 16 routing](evidence/OPENWRT_25.12.6_TOUCH_2026-12-11.md) (**SOURCE + HOST + TARGET**). On one printer, `/dev/input/event0` reported all 20 taps in the intended regions. Five first contacts fell outside the 15-pixel per-axis tolerance. Piece 5 adds [GPIO 19 backlight control and a passive GPIO 38 reset button](evidence/OPENWRT_25.12.6_CONTROLS_2026-12-11.md) (**SOURCE + HOST + TARGET**). The light switched without a buzz. Both button levels were seen with no action, but the reader missed complete press durations. Piece 6 at `00b4aa1` passed a [supervised RAM boot](evidence/OPENWRT_25.12.6_MONITOR_2026-12-12.md) with live controller temperatures and touch feedback (**SOURCE + HOST + TARGET**). The [guided test of `961ed38`](evidence/OPENWRT_25.12.6_DIAGNOSTICS_2026-12-12.md) then captured both press durations, all five touches within tolerance and live controller reports on one printer (**TARGET**). MCU control and recovery, storage, factory data, the image format and installer, factory reset with a setup wizard, recovery after a failed install and return from the new Deneb image are not built or target-proven yet. The route from stock firmware is decided (one install file from the stock firmware-update screen, bootloader USB recovery as the fallback) and unproven. In the [USB recovery test](evidence/STOCK_USB_RECOVERY_2026-12-13.md) on a legacy install, stock services started (see step 2). |
| Functional parity with UltiMaker firmware | **SOURCE + HOST** for the interactive image | [Comparison](STOCK_UI_COVERAGE.md) now covers preparation, material browsing, faults, cloud status, manual update checks and client Wi-Fi. Installation success, durable print recovery, live cloud clients and the complete installed comparison remain open. |
| Deneb's own features | **SOURCE + HOST** with earlier proof on older packages | [Interactive tests](evidence/PRODUCT_PARITY_2026-12-12.md) add upload progress and cancellation, diagnostics, LAN activity and temperature-gated Web extrusion. Local and USB file management, persistent history, reviewed third-party profiles and installed acceptance remain open. |
| Modern Marlin controller firmware | **SOURCE + HOST fixtures, port pending** | The command/protocol and slicer boundary is inventoried. Modern Marlin has conflicting command meanings and lacks the Connect board, hardware, safety, and serial-protocol port; no recoverable test build exists. |

## Done and currently supported

These claims are intentionally narrow:

- Deneb update archives build without a stock firmware extraction and have
  static gates rejecting Python source/runtime artifacts in the package.
- Native implementations exist for the touchscreen, print service, Digital
  Factory connector, Web/API path, USB material-profile importer, and every
  scoped coordinator-replacement workstream; three coordinator workstreams are
  closed and four retain bounded target-proof or UX/safety gates.
- A clean 2026-07-10 reboot reached idle with one API process, an empty queue,
  zero heater targets, and no Python executable process.
- Bounded homing, completion, active abort, low-temperature heat, and cluster
  upload/start/abort passed on installed package `1a4a4afe-dirty` without limit,
  endstop, thermal, or controller alerts.
- All five installed native fixture/static self-test suites passed.
- Cura 5.13 discovery and representative local lifecycle paths have older dated
  target evidence; broader failure handling remains open.
- WiFi and Ethernet USB configuration, the native UI, and the lightweight
  vanilla Web frontend are implemented.

These successes do not make the complete firmware, UI, or print service stable.

## In progress

This table tracks progress in priority order, including work that has
not started. The Step column gives the step of the
[planned sequence](#planned-sequence) a row belongs to. The next task is the
first row whose exit condition is not met. Row 1 is described piece by piece
in [the roadmap](PLATFORM_MODERNIZATION_ROADMAP.md#step-1-in-detail).

Rows 2, 3, 4, and 5 write flash. Each needs the owner's explicit authorization
before it is run on a printer. Row 1 does not write flash, but its test on a
printer needs a reboot and so needs authorization too. Rows 6 to 9 must be
closed on the image. Before
the image runs the touchscreen UI, the old update package may be used to load
code onto a printer for testing, but a result from it does not close a row.

| Priority | Step | Work | Current position | Exit condition |
| ---: | ---: | --- | --- | --- |
| 1 | 1 | Build the Deneb image from source in CI | **Done on one printer** (2026-12-12, **SOURCE + HOST + TARGET**). GitHub Actions built the pinned OpenWrt 25.12.6 image with [Deneb packages](evidence/OPENWRT_25.12.6_PACKAGES_2026-12-11.md). The [guided RAM test of `961ed38`](evidence/OPENWRT_25.12.6_DIAGNOSTICS_2026-12-12.md) showed live controller temperatures and measured 105 ms and 6,815 ms reset presses without a reboot. In one run, all five first contacts landed within 12 pixels per axis of their targets. The test cannot distinguish fingertip placement from sensor error. The USB file matched SHA-256. The image booted, but three partial CRC-32 replies left the RAM copy unverified. All six compared regions matched the baseline before and after. The comparison excludes the writable overlay. Earlier tests established [RAM boot](evidence/OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md), [display geometry and colours](evidence/OPENWRT_25.12.6_DISPLAY_2026-12-11.md), [backlight switching without a buzz](evidence/OPENWRT_25.12.6_CONTROLS_2026-12-11.md) and [live status](evidence/OPENWRT_25.12.6_MONITOR_2026-12-12.md). The earlier [touch test](evidence/OPENWRT_25.12.6_TOUCH_2026-12-11.md) recorded 5 of 20 first contacts outside the 15-pixel per-axis tolerance. The first reset capture missed a press onset. Those checks remain **FAILED** for those runs. | GitHub Actions builds one image from a clean checkout and public upstream inputs, and it boots from RAM on the printer with display, touch, and the controller link working |
| 2 | 2 | Prove bootloader USB recovery and the return to UltiMaker firmware | **TARGET · Partial.** After the [verified RAM read](evidence/STOCK_RAM_MATCH_2026-12-13.md) and [automatic USB recovery](evidence/STOCK_USB_RECOVERY_2026-12-13.md) on one legacy Deneb install, Linux reported UltiMaker 1.5.3, rebuilt the writable overlay and started stock services. The owner saw the stock setup screen without alerts. Controller communication and printing remain unverified. All six flash comparisons matched, including the first 324 firmware blocks of 64 KiB each, which already matched the file. The comparisons excluded the overlay. At its start (`0x1440000`), the [179 bytes sampled after startup](evidence/STOCK_USB_RECOVERY_2026-12-13.md#target--what-changed) differed from the file’s trailer for an unknown reason. Serial gave no reliable write result and there was no full readback before Linux started. **BLOCKED** Recovery after a failed install and return from the new image remain untested. No later write is authorized | With the reset button held at power-up, a known image is restored from USB on hardware, UltiMaker firmware installs and runs again, and the steps are written for owners |
| 3 | 3 | Replace the Python AVR programmer and recovery utility | **TARGET · PARTIAL** On one printer, a temporary read-only helper [backed up all 256 KiB of controller flash](evidence/AVR_STOCK_PROGRAM_2026-12-13.md#target--full-controller-flash-backup). All 71,816 application and 1,964 bootloader bytes specified by the stock files matched. The last application page had 120 trailing zeros. Live readings resumed with both heater targets off. [Stock Linux rebooted](evidence/AVR_STOCK_PROGRAM_2026-12-13.md#return-to-stock) and all six Linux flash comparisons matched the baseline. These storage checks excluded the writable overlay and did not test controller recovery. **HOST** The restricted programmer reproduced the backup in emulated refresh and recovery. **BLOCKED** Hardware programming needs a proven recovery path, a restorable image and explicit owner authorization | Supervised target acceptance of serial/GPIO reset ownership, flash write/erase, readback verify, and bootloader/application recovery passes with zero Python dependency |
| 4 | 4 | Install the image from UltiMaker firmware with one file | **TARGET · Partial.** On one printer, [the stock 1.5.3 console check `sysupgrade -T -n` returned success for the staged image](evidence/FIRST_INSTALL_2026-12-13.md#target--stock-image-check). The host verified the signed input. No flash comparison was made. Both menus, the clean install, boot from flash and recovery after failure remain untested. **BLOCKED** Hardware writes require recovery proof and explicit owner authorization | One file chosen in the stock firmware-update screen wipes the printer and boots the Deneb image, the same file works from old Deneb, and a failed install is recovered with the row 2 procedure |
| 5 | 5 | Image updates, release process, factory reset, setup wizard, and splash | **SOURCE + HOST** [restored preview menus, settings across UI restarts and opt-in existing-card storage](../image/README.md#menus-and-storage-in-one-ram-session), [interactive RAM preview with read-only dashboard](evidence/INTERACTIVE_RAM_2026-12-13.md), [signed update and build inventory](evidence/IMAGE_PRODUCT_2026-12-12.md), [microSD manager](evidence/OPENWRT_SD_MANAGER_2026-12-12.md), [SSH and Web controls](evidence/IMAGE_ADMIN_SETTINGS_2026-12-12.md), [reset and update screens](evidence/IMAGE_MAINTENANCE_2026-12-12.md), [splash and interactive setup](evidence/OPENWRT_STARTUP_2026-12-11.md) and [Web HTTPS](evidence/WEB_HTTPS_2026-12-11.md). **TARGET · Partial** · The [single-file USB review and removal check](evidence/USB_REVIEW_2026-12-14.md) passed on one printer on 2026-12-14. Build `04eb752` returned a complete matching RAM CRC. Setup and live readings worked. Pulling the stick closed the review and removed the only file from the list. After reboot, all six measured flash ranges matched the baseline, excluding the writable overlay. **Earlier runs** · The [splash](evidence/OPENWRT_STARTUP_2026-12-11.md#panel-check) moved with occasional pauses on `990bce4` but appeared stationary on `4ec40b8` (**FAILED**). [Build `00b4aa1`](evidence/OPENWRT_25.12.6_MONITOR_2026-12-12.md) detected two card partitions without a writable volume. The USB hashes matched on those three boots, with only partial RAM CRC readings. [Attempts 15–17](evidence/INTERACTIVE_RAM_2026-12-13.md#target--attempt-15-stopped-before-kernel-entry) stopped before kernel entry (**FAILED**). [Attempt 18](evidence/INTERACTIVE_RAM_2026-12-13.md#target--attempt-18-reached-the-preview) reached local TLS 1.3 with partial RAM CRC readings and an unconfirmed USB stop reply. All six measured flash ranges matched after attempts 15–18, excluding the writable overlay. The bundled HTTPS client failed the handshake (**FAILED**). The tested preview disabled Ethernet. **SOURCE + HOST** · A separate [Ethernet RAM preview](../image/README.md#ethernet-ram-preview) selects wired DHCP. LAN access, persistent settings, enrollment, updates, reset and formatting lack target proof. Publication remains blocked | A newer image updates a Deneb printer and replaces only what is older, including the controller firmware; a new release process builds the image and can publish it, and offers no image to users before all three release conditions in [roadmap Phase 4 item 9](PLATFORM_MODERNIZATION_ROADMAP.md#phase-4---independent-firmware-product) hold: the install and recovery routes proven on hardware, the safety and release blockers below closed on the image, and the network trust model stated on the public site; factory reset returns a freshly installed Deneb with a setup wizard; boot shows only the Deneb splash; SSH is off until switched on from the touchscreen or the Web UI, and its password can be changed ([roadmap Phase 4 item 10](PLATFORM_MODERNIZATION_ROADMAP.md#phase-4---independent-firmware-product)); the Web UI switch, the SD card reformat option, and the SD card prompts exist (roadmap Phase 4 item 11); the Web UI is served over HTTPS (roadmap Phase 4 item 12) |
| 6 | 6 | Make Pause/Resume safe and bounded | The 2026-06-28 test allowed motion to continue. The [new policy](evidence/PAUSE_STOP_2026-12-11.md) waits for planner drain, finite position and acknowledged commands without generating a park or return move. A [fresh report and its acknowledgement](evidence/IMAGE_WORKFLOWS_2026-12-12.md) are required on Resume. **HOST** only | Revise/bound Pause park policy as needed and prove the image passes hands-on Pause/Resume/Stop with bounded motion and zero new alerts |
| 7 | 6 | Finish no-coordinator target acceptance | **HOST** checks cover [material](evidence/MATERIAL_FLOW_2026-12-12.md), [leveling](evidence/LEVEL_CANCEL_2026-12-12.md) and [diagnostic export](evidence/DIAGNOSTIC_SUMMARY_2026-12-12.md). Stock coordinator disablement, clean idle, rejected upload, LAN/API completion, and LAN/API abort have no-Python target proof; material, leveling Cancel, safe Pause/Resume, diagnostics, and recovery gaps remain | Full workflow matrix passes on the image, which has no stock coordinator and no Python |
| 8 | 6 | Fix Web/API concurrency and lifecycle ownership | [HOST tests](evidence/WEB_RECOVERY_2026-12-12.md) cover four HTTPS streams, concurrent administration, recovery and restart. Earlier repairs cover event-driven polling, streaming multipart uploads, separated response headers/bodies, SSE slot/descriptor reclamation, single browser retry ownership, dedicated API socket lock, and four-client `lighttpd` proxy tests (`deneb-proxy-upload-tests`); installed four-client starvation remains newest target evidence | Multiple clients, reconnects, service restarts, uploads, and long polling return to baseline on target without starvation or leaked descriptors |
| 9 | 6 | Explain print-service soak memory behavior | Private memory held steady from job 1,000 to 10,000 in [mixed synthetic completion and abort tests](evidence/IMAGE_WORKFLOWS_2026-12-12.md). Longer runs on older printer packages showed a resident/private-memory staircase. Source/HOST changes now enforce live 1 MiB diagnostic log rotation, single-pass status parsing, bounded serial reads, and reduced transient allocations | Multi-hour representative run on the image plateaus or any remaining growth source is fixed |
| 10 | 7 | Close stock parity and finish Deneb's features | **HOST** [interactive tests](evidence/PRODUCT_PARITY_2026-12-12.md), [material and nozzle checks](evidence/TOUCH_PREPARATION_2026-12-12.md) and [Digital Factory client cycles](evidence/DF_CLIENT_SOAK_2026-12-12.md). [Outstanding work](STOCK_UI_COVERAGE.md) includes the comparison on the installed printer after rows 1 to 9 | The repeated comparison shows every stock function as present, replaced, or dropped by owner decision, and every feature in the roadmap's list has **TARGET** proof on the image |
| 11 | 8 | Freeze Marlin and slicer compatibility contracts | **SOURCE + HOST** [Connect v1 inventory and fixtures](evidence/CONNECT_CONTRACT_2026-12-11.md) cover command dispatch, replies and framing. Controller replacement follows row 10. Slicer profiles and the job preflight for the stock controller firmware are row 10 work (roadmap Phase 6, Part B). Source audit found 19 Connect-added M-code numbers, modified standard commands, collisions, and custom transport; no build/profile/target proof exists | Versioned command/response fixtures, safe traces, profiles, generated jobs, and preflight validation cover every dependency |

## Known defects and safety blocks

| Severity | Defect | Current evidence / required response |
| --- | --- | --- |
| **Safety blocker** | Pause can change software state while motion continues | Failed 2026-06-28 hands-on run; source mitigations (`Pausing` state, one-in-flight streaming, `M400` drain before `M114`, repeated-Pause snapshot preservation) have **HOST** proof only. Do not promote until a current build passes physical proof |
| **Safety blocker** | The installed Pause policy can exceed the automation envelope | The tested package commands `G0 Z205 F9000`. The source now holds in place and omits generated travel for Pause, Resume and Stop. Verify planner drain, position, heater state and physical stop latency under separate authorization |
| **Release blocker** | Material load/change does not prove a complete load/unload workflow | Source now observes backend operation completion/cancellation (`CANCEL_MANUAL`) instead of estimated duration; heat presentation, sequencing, and hands-on completion remain target gates |
| **Release blocker** | Leveling Cancel did not rehome/reset the wizard | Source (`ui/src/screens/screen_level.c`) now sends `CANCEL_MANUAL`, observes its result, and resets the wizard; the next start homes through Step 1. Physical stop/restart behavior requires target proof |
| **Release blocker** | Four SSE clients can starve REST and retain descriptors/sockets | API descriptor/retry regressions and four-client `lighttpd` proxy upload/cancellation tests (`deneb-proxy-upload-tests`) pass on **HOST**; target verification on a current package remains open |
| **Release blocker** | API init ownership can create duplicate processes | Dedicated service ownership and socket lock have source/host coverage; target restart/fallback proof remains open |
| **Incorrect state** | Manual heating used to appear as a print | [Host tests](evidence/MANUAL_HEAT_2026-12-11.md) distinguish standalone heating from job preparation while preserving Stop. Validate job admission, display, API state, history and cooldown under separate authorization |
| **Missing target function** | Diagnostics export source/formatter exists but is not installed on the tested target | Linked in `deneb-ui` (`common/print/diagnostics_export.c`, `ui/src/screens/screen_diagnostics.c`); package, install, and target-test bounded redacted export/download behavior |
| **Incorrect identity** | Printer API reports missing/invalid firmware, machine, and PCB identity | Still open on target (`status.c` emits `none` / `pcbIdValid:false` until `M115` parses populated fields); populate identity from authoritative device/config sources |
| **Tooling target proof** | Runtime inventory used to count shells mentioning `python` | Host tests cover `/proc/<pid>/exe` executable identity, structured arguments, and incomplete scans. Confirm on the next target inventory run |
| **Source/behavior mismatch** | Connect removed the G10 handler | The service uses lowercase `M142 w` and [omits generated G10](evidence/GENERATED_G10_2026-12-11.md). **HOST** The full service [rejects raw G10/G11 before job motion or heating](evidence/JOB_ADMISSION_2026-12-14.md) and checks again while streaming. Target admission, physical prime and first-layer behavior remain unverified |
| **UX blocker** | Update screen overflowed, appeared stuck, and lacked a dedicated updating state | Source now owns an update/reset lock, displays observed or unknown outcome, and received the Cygnus Observatory layout refresh; target layout, reboot, and rollback presentation remain unproven |

No unattended physical test may exceed the documented safety contract: home
before motion, stop on any limit/endstop alert, keep commanded X/Y/Z within the
approved test envelope, and obey heater caps.

## Planned sequence

The owner set this order on 2026-12-09. Steps 2, 3, 4, and 5 write flash and
each needs explicit authorization. Step 7 was added the same day on the owner's
instruction to pick up parity and feature work after the rollout. It is placed
ahead of the Marlin port, which stays last.

1. Build the image in CI: OpenWrt `v25.12.6` pin, configuration seed, printer
   device tree, patch set, and Deneb packages, built by GitHub Actions on
   Linux. Port the hardware the probe found missing (a display driver, the
   touch interrupt, backlight control, the reset button, client-only network
   configuration) until the image boots on the printer with display, touch,
   and the controller link working.
2. Prove bootloader USB recovery with the reset button, and the return to
   UltiMaker firmware, on hardware.
3. Prove Deneb's controller flasher (`deneb-motion-firmware-verify`) on
   hardware: flash, verify, interruption, and recovery.
4. Build the one-file install from the stock firmware-update screen. It is a
   full wipe, and the same file installs from old Deneb.
5. Ship image updates with version checks, factory reset with a setup wizard,
   the Deneb-only splash, the SSH switches on the touchscreen and in the
   Web UI, the Web UI switch, the SD card prompts and reformat option, and
   the Web UI over HTTPS.
   Build the image's release process new:
   scheduled builds, publication, and channels. Until step 6 closes the
   safety and release blockers, it produces test builds for developers and
   offers nothing to users. Delete old Deneb's builder, installer,
   get-started bootstrap, stock-file patching, and stock menu prune.
6. Re-prove the application on the image: Pause/Stop, material, leveling
   Cancel, diagnostics, Web connection cleanup, and a long soak. lighttpd
   stays the HTTP front end; evaluate FastCGI/SCGI transport offload only if
   it improves connection cleanup, uploads, SSE, recovery, and total resource
   use.
7. Close the remaining gaps against UltiMaker firmware and finish Deneb's own
   features, on the image: repeat the comparison with UltiMaker firmware,
   close what is missing, and complete the feature list in
   [roadmap Phase 6](PLATFORM_MODERNIZATION_ROADMAP.md#phase-6---stock-parity-and-deneb-features).
   This work is held until steps 1 to 6 are done, except a gap that is a
   safety or release blocker, which is closed in step 6.
8. Port Connect controller support and host protocol behavior onto maintained
   Marlin and publish its source. The carried stock controller firmware and
   bootloader recovery stay available as the way back.

## Retired or frozen

Do not start or extend these. See
[the roadmap's classification](PLATFORM_MODERNIZATION_ROADMAP.md#how-to-classify-work).

| Item | State |
| --- | --- |
| Windows/WSL 2 build lane and PowerShell tooling | Retired; removed |
| A Windows-native build | Retired; not pursued |
| A port of the printer services from C to Rust or another language | Not pursued; C stays |
| Replacing lighttpd or removing the local Web UI | Not pursued; the image keeps both |
| Access-point, captive-portal, or DHCP-server networking | Retired; the image is client only |
| Old Deneb: releases, fixes, and backward compatibility for the stock image with a `.deneb` update package on top | Retired; no further work |
| The rolling `get-started` release, its nightly pre-release, and nightly or stable `.deneb` package releases | Retired; nothing is built for release or published. The image gets a new release process |
| The `.deneb` update-package builder and installer, the get-started bootstrap, stock file patching, and the stock menu prune | Retired; kept only to load test code onto a printer and as the starting point for the one-file install, and deleted in planned sequence step 5, after the one-file install of step 4 works |
| Migrating settings or data from UltiMaker firmware or old Deneb | Not pursued; both install as a full wipe |
| Signing, rollback metadata, and release channels for the `.deneb` update-package lane | Superseded; signing and rollback metadata come with the image format and installer, release channels with the image's new release process |
| A printer with no Python on the stock base | Superseded; to be proven on the image |

Detailed phase gates are in
[PLATFORM_MODERNIZATION_ROADMAP.md](PLATFORM_MODERNIZATION_ROADMAP.md).

## Evidence pointers

- Step 1 [Guided RAM checks on one printer](evidence/OPENWRT_25.12.6_DIAGNOSTICS_2026-12-12.md)
- Step 1 piece 6 [RAM monitor and controller link](evidence/OPENWRT_25.12.6_MONITOR_2026-12-12.md)
- Step 1 piece 6 [Packages and status monitor](evidence/OPENWRT_25.12.6_PACKAGES_2026-12-11.md)
- Step 1 piece 5 [Backlight and reset button](evidence/OPENWRT_25.12.6_CONTROLS_2026-12-11.md)
- Step 1 piece 4 [FT5422 routing, input checks and position measurements](evidence/OPENWRT_25.12.6_TOUCH_2026-12-11.md)
- Step 1 piece 3 [ILI9341 driver choice, checks and panel test](evidence/OPENWRT_25.12.6_DISPLAY_2026-12-11.md)
- Step 1 piece 2 printer device-tree RAM-boot proof:
  [evidence/OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md](evidence/OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md)
- MIPS shared ZeroMQ evaluation (scoped to Phase 3):
  [evidence/MIPS_SHARED_ZMQ_EVALUATION_2026-12-04.md](evidence/MIPS_SHARED_ZMQ_EVALUATION_2026-12-04.md)
- State-machine source repairs and host regression boundaries:
  [evidence/STATE_MACHINE_REPAIRS_2026-11-09.md](evidence/STATE_MACHINE_REPAIRS_2026-11-09.md)
- Latest bounded target run:
  [evidence/TARGET_AUTOMATION_2026-07-10.md](evidence/TARGET_AUTOMATION_2026-07-10.md)
- Current print-service acceptance ledger:
  [PRINTSVC_EVIDENCE_LEDGER.md](PRINTSVC_EVIDENCE_LEDGER.md)
- Current shared-ownership audit:
  [PRINTSVC_INTEGRATION_AUDIT.md](PRINTSVC_INTEGRATION_AUDIT.md)
- Historical stock/platform investigation:
  [evidence/FIRMWARE_AUDIT.md](evidence/FIRMWARE_AUDIT.md)
- Historical resource measurements:
  [evidence/BASELINE_MEASUREMENTS.md](evidence/BASELINE_MEASUREMENTS.md)
- Connect controller and third-party slicer command audit:
  [evidence/MARLIN_COMMAND_PROTOCOL_AUDIT.md](evidence/MARLIN_COMMAND_PROTOCOL_AUDIT.md)
- Archived no-coordinator execution journal:
  [archive/COORDINATOR_PARITY_COMPLETION_PLAN.md](archive/COORDINATOR_PARITY_COMPLETION_PLAN.md)

Evidence files prove only their recorded version, date, and workflow. They do
not override this dashboard's current classification without reconciliation.
