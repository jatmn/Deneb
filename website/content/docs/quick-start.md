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
  your browser warns the first time you open it. Verify the printer’s
  identity locally before entering any password. The standard RAM test leaves
  the Web UI off. A separate RAM preview has an optional, read-only
  dashboard. Ethernet is disabled in that preview. Only local access
  on the printer has been verified. The dashboard requires no login. In tests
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
The RAM monitor cannot accept a replacement or prepare a blank card.

The first image will not do everything UltiMaker firmware does. Known gaps
are print thumbnails, local print warnings when the material or nozzle does not
match a print file, the material browser by brand, type, and color, and
UltiMaker's welcome, recovered-print, and fault pages. Closing those gaps, and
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
- **Later Deneb versions install from USB too.** The updater compares the new
  image with what is on the printer and updates what is older. An update
  keeps your settings, your passwords, and everything on the SD card.

## Recovery and the way back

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

The steps are done in this order. This table is a summary for users of the
work recorded in the
[project status](https://github.com/jatmn/Deneb/blob/main/docs/PROJECT_STATUS.md).
It is updated in the same change that starts or finishes a step.

| Step | What it delivers | State |
| ---: | --- | --- |
| 1 | The image is built automatically from source and starts on the printer with display, touch, and the link to the motion controller | **Done on one printer.** Build `961ed38` showed live temperatures. In one run, all five taps landed within 15 pixels per axis. Five of 20 earlier taps missed that limit. The test cannot tell how much of the error came from finger placement or the sensor. Short and long reset presses caused no reboot. The USB file matched its checksum. The image started, but three incomplete checksum replies left the copy in memory unverified. All six flash checks matched. They excluded the writable overlay. An earlier build switched the backlight without a buzz |
| 2 | Recovery with the reset button and USB, and the return to UltiMaker firmware, are proven | **Partial.** After USB recovery on one earlier Deneb install, the printer reported UltiMaker 1.5.3 and stock services started. The first 324 firmware blocks stayed unchanged. The final 179 bytes differed from the file after startup for an unknown reason. Printing remains unverified. [Recovery after a failed install and return from the new image](#recovery-and-the-way-back) remain untested |
| 3 | Deneb's own tool writes the motion-controller firmware | On one printer, a read-only backup of the controller’s entire flash matched all bytes specified in the stock application and bootloader files. Live readings resumed. Stock Linux rebooted and all six storage checks passed. They excluded the writable overlay. The tool reproduced the backup in simulation. Programming and recovery on hardware remain unproven |
| 4 | Install from UltiMaker firmware with one file | The stock console check passed on one printer. It bypassed both menus and requested no write. Flash was not compared. Installation and recovery remain untested. No installer is available to users |
| 5 | Updates between Deneb versions, a new release process that builds and publishes the image, factory reset with a setup wizard, Deneb start-up screen | On one printer, build `990bce4` showed the full-screen artwork through startup. A light moved back and forth with occasional pauses. The screen stays black while the bootloader loads the test image from USB. The USB file matched its checksum. The RAM check used three partial CRC32 readings because no complete reply came through. An earlier RAM test detected two card partitions without mounting them. Computer tests cover update signatures and controller contents, setup, HTTPS, SSH controls and reset confirmation. The RAM preview has setup and an optional HTTPS dashboard. Host tests cover more of the original Deneb menus, settings across touchscreen restarts and use of an existing card. The preview loses settings at reboot. Card writes require a separate manual step and still need testing on the printer. Three loads stopped before Deneb started. A fourth reached setup and the menus with live readings. The RAM checksum was partial and the USB shutdown reply was garbled. The printer returned to installed firmware with all six measured flash ranges unchanged. The comparison excluded the writable overlay. Local HTTPS worked with a TLS 1.3 test client. The built-in downloader failed the handshake. Access from another device remains untested. In a later RAM test on one printer, the full checksum matched. Pulling the USB stick during review closed the review and cleared the single file from the list. No print started. All six measured flash ranges still matched after reboot. Neither RAM build can install updates, format a card or reset the printer. No release is available |
| 6 | Printing, pause and resume, Web UI, and Cura are tested again on the image | Computer tests cover position checks on Resume, stopping, material changes, leveling cancellation, diagnostics and Web recovery. The printer still needs supervised testing, including stopping distance and a long print run |
| 7 | Everything UltiMaker firmware does is matched or deliberately dropped, and the features Deneb adds are finished: the Web UI, Cura printing, network control security, and third-party slicer profiles | Computer tests cover material browsing, print review, Wi-Fi settings, manual update checks, upload controls, guarded extrusion and cloud reconnects. The installed comparison and slicer profiles remain open |
| 8 | Deneb's own motion-controller firmware with published source | The existing controller protocol has computer tests. Replacement firmware has not been built |

No install file is offered to users before steps 1 to 6 of this table are
done. Steps 1 to 4 make the install possible and recoverable. Step 6 closes
the known safety problems on the image, such as Pause letting motion
continue. Builds made before then are for developers to test. The project
status holds the engineering detail and the evidence behind each step.

The print service has a known Pause limitation in computer tests. If the job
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
