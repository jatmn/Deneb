# Deneb startup display and first-run setup

2026-12-11 · Step 5 · Updated 2026-12-12. The printer observation covers
the original UI-only splash. The new first-frame path has **SOURCE + HOST**
evidence only.

## Behavior

The [image UI package](../../image/packages/deneb-ui/Makefile) enables
`DENEB_IMAGE_BOOT`. The framebuffer driver leaves the existing pixels
alone until LVGL draws the opaque [Deneb splash](../../ui/src/boot_splash.c).
It uses the Deneb logo already linked for the status screen. Three progress
steps correspond to touchscreen initialization, starting the printer
connection and loading settings. Each requests a refresh. There is no
timed delay and the indicator does not claim a connected controller.
The splash stays over the navigation stack until the destination is drawn.

The RAM monitor goes straight to its read-only status screen. The
[setup wizard](../../ui/src/screens/screen_setup.c) is linked only for
an interactive image. It offers the existing language selector, reports
the card check and explains why the printer needs a trusted local network.
The package supplies an initial English UCI configuration. The new text
uses the embedded English fallback in other locales. Setup does not change
network, SSH or controller settings. A user without storage can still
read status. The job and upload guards remain independent of setup.

Only **Finish** publishes the versioned, empty, owner-only marker
`/etc/deneb/setup-v1.complete`. Its creation uses exclusive create under
the shared maintenance lock. A symlink, unsafe settings directory or
invalid marker cannot bypass setup. Finish can recreate a malformed or
overly readable owner file with a single link. It rejects a foreign owner,
group or other write permission, links and special files. Interruption
before recreation leaves setup incomplete. If saving fails, the user can retry
or continue for this session. The wizard defers pending job prompts until
the user has finished or continued.

## Host evidence

- All 14 UI CTests passed with the host backend in the legacy build,
  the image monitor and the interactive image configuration.
- The [LVGL test](../../ui/tests/test_setup.c) used a 320 by 240 display
  and a temporary settings directory. It checked splash refreshes, progress,
  navigation, language selection with an intercepted UCI command, card
  messages, label and button bounds, delayed completion, maintenance
  contention, retry, repeated startup, malformed or linked markers,
  continuing without saving and a simulated reset by removing the marker
  in the fixture. No network configuration or reset command ran.
- OpenWrt 25.12.6 MIPS musl cross-links succeeded for both image variants.
  Symbol inspection found the splash in both and the setup and card
  enrollment functions only in the interactive binary. In the local
  MinSizeRel monitor build, `size` reported 1,708 additional text bytes
  and 12 additional BSS bytes relative to the build with storage alone.
  These figures do not measure compressed image size or runtime RSS.

## Target observation before the driver change

**TARGET · First-frame splash requirement unmet.** During the
[2026-12-12 RAM boot of `00b4aa1`](OPENWRT_25.12.6_MONITOR_2026-12-12.md),
the owner saw a long black interval and about one second of splash
before the status screen. The [USB load](OPENWRT_25.12.6_MONITOR_2026-12-12.md#build-and-boot)
took 437 seconds before Linux started. The [kernel timestamps](OPENWRT_25.12.6_MONITOR_2026-12-12.md#linux-startup-timing)
place the framebuffer report 14.33 seconds before the `procd` init phase.
The [UI service](../../image/packages/deneb-ui/files/deneb-ui.init)
starts later at priority 96. Only then can [the UI](../../ui/src/main.c)
draw the splash, which it removes as soon as it loads the next screen.
The timestamps do not measure the first visible pixel or individual
progress frames. Time from cold power-on with an installed image remains unknown.

## First Linux frame and handoff, 2026-12-12

**SOURCE.** In Linux 6.12.112, `fbtft_register_framebuffer` calls the
driver's `set_var` just before transferring the entire framebuffer to
the panel. The [ILI9341 patch](../../image/patches/006-ili9341-deneb-splash.patch)
fills that buffer with the UI's 116 by 116 logo and a one-sixth progress
bar on this board at 320 by 240 RGB565. This uses the existing transfer.
The bootloader and the black interval during USB loading are unchanged.

The [preinit hook](../../image/packages/deneb-ui/files/05_deneb_splash)
and [priority 12 hook](../../image/packages/deneb-ui/files/deneb-splash.init)
each run the [progress helper](../../ui/src/boot_progress.c) once. It
advances an intact early bar to two and three sixths respectively.
Boot continues if the framebuffer is unavailable. LVGL keeps the same
logo and advances the bar for touch, printer connection and settings
before revealing the destination. Stage 3 (`DENEB_BOOT_SERVICES`) runs
at priority 12. Stage 5 (`DENEB_BOOT_BACKEND`) precedes `backend_init`
in the UI. No timer delays the handoff.

**HOST.** The nested patch applied without fuzz. The patched ILI9341
object and both UI configurations cross-compiled for MIPS with the
OpenWrt 25.12.6 SDK. The stripped progress executable measured 3,984
bytes. The [display test](../../ui/tests/test_setup.c) compared the logo,
background and bar against RGB565 pixels through all six stages, including
LVGL refreshes. It also exercised skipped and repeated hooks, a damaged bar
and the transition to setup. All 14 UI tests passed. The RAM image audit
rejected the previous image because it lacked the new driver marker.

### Kernel image and memory cost

**HOST.** To isolate the first-frame change, I built Linux 6.12.112
`fb_ili9341.o` twice in the same directory with the OpenWrt 25.12.6
MIPS SDK, GCC 14.3.0, `-Os` and Kbuild `obj-y`. The second build added
patch 006 and its two headers. Cross-toolchain `size -A` reported these
section sizes in bytes.

| Driver section | Before | After | Increase |
| --- | ---: | ---: | ---: |
| Logo in read-only data | 0 | 26,912 | 26,912 |
| `set_var` code | 172 | 508 | 336 |
| New read-only strings | 0 | 44 | 44 |
| Writable data and BSS combined (`size`) | 220 | 220 | 0 |

The built-in driver adds **27,292 bytes** of code and read-only data
before final linking. The kernel keeps the logo in ordinary read-only
memory alongside the existing UI copy. The extracted logo matched all
116 × 116 × 2 bytes of the UI artwork. The renderer reuses the driver's
153,600-byte framebuffer and allocates no second frame.

The [pre-change RAM image](OPENWRT_25.12.6_MONITOR_2026-12-12.md#build-and-boot)
contained a 10,512,288-byte raw kernel including initramfs and a
10,209-byte appended device tree. Link alignment, string merging and the
compressed userspace files can affect the final image delta. The object
measurement does not establish the change in free RAM on the printer.

**TARGET · UNPROVEN.** On the next supervised RAM boot from a verified
manual full build, check the [first-frame goal](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-3---reproducible-current-openwrt-image).
Look for the logo and partly filled bar when Linux initializes the panel,
forward progress and a direct transition to the destination without a
blank flash or console text. The host checks cannot establish visible timing.

## Remaining setup checks

Exercise language persistence and touch targets, verify that the real
settings update preserves the marker and that a confirmed reset clears it.
The host simulation supplies no evidence of a physical reset, controller
reset, flash change, or bootloader recovery.
