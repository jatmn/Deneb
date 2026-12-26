---
title: Installing Deneb
kicker: "01 // Getting Started"
subtitle: "Deneb cannot be installed yet. Here is what is being built, how installing will work, and what still needs hardware proof."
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
  <p>Deneb is being rebuilt as one complete firmware image. A developer test image runs from RAM, but there is no image for users to install yet. Do not install the earlier <code>Deneb_get_started.img</code> or <code>.deneb</code> packages—that install is retired and gets no fixes. If your printer already runs it, see <a href="/docs/earlier-install/">Earlier two-file install</a>.</p>
</div>

## What is being built

Deneb is becoming a single firmware image for the UltiMaker 2+ Connect, built from public sources on a current OpenWrt release (`v25.12.6`). It replaces the printer's software instead of patching UltiMaker's firmware.

The image includes:

- **Deneb services:** the native C [touchscreen](/docs/touchscreen/), print service, [Web UI](/docs/web-ui/), and [Cura](/docs/cura/) local-network printing—with no Python and no UltiMaker application files.
- **HTTPS Web UI:** served with a self-signed certificate (your browser [warns on the first visit](/docs/web-ui/#the-first-browser-warning)—verify its SHA-256 fingerprint on the touchscreen before entering a password). First-time Web setup uses a one-use pairing code from the touchscreen ([steps](/docs/web-ui/#open-the-web-ui)) to set a Web password or choose **Open Access**.
- **Trusted-LAN security model:** keep Deneb on a network you trust. Cura printing and material uploads stay on plain HTTP without a password, and **Open Access** lets anyone on the LAN control the printer, change Wi-Fi, or switch on SSH. See [Network security](/docs/network-security/) for the full boundary.
- **SSH (off by default):** turned on only from the touchscreen or Web UI. It ships with the public default `root` password `deneb`—change it before enabling SSH.
- **Stock motion-controller firmware:** the one UltiMaker-built file carried unchanged in the image. Deneb's own Marlin build comes later.

### Storage requirements

- **microSD card required:** printing (including from USB) and uploads require an accepted microSD card of at least **4 GB** (**8 GB or larger recommended**).
- **Card layout:** Deneb's layout uses a 1 GiB log partition and the rest of the card for print files. Existing cards with data are never erased automatically; you can use a compatible card as is or reformat it once formatting is enabled.
- **Not yet enabled:** current test images cannot format or partition cards automatically (the **Reformat microSD** screen warns before erasing on experimental formatter builds).

### Known gaps in the first image

The first release focuses on safe core printing. Most UltiMaker functions and extras are already in the image, but their proof on a real printer follows in step 7 below.

- **No power-loss resume:** after a restart during a print, Deneb shows an informational notice and records the job as interrupted—it never resumes automatically ([touchscreen notices](/docs/touchscreen/#notices-after-a-restart-or-update)).
- **Still awaiting hardware proof:** imported material profiles, the material/nozzle mismatch confirmation screen, interrupted-print notices, and the full interactive Web UI have computer tests only and still need testing on an installed printer.

## How the install is planned to work

Nothing in this section is available or proven on hardware yet.

1. Download one Deneb install file.
2. Copy it to a FAT32 USB drive.
3. On a printer running UltiMaker firmware, select it under **Maintenance → Update Firmware**.
4. The printer wipes its flash and restarts into Deneb.

What to expect:

- **Full wipe on first install:** settings, network credentials, and stored files do not carry over from UltiMaker firmware or the earlier two-file Deneb install.
- **Motion controller checked on first start:** Deneb restarts the controller once, reads its firmware and compares it with the copy it carries. This check is built and has computer tests only. Writing the carried firmware when the controller holds something else is switched off in every image: it has only run in a simulation. Until it is proven on a printer, a printer with other controller firmware would refuse to print under Deneb.
- **No signature check on a first install:** UltiMaker firmware runs an install file without checking who made it, and Deneb cannot change that. Each release will publish the file's SHA-256 so you can compare your download.
- **Printers on the earlier two-file install take another route:** that install's update screen cannot install the image. The planned route is [USB recovery with the reset button](/docs/earlier-install/#moving-to-the-deneb-image-later), which is not available yet.
- **Client-only networking:** connects via Ethernet or Wi-Fi DHCP; Deneb runs no access point or captive portal.
- **In-place Deneb updates later:** future Deneb releases will update from USB while keeping your settings, passwords, and microSD files.

## Recovery and the way back

<div class="deneb-callout deneb-callout-danger">
  <p class="deneb-callout-title">Disconnect USB storage before booting with reset held</p>
  <p>On the test printer, the reset-button bootloader menu automatically starts USB recovery if it times out, which can overwrite firmware even from a read-only drive. Do not try this recovery route—there is no supported self-service procedure yet.</p>
</div>

- **Partial recovery proof:** in one supervised test on an [earlier Deneb install](/docs/earlier-install/), USB recovery started stock UltiMaker 1.5.3 and rebuilt the settings area, so assume recovery can erase settings. Controller operation, printing, recovery after a failed install, and returning from the new Deneb image all still need hardware testing.
- **No touchscreen reinstall or downgrade yet:** reinstalling or reverting to an older Deneb version from the touchscreen is disabled on all images until recovery is proven.
- **Developers running serial RAM tests:** before connecting a USB drive, verify on a computer (with hidden files and extensions shown) that its top level contains no `omega2.bin` in any letter case—leave the drive out if you cannot confirm. Keep USB storage unplugged until you reach the bootloader command prompt on serial, and **keep power and USB connected if recovery may be writing flash** (do not power off during a suspected flash write). See the [USB serial workaround](https://github.com/jatmn/Deneb/blob/main/image/README.md#unreliable-usb-serial-adapters) if your adapter drops or repeats characters.

### Official UltiMaker firmware

UltiMaker hosts the official firmware image; Deneb links to it and never redistributes it:

- [`UM2C_00100503.img`](https://software.ultimaker.com/releases/firmware/214588/stable/UM2C_00100503/UM2C_00100503.img) — firmware 1.5.3 (21,263,973 bytes)
- SHA-256: `774632587fc8b434f78efdde01f040483d1eb4616ddb38bcf3f216e322c939c7`

Verify the SHA-256 checksum after downloading.

## Progress

Steps 1–6 are required before the first user release. For detailed measurements and dated test records, see [PROJECT_STATUS.md](https://github.com/jatmn/Deneb/blob/main/docs/PROJECT_STATUS.md).

| Step | Goal | Status |
| ---: | --- | --- |
| 1 | Build and boot from RAM | **Passed on one printer.** OpenWrt `v25.12.6` builds in CI and boots from RAM with working display, touch, reset button, and live controller temperatures. |
| 2 | Recovery and return to stock | **Partial.** Stock 1.5.3 started on one legacy install, but full verification, failed-install recovery, and returning from the new image remain untested. |
| 3 | Motion-controller flasher | **Partial.** Read-only 256 KiB backup matched stock files. The installable image compares the controller with the carried firmware on its first start, which restarts the controller once; that comparison, flashing, and recovery have host tests only, and flashing at start-up is switched off in every image. |
| 4 | One-file USB install | **Host tests only.** Layout, signature checks, and install screens pass on a computer; writing flash stays disabled until recovery is proven. |
| 5 | Updates, setup, and Web UI | **Partial.** Interactive RAM preview ran setup and USB review on one printer; persistence, HTTPS access from LAN, updates, reset, and card formatting still need installed hardware proof. |
| 6 | Printing safety and soak | **Blocked on hardware proof.** Revised Pause/Stop, material, leveling Cancel, diagnostics, and Web recovery pass computer tests; physical printer tests and a long soak remain open. |
| 7 | Stock parity and Deneb features | **Partial.** Every UltiMaker function is compared with Deneb: it is built, replaced, left out on purpose, or waits for a decision. Most of them ran in the installed image on an emulated printer, and one printer showed a few of the screens in a RAM boot. Proof on an installed printer starts after step 6. |
| 8 | Modern Marlin controller firmware | **Planned.** Protocol fixtures pass host tests; the board port comes last. |

<div class="deneb-callout deneb-callout-danger">
  <p class="deneb-callout-title">Safety blocker: Pause is unproven on hardware</p>
  <p>In an earlier physical test, motion continued after Pause. The revised Pause lifts the nozzle and parks it at the front left, or holds it in place if the position is not certain. Resume needs fresh position and temperature readings and is blocked if the nozzle target was off. All of this has computer tests only. Do not leave prints unattended and wait for physical proof before relying on Pause.</p>
</div>

## What you can do today

- Keep your printer on official UltiMaker firmware.
- Explore the [Touchscreen gallery](/docs/touchscreen/), [Browser Web UI](/docs/web-ui/), and [Cura plugin setup](/docs/cura/) to see what Deneb does.
- Follow progress in the [GitHub repository](https://github.com/jatmn/Deneb).
