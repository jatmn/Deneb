---
title: Earlier two-file install
kicker: "01 // Getting Started"
subtitle: "For printers that already run Deneb installed as Deneb_get_started.img followed by a .deneb update package. That install is retired."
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

- **It keeps running what it has.** Nothing switches it off.
- **Known defects stay.** The most serious one: Pause can show the print as
  paused while the printer keeps moving. Do not rely on Pause, and do not
  leave a print unattended. The
  [project status](https://github.com/jatmn/Deneb/blob/main/docs/PROJECT_STATUS.md#known-defects-and-safety-blocks)
  lists the others.
- **SSH still accepts the password `deneb`** for `root` unless you changed
  it. Keep the printer on a network you trust, and never expose it to the
  internet.
- **There is no update to wait for.** The next Deneb is a complete firmware
  image, described in [Installing Deneb](/docs/quick-start/). It is not
  available yet.

## Moving to the Deneb image later

When the image is available, it is planned to install from a USB drive
through the **Maintenance > Update Firmware** screen your printer already
has. That install is a full wipe. Settings, network configuration, and stored
files from this install are not carried over.

## Going back to UltiMaker firmware now

Which route you have depends on what the touchscreen shows.

<div class="deneb-compare" aria-label="Routes back to UltiMaker firmware">
  <div class="deneb-compare-card is-accent">
    <span class="deneb-compare-kicker">Only Deneb_get_started.img installed</span>
    <h3>The UltiMaker menu is still running</h3>
    <p>Open <strong>Maintenance &gt; Update Firmware</strong>, choose the USB install, and select the official UltiMaker <code>.img</code> file.</p>
  </div>
  <div class="deneb-compare-card is-warn">
    <span class="deneb-compare-kicker">A .deneb package installed</span>
    <h3>The Deneb touchscreen is running</h3>
    <p>Its <strong>Maintenance &gt; Update Firmware</strong> screen lists <code>.deneb</code> packages only and cannot install an <code>.img</code> file. Ask UltiMaker support how to recover the printer.</p>
  </div>
</div>

The official image and its checksum are linked in
[Official UltiMaker firmware](/docs/quick-start/#official-ultimaker-firmware).

**Do not start the printer with reset held and USB storage connected.**
On the test printer, the menu can time out and start USB recovery
automatically, risking a firmware overwrite. After one supervised
[reset-button recovery](/docs/quick-start/#recovery-and-the-way-back)
on an earlier Deneb install, the printer reported UltiMaker 1.5.3
and stock services started. Printing remains unverified. The printer
rebuilt its writable settings area. Settings may be lost.
There is no supported self-service procedure yet.

Factory reset on the Deneb touchscreen resets local settings. It does not put
UltiMaker's firmware back.

## For developers

The tools that build these two files stay in the repository for now. Developers
use them to load test code onto a printer, and the one-file install of the
Deneb image starts from them. They are deleted once that install works. They
are described in the repository's
[build notes](https://github.com/jatmn/Deneb/blob/main/docs/BUILD_ENVIRONMENT.md),
not on this site.
