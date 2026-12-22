---
title: Earlier two-file install
kicker: "01 // Getting Started"
subtitle: "For printers already running Deneb installed via Deneb_get_started.img and a .deneb package. That install is retired."
badge: "Retired"
badgeType: danger
audience: "Printers already running Deneb"
weight: 20
releaseNotice: false
aliases:
  - /docs/updating/
---

<div class="deneb-callout deneb-callout-danger">
  <p class="deneb-callout-title">This install is retired</p>
  <p>Deneb used to be installed in two files on top of UltiMaker's firmware: <code>Deneb_get_started.img</code>, then <code>Deneb_Update_&lt;version&gt;.deneb</code>. That install gets no new builds, no fixes, and no support. Do not install it on another printer.</p>
</div>

## What this means for your printer

- **It keeps running what it has.** Nothing turns it off.
- **Known defects stay.** Most importantly, Pause can report the print as paused while the printer keeps moving. Do not rely on Pause and do not leave prints unattended. See [known defects](https://github.com/jatmn/Deneb/blob/main/docs/PROJECT_STATUS.md#known-defects-and-safety-blocks) for the full list.
- **Default SSH password:** `root` still accepts `deneb` unless you changed it. Keep the printer on a trusted LAN and never expose it to the internet.
- **No `.deneb` updates are coming.** The replacement is one complete firmware image, tracked on [Installing Deneb](/docs/quick-start/).

## Moving to the Deneb image later

The **Maintenance → Update Firmware** screen of this install will not install the complete Deneb image. The planned route is the printer's USB recovery with the reset button, which writes the Deneb image file from a USB drive. That route is not proven on hardware and there is no self-service procedure yet. Do not try it now.

The install is a full wipe: settings, network configuration, and stored files do not carry over.

## Going back to UltiMaker firmware now

Your route depends on which interface is running on the printer:

<div class="deneb-compare" aria-label="Routes back to UltiMaker firmware">
  <div class="deneb-compare-card is-accent">
    <span class="deneb-compare-kicker">Only Deneb_get_started.img installed</span>
    <h3>UltiMaker menu is still running</h3>
    <p>Open <strong>Maintenance → Update Firmware</strong>, choose USB install, and select the official UltiMaker <code>.img</code> file.</p>
  </div>
  <div class="deneb-compare-card is-warn">
    <span class="deneb-compare-kicker">A .deneb package installed</span>
    <h3>Deneb touchscreen is running</h3>
    <p>Its <strong>Maintenance → Update Firmware</strong> screen only reads <code>.deneb</code> files and cannot flash an <code>.img</code> file. Contact UltiMaker support for recovery guidance.</p>
  </div>
</div>

The official 1.5.3 image and its SHA-256 checksum are linked under [Official UltiMaker firmware](/docs/quick-start/#official-ultimaker-firmware).

- **Do not boot with reset held and USB storage connected.** On the test printer, a bootloader menu timeout starts USB recovery automatically and can overwrite firmware or settings. There is no supported self-service [reset-button recovery](/docs/quick-start/#recovery-and-the-way-back) procedure yet.
- **Factory reset** on the Deneb touchscreen only resets local settings—it does not restore UltiMaker firmware.

## For developers

The legacy package builders remain in the repository temporarily for developer testing and as the base for the one-file installer, and will be removed once that installer works. See [docs/BUILD_ENVIRONMENT.md](https://github.com/jatmn/Deneb/blob/main/docs/BUILD_ENVIRONMENT.md).
