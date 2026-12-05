---
title: Updating
kicker: "01 // Getting Started"
subtitle: "Day-2 package builds, SHA-256 verification handoff, and USB flashing for printers already bootstrapped with Deneb."
badge: "Day-2 workflow"
badgeType: ok
audience: "Already running Deneb"
artifact: "Deneb_Update_*.deneb"
weight: 20
---

This guide covers day-2 package updates after the first successful Deneb
install. For the stock-firmware bootstrap path, start with
[Technical installation](/docs/getting-started/).

## Update model

Once bootstrap is in place, normal project updates are **only** `.deneb`
packages. You do not rebuild or reflash the bootstrap image for ordinary UI,
print-service, Web, or Digital Factory changes.

<div class="deneb-compare" aria-label="Package kind comparison">
  <div class="deneb-compare-card">
    <span class="deneb-compare-kicker">One-time bridge · .img</span>
    <h3><code>Deneb_get_started.img</code></h3>
    <p>Only needed for first install from stock firmware, or repairing the bootstrap/SSH/<code>.deneb</code> lane while still on the stock Cygnus updater.</p>
    <ul class="deneb-compare-list">
      <li><span class="deneb-check-yes">✓</span> Enables SSH and the Deneb USB update lane</li>
      <li><span class="deneb-check-no">×</span> Not selectable from the native Deneb updater</li>
    </ul>
  </div>
  <div class="deneb-compare-card is-accent">
    <span class="deneb-compare-kicker">Day-2 standard · .deneb</span>
    <h3><code>Deneb_Update_&lt;version&gt;.deneb</code></h3>
    <p>Used for the first full install and every subsequent Deneb firmware stack update.</p>
    <ul class="deneb-compare-list">
      <li><span class="deneb-check-yes">✓</span> Replaces all Deneb-managed native services &amp; UI</li>
      <li><span class="deneb-check-yes">✓</span> Installed via <strong>Maintenance &gt; Update Firmware</strong></li>
    </ul>
  </div>
</div>

## Before you update

- Finish or cancel any active print.
- Use a FAT32 USB drive and prefer a single update file on the stick.
- Update only on a trusted local network.
- Prefer packages produced by the release wrappers in this repository.
- Read [Project status](https://github.com/jatmn/Deneb/blob/main/docs/PROJECT_STATUS.md) before moving between significantly different revisions; experimental builds can still change behavior.

## Build a newer update package

Use one complete build lane from
[Debian/Linux build environment](/docs/build-environment/).

{{< tabs >}}
{{< tab name="Native Debian / Linux" selected=true >}}
<h3 id="native-debianlinux" class="deneb-tab-anchor">Native Debian/Linux</h3>

Routine rebuild:

```sh
bash tools/build-update-release.sh
```

First-time hosts still need setup and dependency bootstrap:

```sh
bash tools/setup-linux-build.sh "$PWD"
bash tools/build-update-release.sh --rebuild-zmq --rebuild-lighttpd
```
{{< /tab >}}
{{< tab name="Windows PowerShell" >}}
<h3 id="windows-with-debian-wsl-2" class="deneb-tab-anchor">Windows with Debian WSL 2</h3>

```powershell
powershell -ExecutionPolicy Bypass -File tools/build-update-release.ps1
```
{{< /tab >}}
{{< /tabs >}}

### Release channels

The package manifest records a channel:

| Channel | Intended meaning | Extra build requirements |
| --- | --- | --- |
| <span class="deneb-badge deneb-badge-warn">experimental</span> | Default development packages | None beyond a clean release-wrapper build |
| <span class="deneb-badge deneb-badge-info">nightly</span> | Higher-bar packaged builds | Verified stock/native print-service summaries |
| <span class="deneb-badge deneb-badge-ok">stable</span> | Highest current packaging bar | Verified stock/native print-service summaries |

Example non-experimental native build:

```sh
bash tools/build-update-release.sh \
  --release-channel nightly \
  --printsvc-stock-summary /absolute/path/to/stock-summary \
  --printsvc-native-summary /absolute/path/to/native-summary
```

<div class="deneb-callout deneb-callout-ok">
  <p class="deneb-callout-title">Post-audit verification rule</p>
  <p>Only trust a package when the wrapper exits zero, prints <code>Verified native-only print service package: /path/to/dist/Deneb_Update_&lt;version&gt;.deneb</code>, and produces the matching <code>.deneb.sha256</code> sidecar. If that sidecar is absent, do not install the package merely because the <code>.deneb</code> file exists.</p>
</div>

### Verify and copy the update package

Use this handoff for both the first full Deneb install and every later update.
Replace the example package version, mount path, or drive letter with yours.

{{< tabs >}}
{{< tab name="Native Debian / Linux" selected=true >}}
```sh
package=dist/Deneb_Update_abc1234.deneb
checksum="$package.sha256"
(cd "$(dirname "$package")" && sha256sum --check "$(basename "$checksum")")
usb_package=/media/USERNAME/USB_LABEL/"$(basename "$package")"
cp "$package" "$usb_package"
expected=$(awk '{print $1}' "$checksum")
actual=$(sha256sum "$usb_package" | awk '{print $1}')
[ "$actual" = "$expected" ] || { echo "USB package checksum mismatch" >&2; false; }
```
{{< /tab >}}
{{< tab name="Windows PowerShell" >}}
```powershell
$package = "dist\Deneb_Update_abc1234.deneb"
$checksum = "$package.sha256"
$expected = (Get-Content $checksum).Split()[0].ToLowerInvariant()
$sourceHash = (Get-FileHash $package -Algorithm SHA256).Hash.ToLowerInvariant()
if ($sourceHash -ne $expected) { throw "Source package checksum mismatch" }
$usbRoot = "E:\"
$usbPackage = Join-Path $usbRoot (Split-Path -Leaf $package)
Copy-Item $package $usbPackage
$usbHash = (Get-FileHash $usbPackage -Algorithm SHA256).Hash.ToLowerInvariant()
if ($usbHash -ne $expected) { throw "USB package checksum mismatch" }
```
{{< /tab >}}
{{< /tabs >}}

Do not continue after either mismatch. Rebuild or recopy, verify the actual USB
file again, and safely eject the drive before inserting it into the printer.

## Install a newer `.deneb` package

1. Complete [Verify and copy the update package](#verify-and-copy-the-update-package).
2. Safely eject the verified USB drive and insert it into the printer.
3. On Deneb open **Maintenance > Update Firmware**.
4. Select the verified `.deneb` package.
5. Wait for installation and reboot.

The installer validates required binaries and audits, backs up selected stock
files on first transition, replaces Deneb-managed binaries/init scripts, and
reboots into the updated stack. Live Deneb UI processes may be restarted as
part of the install path; do not interrupt power during the update.

### What an update replaces

<div class="deneb-mini-grid" aria-label="Components refreshed by a .deneb update">
  <div class="deneb-mini-card">
    <h3><code>deneb-ui</code> &amp; locales</h3>
    <p>Native 320×240 LVGL touchscreen binary, translations, macros, and installer helper/audit tools.</p>
  </div>
  <div class="deneb-mini-card">
    <h3><code>deneb-printsvc</code></h3>
    <p>Native C print service, G-code policies, and print lifecycle controller.</p>
  </div>
  <div class="deneb-mini-card">
    <h3><code>deneb-api</code> &amp; lighttpd</h3>
    <p>Local REST/cluster API backend, static Web UI assets, and lighttpd HTTP front end.</p>
  </div>
  <div class="deneb-mini-card">
    <h3><code>deneb-mdns</code> &amp; <code>deneb-dfsvc</code></h3>
    <p>Cura local-network mDNS announcer and native Digital Factory cloud connector init path.</p>
  </div>
</div>

Stock read-only vendor image contents are not turned into a fully independent
Deneb OS image by this process. Deneb still overlays and replaces selected
runtime paths on the existing platform.

## Verify after updating

<div class="deneb-checklist">
  <p class="deneb-checklist-head">5-point post-update spot-check</p>
  <ul>
    <li><span class="deneb-checklist-num">01</span><span>Touchscreen boots cleanly into the Deneb LVGL UI.</span></li>
    <li><span class="deneb-checklist-num">02</span><span><strong>Settings &gt; Network</strong> still shows expected Wi-Fi or Ethernet connectivity.</span></li>
    <li><span class="deneb-checklist-num">03</span><span>Local Web UI responds on the LAN (if you use it).</span></li>
    <li><span class="deneb-checklist-num">04</span><span>A simple non-production status check succeeds before any unattended print.</span></li>
    <li><span class="deneb-checklist-num">05</span><span>SSH still works with your expected password if you rely on it for recovery or logs.</span></li>
  </ul>
</div>

Normal `.deneb` updates are not the bootstrap password-reset path. Reinstalling
`Deneb_get_started.img` from the stock/bootstrap USB updater intentionally
restores the known password `deneb` on `root` and on `ultimaker` when that
account exists. The native Deneb update screen cannot install that `.img`.
Login still does not force a password change afterward.

## When to rebuild or reinstall bootstrap

Reinstall `Deneb_get_started.img` from USB only while the stock/bootstrap
Cygnus updater is still the screen in front of you. That is the installer
that can select `.img` files. After a full `.deneb` install, the native Deneb
update screen does not list `Deneb_get_started.img`.

Use that Cygnus USB path when you need the bootstrap lane itself:

- first migration from stock firmware
- SSH/Dropbear bootstrap repair while still on the stock/bootstrap UI
- stock USB updater no longer lists `.deneb` packages
- you intentionally want the bootstrap splash/update-lane patches reapplied
  and the printer is still on the stock/bootstrap UI

Rebuild it by completing
[Technical installation: Step 2](/docs/getting-started/#step-2-build-the-get-started-bootstrap-package)
for the current checkout and host. That section owns the hash-locked Pillow
venv and the required `DENEB_BOOTSTRAP_PYTHON` selection; do not substitute a
bare builder command or a system-wide Pillow installation.

Then install it from the stock/bootstrap USB firmware update flow exactly as
in [Technical installation](/docs/getting-started/). The filename `Deneb_get_started.img`
is part of the allowed reinstall path on that updater.

Bootstrap reinstall does not by itself replace a full native stack. If the
native Deneb UI is already running, install a `.deneb` package for UI/service
updates. If an update has fallen back to the stock/bootstrap UI, install a
verified `.deneb` package from that Cygnus updater after bootstrap is present.

## Updating from stock again

If the printer has been returned to official UltiMaker firmware, it is back on
the first-install path:

1. Install `Deneb_get_started.img`.
2. Install `Deneb_Update_<version>.deneb`.

Do not expect a lone `.deneb` file to install on pure stock firmware. Stock
needs the bootstrap bridge first.

## Official firmware and recovery notes

- After bootstrap and **before** a full `.deneb` install, the stock USB
  updater still accepts official UltiMaker `.img` firmware files.
- After a full `.deneb` install, the native Deneb update screen does not list
  or install `.img` files. Official firmware restore is UltiMaker's own
  recovery path, not Deneb **Maintenance > Update Firmware**.
- A failed later `.deneb` update may re-enable the stock menu init without
  restoring the Cygnus firmware browser. Official `.img` files are selectable
  only if that browser is actually still present, typically before the first
  successful full install. Otherwise use UltiMaker recovery or a verified
  `.deneb` package.
- Installing official firmware is the intentional escape hatch back toward
  vendor software.
- Deneb package signatures/branding must never be treated as UltiMaker
  signatures.
- Keep your own known-good backups if you do low-level recovery work. A future
  independent-image rollback product is planned; it is not the current update
  mechanism.

## Common update failures

| Symptom | Likely cause | What to try |
| --- | --- | --- |
| No `.deneb` files on the native Deneb update screen | USB layout, path, or non-lowercase extension | Place one file named with lowercase `.deneb` at USB root. That screen never lists `.img` or `.DENEB` |
| No `.deneb` files on the stock/bootstrap updater | Bootstrap lane missing or USB layout | Reinstall `Deneb_get_started.img` from that same stock/bootstrap USB flow; place one file at USB root |
| Installer rejects package | Incomplete build or failed package audits | Rebuild with `build-update-release`; use only verified output |
| Services missing after reboot | Partial copy, wrong file flashed, or interrupted update | Reflash a verified `.deneb`; check SSH logs if available |
| Unexpected stock UI after update | Update failed closed and rolled the menu path back, or bootstrap-only state | Install a verified full `.deneb` package |
| Network features gone | Wi-Fi/Ethernet config not reapplied or USB import needed | Re-import `wifi.txt` / `eth.txt` |

## Related documents

- [Technical installation](/docs/getting-started/)
- [Build environment](/docs/build-environment/)
- [Project status](https://github.com/jatmn/Deneb/blob/main/docs/PROJECT_STATUS.md)
- [UI package notes](https://github.com/jatmn/Deneb/blob/main/ui/README.md)
- [Web UI](/docs/web-ui/)
- [Cura integration](/docs/cura/)
