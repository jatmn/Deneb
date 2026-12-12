# Deneb startup display and first-run setup

2026-12-11 · Step 5 · **SOURCE + HOST**. The first frame drawn by
`deneb-ui` is covered. The interval between the kernel enabling the panel
and starting userspace is **UNPROVEN**. No physical printer was used.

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

## Target observation and remaining checks

**TARGET · First-frame splash requirement unmet.** During the
[2026-12-12 RAM boot of `00b4aa1`](OPENWRT_25.12.6_MONITOR_2026-12-12.md),
the owner saw a long black interval and about one second of splash
before the status screen. USB loading took over seven minutes before
Linux started. The kernel timestamps show a separate delay after that.

| Seconds from kernel start | Observed event |
| ---: | --- |
| 4.327 | Linux registered the ILI9341 framebuffer as `fb0` |
| 10.238 | Linux started `/init` |
| 18.657 | `procd` entered its init phase |

The framebuffer was registered 14.33 seconds before that init phase.
The [UI service](../../image/packages/deneb-ui/files/deneb-ui.init)
starts later at priority 96. Only then can [the UI](../../ui/src/main.c)
draw the splash, which it removes as soon as it loads the next screen.
The timestamps do not measure the first visible pixel or individual
progress frames. An earlier drawing path is needed to meet the
[first-frame goal](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-3---reproducible-current-openwrt-image).
Time from cold power-on with an installed image remains unknown.

Exercise language persistence and touch targets, verify that the real
settings update preserves the marker and that a confirmed reset clears it.
The host simulation supplies no evidence of a physical reset, controller
reset, flash change, or bootloader recovery.
