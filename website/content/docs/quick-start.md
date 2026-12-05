---
title: Getting started (easy guide)
kicker: "01 // Getting Started"
subtitle: "Start here if your UltiMaker 2+ Connect still runs original UltiMaker firmware—download one ready-made preparation image and install it via USB."
badge: "Stage 1 of 2 · Beginner"
badgeType: info
audience: "Stock UM2+ Connect"
artifact: "Deneb_get_started.img"
weight: 10
---

Start here if your **UltiMaker 2+ Connect still has its original software**.
You will download a ready-made file, put it on a USB drive, and let the printer
install it. You do not need to build the file yourself.

Want to build your own files or follow the detailed commands? Use
[Technical installation](/docs/getting-started/).
Already running the full Deneb software? Use [Updating Deneb](/docs/updating/).

<div class="deneb-compare" aria-label="Two files involved in installing Deneb">
  <div class="deneb-compare-card is-accent">
    <span class="deneb-compare-kicker">File 1 · Covered by this guide</span>
    <h3><code>Deneb_get_started.img</code></h3>
    <p>Ready-made preparation file downloaded from GitHub Releases.</p>
    <ul class="deneb-compare-list">
      <li><span class="deneb-check-yes">✓</span> Installs from the stock USB firmware updater</li>
      <li><span class="deneb-check-yes">✓</span> Enables Deneb splash branding, SSH, and <code>.deneb</code> support</li>
      <li><span class="deneb-check-no">×</span> Does <strong>not</strong> install the new touchscreen, Web UI, or print stack yet</li>
    </ul>
  </div>
  <div class="deneb-compare-card is-warn">
    <span class="deneb-compare-kicker">File 2 · Next step after this guide</span>
    <h3><code>Deneb_Update_&lt;version&gt;.deneb</code></h3>
    <p>Full experimental Deneb software package (built locally—not yet on GitHub Actions).</p>
    <ul class="deneb-compare-list">
      <li><span class="deneb-check-yes">✓</span> Deploys native LVGL touchscreen, Web UI, print service, and Cura LAN integration (the desktop Cura plugin is installed separately on your computer)</li>
      <li><span class="deneb-check-yes">✓</span> Built on Debian/Linux or Windows WSL 2</li>
      <li><span class="deneb-check-no">×</span> Cannot install until File 1 is installed first</li>
    </ul>
  </div>
</div>

## Before you start

You need:

- An **UltiMaker 2+ Connect** with a working firmware-update menu.
- A computer with internet access.
- A USB drive formatted as **FAT32**. If you need to format it, save your files
  somewhere else first: formatting erases the drive.

<div class="deneb-callout deneb-callout-warn">
  <p class="deneb-callout-title">Experimental software &amp; network safety</p>
  <p>Deneb is experimental community software, not an official UltiMaker update. Only start when the printer is idle and no print is running. Keep the power on during installation. Keep the printer on a trusted home or workshop network—do not expose it to the internet or a public network.</p>
</div>

## 1. Download the image

Open the [Deneb get-started download page](https://github.com/jatmn/Deneb/releases/tag/get-started).
Under **Assets** (expand it if needed), download **Deneb_get_started.img**.

Keep its name exactly as shown. Skip the **Source code** downloads and the
**nightly** pre-release.

You do **not** need an image-writing app. Do not unpack the file.
You will copy it just like a photo or document.

## 2. Put it on the USB drive

1. Plug the FAT32 USB drive into your computer.
2. Open the drive and copy **Deneb_get_started.img** directly onto it.
   Do not put it inside a folder.
3. Keep only this one firmware file on the drive. Move other firmware files
   off it so the printer cannot pick the wrong one.
4. Wait for the copy to finish. Use your computer's **Eject** or
   **Safely remove** option, then unplug the drive.

<div class="deneb-usb-grid" aria-label="Correct vs incorrect USB drive layout">
  <div class="deneb-usb-card is-good">
    <div class="deneb-usb-head"><span>✓ Correct FAT32 layout</span><span>ROOT ONLY</span></div>
    <div class="deneb-usb-body">
      <div class="deneb-usb-root">USB_DRIVE (FAT32)/</div>
      <div class="deneb-usb-row">
        <span class="deneb-usb-file">└── Deneb_get_started.img</span>
        <span class="deneb-usb-note">Exact filename, at the top root level, and the only firmware file on the stick.</span>
      </div>
    </div>
  </div>
  <div class="deneb-usb-card is-bad">
    <div class="deneb-usb-head"><span>× Avoid these mistakes</span><span>WILL NOT SHOW</span></div>
    <div class="deneb-usb-body">
      <div class="deneb-usb-root">USB_DRIVE (exFAT / NTFS)/</div>
      <div class="deneb-usb-row">
        <span class="deneb-usb-file">├── firmware/Deneb_get_started.img</span>
        <span class="deneb-usb-note">Nested inside a folder—the stock updater will not find it.</span>
      </div>
      <div class="deneb-usb-row">
        <span class="deneb-usb-file">└── old-ultimaker-update.img</span>
        <span class="deneb-usb-note">Extra firmware image on the same drive causes ambiguous auto-selection.</span>
      </div>
    </div>
  </div>
</div>

## 3. Install it on the printer

1. Make sure no print is running, then plug the USB drive into the printer.
2. Open **Maintenance > Update Firmware** on the touchscreen, then choose
   the USB install option. The exact words may differ with your stock
   firmware version.
   If it only offers an internet update, disconnect the printer from Ethernet
   and Wi-Fi, then leave and reopen the update screen to show the USB option.
3. Select **Deneb_get_started.img** and follow the update prompts.
4. Wait for installation to finish and the printer to restart. Leave the
   power on and the USB drive in place while it is updating.

## 4. Check what changed

<div class="deneb-callout deneb-callout-ok">
  <p class="deneb-callout-title">Expected result after reboot</p>
  <p>You should see the <strong>Deneb splash screen</strong> as the printer starts, followed by the familiar stock menu. That is expected: you have installed the preparation file, not the full Deneb software.</p>
</div>

## 5. What comes next

The new touchscreen, Web UI, and printing software come in a separate
`Deneb_Update_<version>.deneb` file.

<div class="deneb-callout deneb-callout-warn">
  <p class="deneb-callout-title">No prebuilt .deneb download yet</p>
  <p><strong>There is no prebuilt full-stack <code>.deneb</code> download from GitHub Actions yet.</strong> To finish, you or someone helping you must build that file on a supported Debian/Linux or Windows/WSL computer. The technical guide explains <a href="/docs/getting-started/#step-4-build-the-full-deneb-update-package">how to build it</a> and <a href="/docs/getting-started/#step-5-install-the-first-full-deneb-package">how to install it</a>.</p>
</div>

If you are not ready for that, stop here. The new Deneb features will not be
available until you install the second file.

## If something does not look right

<div class="deneb-mini-grid">
  <div class="deneb-mini-card">
    <h3>The printer cannot see the file</h3>
    <p>Check that the drive is FAT32, the name is exactly <code>Deneb_get_started.img</code>, and the file is not inside a folder.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>You still see the old menu</h3>
    <p>That is normal after this first file. The full <code>.deneb</code> package comes next.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>You need to go back</h3>
    <p>While the stock menu is still running, its USB updater can install official UltiMaker firmware. After the full Deneb install, recovery works differently—read <a href="/docs/getting-started/#returning-toward-official-firmware">Returning toward official firmware</a> before proceeding; a factory reset is not a firmware rollback.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>Errors or stuck update</h3>
    <p>For installation errors or an update that appears stuck, use the <a href="/docs/getting-started/#troubleshooting">technical troubleshooting guide</a>.</p>
  </div>
</div>
