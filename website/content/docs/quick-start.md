---
title: Installing Deneb
kicker: "01 // Getting Started"
subtitle: "Deneb cannot be installed yet. This page says what is being built, how the install is planned to work, and how far the work has come."
badge: "Not available yet"
badgeType: warn
audience: "Anyone with a UM2+ Connect"
weight: 10
releaseNotice: false
aliases:
  - /docs/getting-started/
---

<div class="deneb-callout deneb-callout-danger">
  <p class="deneb-callout-title">There is no Deneb release to install</p>
  <p>Deneb is being rebuilt as one complete firmware image. A developer test image runs from RAM. There is no image for users to install yet. Do not install the earlier <code>Deneb_get_started.img</code> file or a <code>.deneb</code> update package: that install is retired and gets no fixes. If your printer already runs it, read <a href="/docs/earlier-install/">Earlier two-file install</a>.</p>
</div>

## What is being built

Deneb is becoming a single firmware image for the UltiMaker 2+ Connect. The
project builds it from public sources on a current OpenWrt release. It
replaces the printer's software instead of adding files on top of UltiMaker's
firmware.

The image is planned to contain:

- the Deneb [touchscreen](/docs/touchscreen/), print service,
  [Web UI](/docs/web-ui/), and [Cura](/docs/cura/) local-network printing;
- no Python and no UltiMaker application files;
- SSH, switched off until you switch it on from the touchscreen or the Web
  UI. It starts with a public default password, `deneb`, which you can
  change. If you choose Open Access, anyone on your network can switch
  SSH on and log in with the default password. Use Deneb only on a
  network you trust and change the password before enabling SSH;
- the Web UI over HTTPS, with a certificate the printer makes itself, so
  your browser [warns the first time](/docs/web-ui/#the-first-browser-warning)
  you open it. Verify the printer’s
  identity locally before entering any password. The standard RAM test leaves
  the Web UI off. A separate RAM preview has an optional, read-only
  dashboard. Only local access on the printer has been verified. A wired
  test build can request an address over Ethernet. Access from another
  device still needs testing. The dashboard requires no login. In tests
  of the full Web UI, choosing a password or Open Access for
  the first time requires a one-use code from the printer console. Run
  `deneb-api --pair` in a private terminal without redirecting its output.
  Changing credentials from Open Access also requires a fresh code.
  If the printer reports that it used the code but could not start the
  password change, the password is unchanged. Get a new code before retrying.
  In interactive developer builds, Open Access lets anyone on the local
  network change Wi-Fi, disconnect the printer or request controls. Keep
  the printer on a trusted network. The LAN request badge shows recent
  attempts, including refusals.
  Cura compatibility routes still use plain HTTP and allow uploads and
  job control without a password on your local network;
- one file built by UltiMaker: the motion-controller firmware, unchanged.
  Deneb's own controller firmware, with published source, comes later.

Printing, including from USB, and uploads require an accepted microSD card
of at least 4 GB. We recommend 8 GB or larger. Replacing the card blocks
printing and uploads until an accepted card is available. The development
build checks an already mounted volume. In interactive tests you can choose
**Use as is** in setup or the print browser for a compatible replacement.
The interactive build recognizes a card marked with Deneb’s two-partition
layout. It keeps the first 1 GiB partition for logs and uses the second for
print files. If either volume fails to mount, printing stays unavailable.
Keep the original files and try another card. The current images cannot
create this layout.
The RAM monitor cannot accept a replacement or prepare a blank card.

On builds that support formatting, **Reformat microSD** opens a red warning.
Back up any files you need first. **Erase and format** erases the entire
card. Choose **Cancel** to return and check the card again without erasing it.

The first image will not do everything UltiMaker firmware does. Known gaps
are UltiMaker's welcome and fault pages. After a power loss during a
print, Deneb shows a notice and records the print as interrupted. It never
resumes it
([touchscreen notices](/docs/touchscreen/#notices-after-a-restart-or-update)).
The image includes the brand, type, and color material picker of the
interactive build. One printer showed its built-in materials and print
previews in a RAM test; imported materials have not been tested on a
printer. The interrupted-print notice and the page that compares the
material and nozzle with a print file are built but have computer tests
only.
Closing those gaps, and
finishing the features Deneb adds, is step 7 of the
[progress table](#progress). It starts when steps 1 to 6 are done.

## How the install is planned to work

Nothing in this section is available or proven on a printer yet.

1. Download one Deneb install file.
2. Copy it to a FAT32 USB drive.
3. Choose it on the printer in **Maintenance > Update Firmware**, the screen
   the printer already has.
4. The printer is wiped and restarts into Deneb.

What to expect from that install:

- **It is a full wipe.** Settings, network configuration, and stored files
  are not kept. This is the same for a printer on UltiMaker firmware and for
  a printer on the earlier two-file Deneb install.
- **It also writes the motion-controller firmware** that the image carries.
- **The printer joins your network as a client.** It uses Ethernet or Wi-Fi
  and gets its address from your router. Deneb runs no access point and no
  setup portal.
- **Later Deneb versions will also install from USB.** The plan is to
  update only what is older and keep your settings, passwords and SD card
  contents. A computer test restored sample settings with SSH both on
  and off. An upgrade on the printer still needs testing.

## Recovery and the way back

You cannot reinstall Deneb or go back to an older Deneb release from the
touchscreen. Both choices have only been simulated on a computer.
The [touchscreen guide](/docs/touchscreen/) explains what each would erase.

<div class="deneb-callout deneb-callout-danger">
  <p class="deneb-callout-title">Disconnect USB storage before starting the printer with reset held</p>
  <p>On the test printer, the reset-button menu starts USB recovery automatically if it times out. If the drive contains a recovery image, the bootloader can overwrite the printer's firmware even if the drive is read-only.</p>
  <p>Do not try this recovery route. For developer RAM tests, keep USB storage disconnected until you confirm the bootloader command prompt on the serial console. The menu itself is not the prompt.</p>
</div>

In one supervised test on a printer running the
[earlier Deneb install](/docs/earlier-install/), the bootloader started
USB recovery without a menu selection. After restart, the printer
reported UltiMaker 1.5.3 and stock services started. The owner saw
the stock setup screen without alerts. Touch input, controller
communication, temperatures and printing remain unverified.
The printer rebuilt the area that stores settings.
**Assume you can lose your settings.**

The first 324 firmware blocks already matched the USB file and stayed
unchanged. After startup, the bytes where the settings area begins
differed from the file’s final 179 bytes. The reason is unknown.
The serial connection gave no reliable write result. The test did
not include a full readback before Linux started.

Before offering an install file, Deneb still needs to demonstrate
recovery after a failed install and a return to UltiMaker firmware
from the new Deneb image.

### Garbled or repeating USB serial output

For developers running supervised RAM tests, a readable Linux console
can still show scrambled bootloader replies. With one PL2303-type
adapter, the same 27-byte packet flooded the terminal more than
17 million times in under ten minutes. Those copies can look like
progress. If the reader cannot interpret a reply, keep the connection
open and check the received bytes against the USB serial workaround
before declaring failure. Stop on an error, conflicting results or
any remaining uncertainty. A byte count alone cannot verify the file.

Keep one serial connection open throughout the boot. Never press
Enter to get a fresh prompt after USB starts. It can repeat the last
command. **If recovery may be writing flash, keep power and USB
connected.** A dark screen or silent console cannot tell you when
the write has finished.

Before a RAM test, show hidden files and file extensions on a computer
and check the top level of the USB drive. If you see `omega2.bin` in any
mix of upper and lower case, or cannot check, leave the drive out.
If the RAM test stops in the bootloader and you confirmed beforehand
that the file was absent, switch off before removing the stick.
Restart with reset released and the stick out.
See the [USB serial workaround](https://github.com/jatmn/Deneb/blob/main/image/README.md#unreliable-usb-serial-adapters)
for clearing a repeating packet on the host and checking damaged replies.

### Official UltiMaker firmware

UltiMaker hosts the official image itself. Deneb links to it and does not
redistribute it:

- [`UM2C_00100503.img`](https://software.ultimaker.com/releases/firmware/214588/stable/UM2C_00100503/UM2C_00100503.img),
  firmware 1.5.3 (21,263,973 bytes, SHA-256
  `774632587fc8b434f78efdde01f040483d1eb4616ddb38bcf3f216e322c939c7`). 1.5.3
  is the version number the printer in Deneb's stock firmware audit reported.
  Check the SHA-256 after downloading.

## Progress

The [project status](https://github.com/jatmn/Deneb/blob/main/docs/PROJECT_STATUS.md)
lists the remaining tests and links to the measurements. The first six
steps are required for a release.

| Step | Goal | What has been tested |
| ---: | --- | --- |
| 1 | Build and start Deneb | **Passed on one printer.** The December 12 build showed live temperatures, registered five accurate taps and measured both reset presses. Three incomplete checksum replies left its RAM copy unverified. In earlier tests, 5 of 20 first taps missed the 15-pixel limit and the first reset recording missed the start of a press. |
| 2 | Recover and return to stock | **Partial.** Stock 1.5.3 started after USB recovery on an older Deneb install. The first 324 firmware blocks already matched stock. No full comparison was made before startup. Afterwards, the last 179 bytes differed from the file for an unknown reason. Controller operation and printing remain unverified. [Recovery from a failed installation and return from the new image](#recovery-and-the-way-back) remain untested. |
| 3 | Verify and update the controller | A read-only backup matched the stock firmware files. Programming and recovery have been simulated only. |
| 4 | Install from one file | A computer checked the full image and both test packages. A separate stock console check bypassed both menus and wrote no image. Neither menu has installed Deneb. |
| 5 | Update, reset and set up the printer | **December 14** · The full RAM checksum matched. Setup and live readings worked. Pulling a USB stick closed the review and removed the file from the list. No print started. All six flash checks matched after restart, excluding the writable overlay. **Earlier tests** · The screen stayed black during USB loading. The splash looked stationary on one build and moved with pauses on another. Three loads stopped before startup. A fourth reached setup with an incomplete checksum and an unclear USB stop reply. Local HTTPS worked with one test client and failed with the built-in downloader. A fix for the preview has computer tests only. The installed image stays TLS 1.3 only, which browsers use. **Limits** · The preview loses settings at reboot and cannot install updates, format cards or reset the printer. Card writes and access from another device still need printer tests. |
| 6 | Prove printing and recovery | The revised Pause and Stop behavior, material handling, leveling cancellation, diagnostics and Web recovery have computer tests. Supervised tests and a long print run on the installed image remain open. |
| 7 | Complete stock and Deneb features | Repeat the feature comparison on an installed printer and finish remaining workflows and slicer support. |
| 8 | Replace the controller firmware | The protocol has computer tests. The replacement firmware has yet to be built. |

**Pause remains a safety blocker.** Motion continued during a physical
Pause test on an older installation. The revised behavior has only
been tested on a computer. If the job
has already turned off the nozzle when you pause, you cannot resume it.
Stop ends the job. Deneb keeps checking the reported position while paused.
A missing or invalid position report can stop the job. Resume waits for
two matching temperature reports and any bed heating interrupted by Pause.
Stop manual heating before starting a new job. These behaviors still need
testing on the printer.

## What you can do today

- Keep your printer on UltiMaker firmware.
- Read what Deneb's [touchscreen](/docs/touchscreen/),
  [Web UI](/docs/web-ui/), and [Cura printing](/docs/cura/) do. Those pages
  describe the software as it is built and tested now.
- Follow the [GitHub repository](https://github.com/jatmn/Deneb) for
  progress.
