---
title: Technical installation
kicker: "01 // Getting Started"
subtitle: "Complete first-install reference from stock UltiMaker 2+ Connect firmware: checksum verification, building bootstrap and full-stack packages, SSH checks, and vendor recovery."
badge: "Full 2-stage flow"
badgeType: warn
audience: "Operators & builders"
artifact: "Deneb_get_started.img → .deneb"
weight: 15
---

Want the simpler download-and-USB instructions? Start with the
[Getting started (easy guide)](/docs/quick-start/).

This technical guide covers building your own packages, detailed verification,
SSH checks, and recovery. If you used the prebuilt image already, continue at
[Step 4: Build the full Deneb update package](#step-4-build-the-full-deneb-update-package).

Deneb is still experimental. It is not a complete independent firmware image.
The current path is a two-package migration on top of the printer's existing
OpenWrt/Cygnus base. If Deneb is already installed and you only need a newer
package, use [Updating Deneb](/docs/updating/) instead.

## What you need

| Item | Notes |
| --- | --- |
| UltiMaker 2+ Connect | Working stock touchscreen firmware update path |
| FAT32 USB drive | Used for both the bootstrap `.img` and later `.deneb` packages |
| Build host | Only if you rebuild `Deneb_get_started.img` or a `.deneb` package: native Debian/Linux, or Windows 10/11 with Debian WSL 2 |
| Network access for a local build | Toolchain, ZeroMQ, lighttpd, and related pinned deps |
| Trusted local network only | Bootstrap enables SSH with the known password `deneb` and does not force a password change on login |

Optional after install:

- Ethernet or Wi-Fi for SSH, Web UI, Cura discovery, and Digital Factory
- [WiFi setup via USB](/docs/wifi-setup/) and [Ethernet setup via USB](/docs/ethernet-setup/)

## Safety and expectations

<div class="deneb-callout deneb-callout-danger">
  <p class="deneb-callout-title">Hardware &amp; security boundary</p>
  <p>Deneb controls motion, heating, networking, and updates. Treat the first install as hardware-affecting work, never flash while a print is active, and keep the printer strictly on a trusted local network.</p>
</div>

- Keep the printer on a trusted local network while SSH is reachable with the
  known bootstrap password, and understand the exposed services.
- The bootstrap package intentionally sets the known password `deneb` on
  `root`, and on `ultimaker` only when that Unix login already exists. SSH
  login does **not** force a password change for either account. Changing
  away from `deneb` is optional operator hygiene, not part of the login flow.
- Official UltiMaker firmware remains the recovery path. Deneb is a community
  mod and is not endorsed by UltiMaker.
- Trust only packages you built yourself, or release artifacts whose checksum
  and provenance you verified.

## Install flow overview

<div class="deneb-pipeline deneb-pipeline-3" aria-label="Three-step migration overview">
  <div class="deneb-stage">
    <div class="deneb-stage-head">
      <span class="deneb-stage-kicker">01 · Starting point</span>
      <span class="deneb-stage-file">Stock OpenWrt / Cygnus</span>
    </div>
    <h3>Stock UM2+ Connect firmware</h3>
    <p>Original UltiMaker firmware with the stock USB updater that accepts only <code>.img</code> files.</p>
  </div>
  <div class="deneb-stage deneb-stage-accent">
    <div class="deneb-stage-head">
      <span class="deneb-stage-kicker">02 · Bootstrap bridge</span>
      <span class="deneb-stage-file">USB: Deneb_get_started.img</span>
    </div>
    <h3>Bootstrap lane</h3>
    <ul>
      <li>Dropbear SSH enabled (password <code>deneb</code> on <code>root</code>, and <code>ultimaker</code> if present; login does not force a change)</li>
      <li>Stock USB updater patched to accept <code>.deneb</code> packages</li>
      <li>Stock internet firmware prompts disabled and Deneb splash branding installed</li>
    </ul>
  </div>
  <div class="deneb-stage deneb-stage-accent">
    <div class="deneb-stage-head">
      <span class="deneb-stage-kicker">03 · Full experimental stack</span>
      <span class="deneb-stage-file">USB: Deneb_Update_&lt;version&gt;.deneb</span>
    </div>
    <h3>Native Deneb runtime</h3>
    <ul>
      <li>Native 320×240 LVGL touchscreen UI and native C print service</li>
      <li>Trusted-LAN Web/API + mDNS discovery for Cura 5.13</li>
      <li>Native Digital Factory cloud connector service path</li>
    </ul>
  </div>
</div>

The bootstrap package is required the first time because stock firmware only
offers a tar-backed `.img` update lane. `Deneb_get_started.img` is that first
bridge: it unlocks SSH and teaches the stock updater how to accept later
Deneb-owned `.deneb` packages. The full native stack is **not** inside the
bootstrap image.

## Download or build the bootstrap image

GitHub Releases attach `Deneb_get_started.img` (Deneb overlay only; no
UltiMaker firmware). Prefer the `get-started` release; it updates on `main`
pushes when bootstrap sources change. The `nightly-get-started` pre-release
uses that same skip-if-unchanged rule on the daily schedule or a
`nightly=true` dispatch, not on ordinary `main` pushes. The Cura desktop
plugin is a separate [`cura-plugin` release](https://github.com/jatmn/Deneb/releases/tag/cura-plugin)
and is not this image.

1. Open [GitHub Releases](https://github.com/jatmn/Deneb/releases) and download `Deneb_get_started.img` plus `Deneb_get_started.img.sha256` into the same folder.
2. Verify the SHA-256 checksum in that folder:

{{< tabs >}}
{{< tab name="Native Debian / Linux" selected=true >}}
```sh
sha256sum --check Deneb_get_started.img.sha256
```
{{< /tab >}}
{{< tab name="Windows PowerShell" >}}
```powershell
$expected = (Get-Content Deneb_get_started.img.sha256).Split()[0].ToLowerInvariant()
$actual = (Get-FileHash Deneb_get_started.img -Algorithm SHA256).Hash.ToLowerInvariant()
if ($actual -ne $expected) { throw "Deneb_get_started.img checksum mismatch" }
```
{{< /tab >}}
{{< /tabs >}}

3. Continue at [Step 3](#step-3-install-the-bootstrap-package-from-stock-firmware). Set `img_dir` / `$imgDir` there to this download folder (do not use `dist/` unless you rebuilt in Step 2).

Do not copy the image if verification fails. Re-download both files and verify
again before continuing. Skip clone and Step 2 unless you want to rebuild the
image. `.deneb` stack packages are not published from this automation yet.

## Step 1: Clone the repository

```sh
git clone --recurse-submodules https://github.com/jatmn/Deneb.git
cd Deneb
```

If the clone already exists:

```sh
git submodule update --init --recursive
```

## Step 2: Build the get-started bootstrap package

This produces `dist/Deneb_get_started.img` and `dist/Deneb_get_started.img.sha256`.

{{< tabs >}}
{{< tab name="Native Debian / Linux" selected=true >}}
<h3 id="native-debianlinux" class="deneb-tab-anchor">Native Debian/Linux</h3>

Host packages needed for the bootstrap package (CPython 3.11 or newer):

```sh
sudo apt-get update
sudo apt-get install --no-install-recommends ca-certificates python3 python3-venv tar
python3 -m venv build/bootstrap-python
build/bootstrap-python/bin/python -m pip install --disable-pip-version-check \
  --only-binary=:all: --require-hashes -r tools/bootstrap-requirements.txt
```

Build:

```sh
DENEB_BOOTSTRAP_PYTHON="$PWD/build/bootstrap-python/bin/python" \
  bash tools/build-get-started.sh
```
{{< /tab >}}
{{< tab name="Windows PowerShell" >}}
<h3 id="windows-with-debian-wsl-2-or-native-powershell-tooling" class="deneb-tab-anchor">Windows with Debian WSL 2 or native PowerShell tooling</h3>

CPython 3.11 or newer with Pillow is required on the Windows side for the
splash conversion:

```powershell
py -3 -m venv build/bootstrap-python
build/bootstrap-python/Scripts/python.exe -m pip install --disable-pip-version-check `
  --only-binary=:all: --require-hashes -r tools/bootstrap-requirements.txt
$env:DENEB_BOOTSTRAP_PYTHON = (Resolve-Path build/bootstrap-python/Scripts/python.exe).Path
powershell -ExecutionPolicy Bypass -File tools/build-get-started.ps1
```

`tools/build-get-started.ps1` is a thin wrapper around `tools/build-ssh-bootstrap.ps1`.
{{< /tab >}}
{{< /tabs >}}

Both lanes install the repository-locked Pillow wheels with verified hashes.
The builder must see that exact interpreter through `DENEB_BOOTSTRAP_PYTHON`.
System Python is not the locked bootstrap environment.

The builders also reject generated RGB565 bytes that do not match the audited
digest in `assets/branding/deneb-splash.rgb565.sha256`.
Before changing a password, enabling SSH, or writing branding/UI files, the
target installer dry-runs its exact Cygnus patch transformation and aborts if
the stock layout is incompatible.

### What the bootstrap package contains

The package is intentionally narrow. It:

- enables Dropbear SSH at boot with password auth and root login
- intentionally sets the known password `deneb` on `root`
- also sets that same known password on `ultimaker` only if that Unix login
  already exists
- does **not** expire those passwords or force a change on SSH login
- patches the stock USB firmware browser/auto-select path to accept `.deneb`
- skips UltiMaker signature verification only for `.deneb` files and the exact
  `Deneb_get_started.img` reinstall package
- disables stock internet firmware update checks/prompts
- installs Deneb splash branding, including an early framebuffer splash, and
  skips the Cygnus LVGL welcome screen so that splash stays until the main menu
- preserves the stock `.img` path on the stock/bootstrap USB updater so
  official firmware images can still be selected until a full `.deneb`
  install replaces that screen

It does **not** install the native UI, print service, Web UI, or Cura stack.
Those arrive in the `.deneb` update package.

## Step 3: Install the bootstrap package from stock firmware

Before copying the package to USB, verify the image you will copy. Set
`img_dir` / `$imgDir` to the GitHub Releases download folder from above, or to
`dist` only after a local rebuild.

{{< tabs >}}
{{< tab name="Native Debian / Linux" selected=true >}}
Verify source image:

```sh
img_dir=/path/to/download-folder   # folder that holds both GitHub Releases files
# img_dir=dist                     # after a local rebuild from Step 2
(cd "$img_dir" && sha256sum --check Deneb_get_started.img.sha256)
```

After copying to the FAT32 USB root, verify the copy on the USB drive before ejecting:

```sh
usb_image=/media/USERNAME/USB_LABEL/Deneb_get_started.img
expected=$(awk '{print $1}' "$img_dir/Deneb_get_started.img.sha256")
actual=$(sha256sum "$usb_image" | awk '{print $1}')
[ "$actual" = "$expected" ] || { echo "USB image checksum mismatch" >&2; false; }
```
{{< /tab >}}
{{< tab name="Windows PowerShell" >}}
Verify source image:

```powershell
$imgDir = "C:\Users\YOU\Downloads"   # folder that holds both GitHub Releases files
# $imgDir = "dist"                   # after a local rebuild from Step 2
$expected = (Get-Content (Join-Path $imgDir "Deneb_get_started.img.sha256")).Split()[0].ToLowerInvariant()
$actual = (Get-FileHash (Join-Path $imgDir "Deneb_get_started.img") -Algorithm SHA256).Hash.ToLowerInvariant()
if ($actual -ne $expected) { throw "Deneb_get_started.img checksum mismatch" }
```

After copying to the FAT32 USB root, verify the copy on the USB drive before ejecting:

```powershell
$usbImage = "E:\Deneb_get_started.img"
$expected = (Get-Content (Join-Path $imgDir "Deneb_get_started.img.sha256")).Split()[0].ToLowerInvariant()
$actual = (Get-FileHash $usbImage -Algorithm SHA256).Hash.ToLowerInvariant()
if ($actual -ne $expected) { throw "USB image checksum mismatch" }
```
{{< /tab >}}
{{< /tabs >}}

Do not install or copy the image if either verification fails. Rebuild or
re-download it and verify the replacement before continuing.

1. Copy only that verified `Deneb_get_started.img` (from `$img_dir` / `$imgDir`, not a nested folder) to the root of a FAT32 USB drive. Keeping one firmware file on the stick avoids ambiguous auto-selection.
2. Verify the copy on the USB drive using the matching command above, then safely eject and insert it into the printer.
3. On stock firmware open **Maintenance > Update Firmware** and choose install from USB. If stock firmware only offers an internet update, disconnect Ethernet and Wi-Fi, then leave and reopen this screen to show the USB option.
4. Select `Deneb_get_started.img` and wait for the package to finish. The installer schedules a reboot watchdog and reboots the printer.

### Verify bootstrap success

<div class="deneb-cred-strip" aria-label="Bootstrap SSH connection defaults">
  <div class="deneb-cred-cell">
    <span class="deneb-cred-label">User</span>
    <span class="deneb-cred-val">root</span>
  </div>
  <div class="deneb-cred-cell">
    <span class="deneb-cred-label">Password</span>
    <span class="deneb-cred-val">deneb</span>
  </div>
  <div class="deneb-cred-cell">
    <span class="deneb-cred-label">Key algorithm</span>
    <span class="deneb-cred-val">+ssh-rsa (Dropbear)</span>
  </div>
  <div class="deneb-cred-cell">
    <span class="deneb-cred-label">Forced reset?</span>
    <span class="deneb-cred-val">No (optional)</span>
  </div>
</div>

After reboot:

1. Confirm the printer boots to the stock/main UI with Deneb splash branding and note its local IP address.
2. Connect over SSH (the stock Dropbear server uses legacy RSA algorithms that modern OpenSSH clients disable by default):

```sh
ssh -o HostKeyAlgorithms=+ssh-rsa \
    -o PubkeyAcceptedAlgorithms=+ssh-rsa \
    root@PRINTER_IP
```

3. Optional: if you want non-default SSH passwords, set them yourself from a `root` shell (`passwd` alone only affects the current account; bootstrap never forces either command):

```sh
passwd                 # changes root when run as root
passwd ultimaker       # only if that account exists and you want it changed
```

4. Confirm a later `.deneb` file is accepted by the stock update browser, or continue directly to Step 4.

If SSH does not come up, confirm the printer rejoined the network, that you are
using `root`, and that nothing else on the LAN is intercepting port 22. The
bootstrap package is safe to reinstall from USB if needed; the package name
`Deneb_get_started.img` is specifically allowed for reinstalls.

## Step 4: Build the full Deneb update package

If you installed the prebuilt image without cloning the repository, complete
[Step 1](#step-1-clone-the-repository) first. Run the build commands from that
checkout. You can skip Step 2 when the prebuilt image is already installed.

The full stack is packaged as `dist/Deneb_Update_<version>.deneb`, with a
post-audit `.deneb.sha256` sidecar published by the successful release wrapper.

Follow one complete lane from the
[Debian/Linux build environment](/docs/build-environment/). Do not mix the
native checkout dependency tree with the Windows/WSL `/root` dependency tree.

{{< tabs >}}
{{< tab name="Native Debian / Linux" selected=true >}}
<h3 id="native-debianlinux-1" class="deneb-tab-anchor">Native Debian/Linux</h3>

First-time dependency setup and experimental package build:

```sh
bash tools/setup-linux-build.sh "$PWD"
bash tools/build-update-release.sh --rebuild-zmq --rebuild-lighttpd
```

Later experimental rebuilds:

```sh
bash tools/build-update-release.sh
```
{{< /tab >}}
{{< tab name="Windows PowerShell" >}}
<h3 id="windows-with-debian-wsl-2" class="deneb-tab-anchor">Windows with Debian WSL 2</h3>

Start with the Windows/WSL lane's
[Prerequisites](/docs/build-environment/#prerequisites), then complete
[Setup](/docs/build-environment/#setup) and
[Build and audit](/docs/build-environment/#build-and-audit). That guide
owns the first-build dependency switches, later rebuild command, environment
verification, and recovery sequence; follow it from setup through the verified
package result without skipping to the later-build command.
{{< /tab >}}
{{< /tabs >}}

<div class="deneb-callout deneb-callout-ok">
  <p class="deneb-callout-title">Package trust check</p>
  <p>A package is trustworthy only when the release wrapper finishes cleanly and prints <code>Verified native-only print service package: ...</code>. The <code>.deneb</code> file appearing in <code>dist/</code> before that line is not proof of a good build.</p>
</div>

## Step 5: Install the first full Deneb package

1. Complete [Verify and copy the update package](/docs/updating/#verify-and-copy-the-update-package).
2. Safely eject the verified FAT32 USB drive and insert it into the printer.
3. On the printer open **Maintenance > Update Firmware**.
4. Choose the USB install path and select the verified `.deneb` package.
5. Wait for installation and reboot.

The full installer deploys the native touchscreen UI, Web/API runtime, print
service, mDNS helper, Digital Factory native service path, locales, and related
init scripts. It also disables the stock Cygnus menu for the next boot and
replaces stock Wi-Fi captive-portal setup with USB import. From that next boot,
**Maintenance > Update Firmware** is the native Deneb updater and lists
`.deneb` packages only.

### Verify the full install

<div class="deneb-checklist">
  <p class="deneb-checklist-head">Post-install verification</p>
  <ul>
    <li><span class="deneb-checklist-num">01</span><span>Touchscreen boots directly into the native Deneb LVGL UI.</span></li>
    <li><span class="deneb-checklist-num">02</span><span>Local services for print, Web/API, and mDNS are running.</span></li>
    <li><span class="deneb-checklist-num">03</span><span><strong>Maintenance &gt; Update Firmware</strong> offers the Deneb <code>.deneb</code> package path.</span></li>
    <li><span class="deneb-checklist-num">04</span><span>Next: import <a href="/docs/wifi-setup/">Wi-Fi</a> or <a href="/docs/ethernet-setup/">Ethernet</a> via USB, open the <a href="/docs/web-ui/">Web UI</a>, and optionally connect <a href="/docs/cura/">Cura</a>.</span></li>
  </ul>
</div>

## After install

| Task | Where |
| --- | --- |
| Optional: change SSH passwords | Manual `passwd` / `passwd ultimaker` only if you want non-default credentials; login never forces this |
| Configure Wi-Fi | USB `wifi.txt` + Settings > Network |
| Configure Ethernet | USB `eth.txt` + Settings > Network |
| Install a newer Deneb build | [Updating Deneb](/docs/updating/) |
| Understand current gaps | [Project status](https://github.com/jatmn/Deneb/blob/main/docs/PROJECT_STATUS.md) |
| Rebuild packages later | [Build environment](/docs/build-environment/) |

## Returning toward official firmware

There are two USB updaters, and only one of them can select `.img` files:

<div class="deneb-compare" aria-label="USB updater file support comparison">
  <div class="deneb-compare-card is-accent">
    <span class="deneb-compare-kicker">Before full .deneb install</span>
    <h3>Stock / Bootstrap Cygnus Updater</h3>
    <ul class="deneb-compare-list">
      <li><span class="deneb-check-yes">✓</span> Accepts official UltiMaker <code>.img</code> firmware files</li>
      <li><span class="deneb-check-yes">✓</span> Accepts <code>Deneb_get_started.img</code> reinstalls</li>
      <li><span class="deneb-check-yes">✓</span> Accepts <code>Deneb_Update_*.deneb</code> packages</li>
    </ul>
  </div>
  <div class="deneb-compare-card is-warn">
    <span class="deneb-compare-kicker">After full .deneb install</span>
    <h3>Native Deneb Updater</h3>
    <ul class="deneb-compare-list">
      <li><span class="deneb-check-yes">✓</span> Lists and installs lowercase <code>.deneb</code> packages</li>
      <li><span class="deneb-check-no">×</span> Never lists official UltiMaker <code>.img</code> files</li>
      <li><span class="deneb-check-no">×</span> Never lists <code>Deneb_get_started.img</code></li>
    </ul>
  </div>
</div>

Deneb does not present its packages as UltiMaker-signed official images.
Factory reset in the UI is a local-settings reset, not a return to a pristine
vendor image.

If you need a clean vendor image:

- If the printer is still on the stock/bootstrap UI, install an official
  UltiMaker firmware `.img` through that USB firmware update flow.
- If the native Deneb UI is already running, use UltiMaker's own recovery
  guidance for a vendor image. The Deneb **Maintenance > Update Firmware**
  screen cannot install `.img` files.

Keep any personal full-flash backups you made before experimental work; Deneb
does not currently ship a complete independent image/rollback product.

## Troubleshooting

| Symptom | Likely cause | What to try |
| --- | --- | --- |
| Stock UI will not show the bootstrap file | Wrong extension, nested folder, or non-FAT32 stick | Put `Deneb_get_started.img` at the USB root on FAT32 |
| Bootstrap installs but SSH fails | Printer offline, wrong user, or password not yet applied | Confirm network, use `root` / `deneb`, reboot once, reinstall bootstrap if needed |
| `.deneb` package is not listed on the stock/bootstrap updater | Bootstrap never installed, or file extension/case/path issue | Reinstall `Deneb_get_started.img` from that same stock/bootstrap USB flow, keep one `*.deneb` at USB root |
| Update package build fails missing toolchain | Build lane not set up | Run the matching setup script in [Build environment](/docs/build-environment/) |
| `.deneb` install fails audit/smoke checks | Incomplete or mixed package | Rebuild with the release wrapper and only flash a verified package |
| Printer stays on "updating firmware" | Update UI process interrupted | Wait for the reboot watchdog; power-cycle only if it remains stuck well beyond the normal update window |

## Related documents

- [Updating Deneb](/docs/updating/)
- [Build environment](/docs/build-environment/)
- [Bootstrap package notes](https://github.com/jatmn/Deneb/blob/main/packages/ssh-bootstrap/README.md)
- [UI package notes](https://github.com/jatmn/Deneb/blob/main/ui/README.md)
- Historical bootstrap plan (archived, not the live guide):
  [SSH_BOOTSTRAP_PLAN.md](https://github.com/jatmn/Deneb/blob/main/docs/archive/SSH_BOOTSTRAP_PLAN.md)
