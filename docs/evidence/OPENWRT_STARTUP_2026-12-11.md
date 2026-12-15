# Deneb startup display and first-run setup

2026-12-11 · Step 5 · Updated 2026-12-15 UTC. The full-screen artwork and
moving light passed a [supervised visual check](#panel-check) on one
printer. [Setup ran in RAM on `04eb752`](USB_REVIEW_2026-12-14.md) before
the marker change. The new save and restart behavior has **HOST**
coverage only.

## Full-screen splash

The [panel driver patch](../../image/patches/006-ili9341-deneb-splash.patch)
uses the existing [320 × 240 Deneb artwork](../../assets/branding/deneb-boot-320x240.png)
at its native resolution. The [build script](../../image/splash/prepare.sh)
converts it to RGB565, checks its pinned SHA-256 and creates a CRC32 XZ
stream. On this board with the expected ILI9341 layout, the
[driver](../../image/splash/deneb-splash.h) decodes it directly into the
existing 153,600-byte framebuffer before the first full SPI transfer.

The [moving light](../../image/splash/deneb-activity.h) below the tagline
indicates activity. It makes no estimate of time remaining. The driver
requests the next update 50 ms after each five-row transfer. A cycle
takes 64 frames. The first framebuffer open cancels pending work and
waits for any transfer in progress. Registration failure and device
removal also cancel the work. If nothing opens the display, updates stop
after 1,200 ticks. The last frame stays visible.

The [image UI package](../../image/packages/deneb-ui/Makefile) enables
`DENEB_IMAGE_BOOT`. The [framebuffer driver](../../ui/src/drivers/fb_driver.c)
discards intermediate LVGL refreshes until [the UI](../../ui/src/main.c)
has built the destination screen. It then refreshes the whole display.
There is no second splash, timer delay or userspace progress process.
The bootloader still loads the USB image before Linux can draw.

## Interactive setup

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
the shared maintenance lock. The marker starts at mode `0000`. Only after
syncing the file and directory does Finish set mode `0600` and sync the
permissions. Host tests interrupt each initial sync and verify that a new
UI process repeats setup. A restart after the mode change can already see
completion, even before the final sync returns.

A symlink, unsafe settings directory or
invalid marker cannot bypass setup. Finish can recreate a malformed or
overly readable owner file with a single link. It rejects a foreign owner,
group or other write permission, links and special files. Interruption
before recreation leaves setup incomplete. If saving fails, the user can retry
or continue for this session. The wizard defers pending job prompts until
the user has finished or continued.

## Printer results before the redesign

**TARGET · Attempt 8, `00b4aa1`.** During the
[original monitor boot](OPENWRT_25.12.6_MONITOR_2026-12-12.md),
the owner saw a long black interval and about one second of splash.
USB loading took 437 seconds. The [kernel timestamps](OPENWRT_25.12.6_MONITOR_2026-12-12.md#linux-startup-timing)
place the framebuffer report 14.33 seconds before the `procd` init
phase. Only the UI, started at priority 96, drew that version.

**TARGET · Attempt 9, `4ec40b8`, 2026-12-12 · Visual check FAILED.**
The owner saw the logo earlier, saw no movement in the bar and rejected
the small status icon as boot artwork. The [tested driver](https://github.com/jatmn/Deneb/blob/4ec40b8ea3a5e5184d6e41187562b84d295687af/image/patches/006-ili9341-deneb-splash.patch)
used a 116 × 116 icon. Two one-shot hooks preceded the UI. Both were
present, but their individual writes and visibility were not measured.

The [manual full build](https://github.com/jatmn/Deneb/actions/runs/49027773459/job/150804280719)
rebuilt the target using the cached host toolchain. Its audit reported
10,548,609 bytes including a 10,209-byte device tree. The image was
26,112 bytes larger than [attempt 8](OPENWRT_25.12.6_MONITOR_2026-12-12.md#build-and-boot).
The archive digest, all four file hashes and the RAM-boot audit passed.
After a host USB serial adapter reset, the read-only USB readback matched
the image SHA-256
`16b91775a21aa740b5d98b2d4f26c14157f0ed7370742cfb5bc9124ee028eb39`.

The private attempt 9 records remain outside the repository. The host
timer recorded 440 seconds for the USB load including output settling
(`a9-live.status`, line 26). The RAM CRC32 expected over `0xa0f581` bytes
was `5f069463`. The loader accepted three partial readings in order
(`5f643`, `5f69463`, `509463`) with no conflicting reading of at least
five digits (lines 30–45). There was no exact reply.

| Private capture `a9-live.raw`, line | Seconds from Linux start | Event |
| ---: | ---: | --- |
| 355 | 4.186328 | Driver seeded the first frame |
| 356 | 4.338723 | Framebuffer reported as `fb0` |
| 366 | 10.256036 | Linux launched `/init` |
| 411 | 18.904901 | `procd` entered its init phase |

The first idle snapshot reported 73,160 KiB available of 123,388 KiB
(`a9-first.status`, lines 28–30), 340 KiB less available than in
[attempt 8](OPENWRT_25.12.6_MONITOR_2026-12-12.md#resource-and-storage-checks).
These are individual readings at different times. They cannot isolate
driver cost. The UI and status service were running. No new controller
or touch accuracy claim is made. After USB removal and the authorized
return to installed Linux 4.14.81, all six compared flash hashes again
matched the [baseline](OPENWRT_25.12.6_DISPLAY_2026-12-11.md#target--bootloader-observations)
(`a9-before.status`, line 9 and `a9-back.status`, line 12). The writable
overlay is excluded. No internal flash writes, heating, motion, manual
GPIO changes or network configuration changes were requested.

## Full-screen version checks

**HOST.** The [artwork test](../../image/splash/selftest.sh) round-tripped
the embedded bytes to the pinned RGB565 digest. The [cycle test](../../image/splash/test.c)
checked the light's travel, bounds and seamless wrap. A local harness
using Linux 6.12.112's XZ decoder recovered all 153,600 bytes in one call
and rejected a corrupted stream. With simulated framebuffer and work
callbacks, the driver also passed wrong-board, wrong-panel, wrong-stride,
allocation failure, cancellation at tick 99 and the 1,200-tick limit.
The simulation does not exercise concurrent kernel scheduling or SPI.

The nested patch applied without fuzz. With the OpenWrt 25.12.6 MIPS
SDK, GCC 14.3.0, `-Os`, Kbuild `obj-y` and the image's framebuffer,
deferred I/O and backlight class defines, cross-toolchain `size` showed
the following object sizes in bytes in the same build directory.

| Linux 6.12.112 `fbtft-core.o` | Text including read-only data | Data | BSS |
| --- | ---: | ---: | ---: |
| Unpatched | 11,780 | 44 | 516 |
| Full-screen splash | 30,656 | 44 | 516 |

The difference before linking is 18,876 bytes, including 17,688 bytes
of compressed artwork (`size -A`, `.rodata.deneb_art`). The previous
[icon implementation](https://github.com/jatmn/Deneb/blob/4ec40b8ea3a5e5184d6e41187562b84d295687af/docs/evidence/OPENWRT_STARTUP_2026-12-11.md#kernel-image-and-memory-cost)
added 27,292 bytes to `fb_ili9341.o`. The new version leaves that object
unchanged. These figures exclude the temporary decoder, per-panel work
state, final link alignment and packaged image size.

Both MIPS UI variants cross-linked. All 14 host UI tests passed. The
[framebuffer test](../../ui/tests/test_framebuffer.c) checks that the
previous frame survives intermediate refreshes and the first presentation
replaces it for both channel orders. The [setup test](../../ui/tests/test_setup.c)
covers navigation, language selection, card messages, text bounds,
completion, retry and invalid markers with temporary settings.

### Kernel XZ linkage

**HOST · [Manual full build #141](https://github.com/jatmn/Deneb/actions/runs/49032468792/job/150819468178)
at [`990bce4`](https://github.com/jatmn/Deneb/commit/990bce49f78e950be71ef9822070602ab472afed).**
The build reused the host toolchain and rebuilt the target
(`target_build_source=built` in the artifact metadata). The kernel linked
with the [built-in panel driver](../../image/splash/deneb-splash.h)
calling `xz_dec_init`, `xz_dec_run` and `xz_dec_end`. The RAM audit passed
on the 10,539,841-byte image including its 10,209-byte device tree.
This confirms the decoder was available for this OpenWrt build.

The downloaded archive and all four file hashes passed verification.
The kernel contained the `deneb-splash-v2` marker. Decoding the embedded
CRC32 XZ stream on the host produced 153,600 bytes matching the
[pinned RGB565 digest](../../assets/branding/deneb-splash.rgb565.sha256).

### Panel check

**TARGET · Attempt 10, `990bce4`, 2026-12-12 · Visual check passed.**
On one supervised RAM boot of [build #141](#kernel-xz-linkage) the owner
reported that the artwork appeared to stay visible throughout startup
and looked substantially sharper. The light swept back and forth smoothly.
It occasionally slowed or paused, but still conveyed activity. The
cause of the pauses was not measured.

The read-only USB readback matched the image SHA-256
`20f4917ddb85911d3930de374e0cd50bb2912d0ed11b1716c4c1afa1831dcaf2`.
The USB load took 439 seconds including output settling, before Linux
could draw (`a10-live.status`, line 27). The expected RAM CRC32 over
`0xa0d341` bytes was `efac18cf`. Of five replies, two were unreadable and
three preserved digits in order (`ac18f`, `efa1c`, `ea1cf`). No reply
contradicted the expected value or returned all eight digits (lines 31–44).

| Private capture `a10-live.raw`, line | Seconds from Linux start | Event |
| ---: | ---: | --- |
| 359 | 4.208505 | Driver decoded the artwork before the first transfer |
| 360 | 4.361052 | Framebuffer reported as `fb0` |
| 370 | 10.299509 | Linux launched `/init` |
| 415 | 18.897372 | `procd` entered its init phase |

The [driver](../../image/splash/deneb-splash.h) and [transfer order](../../image/patches/006-ili9341-deneb-splash.patch)
establish where drawing starts for the [first-frame goal](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-3---reproducible-current-openwrt-image).
The timestamps alone cannot establish
when pixels became visible, the exact handoff time or startup duration
from cold power-on with an installed image.

The status service and UI were running with a 320 × 240, 16-bit display.
The first idle snapshot showed 72,232 KiB available of 123,396 KiB
(`a10-first.status`, lines 14–20 and 28–30). As in attempt 9, this
single sample cannot isolate the cost of the splash. The test covered
the RAM monitor only. It did not repeat controller or touch tests.

After the owner removed the stick and released reset, the authorized
reboot returned to installed Linux 4.14.81. All six compared flash
hashes matched the [baseline](OPENWRT_25.12.6_DISPLAY_2026-12-11.md#target--bootloader-observations)
before and after the RAM boot (`a10-before.status`, line 9 and
`a10-back.status`, line 12). The comparison excludes the writable
overlay. No heating, motion, internal flash writes, manual GPIO changes
or network configuration changes were requested.

## Remaining setup checks

Exercise language persistence and touch targets, verify that the real
settings update preserves the marker and that a confirmed reset clears it.
The host simulation supplies no evidence of a physical reset, controller
reset, flash change, or bootloader recovery.
