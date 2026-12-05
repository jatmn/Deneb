---
title: Build environment
kicker: "04 // Building From Source"
subtitle: "Cross-compile all native Deneb services for MIPS little-endian musl (MT7688 soft-float ABI) on native Debian/Linux or Windows with Debian WSL 2."
badge: "OpenWrt 25.12.6 · musl"
badgeType: info
audience: "Release builders"
artifact: "dist/Deneb_Update_*.deneb"
weight: 120
---

Deneb release builds run on Debian or another Debian-compatible Linux host. The target uses Linux/POSIX APIs and a MIPS little-endian musl cross-compiler; MSVC is not a release-build substitute. Windows users may use the same Debian environment through WSL 2, but WSL is not required.

<div class="deneb-compare" aria-label="Native Linux vs Windows WSL 2 build lanes">
  <div class="deneb-compare-card is-accent">
    <span class="deneb-compare-kicker">Lane 1 · Native Debian / Linux</span>
    <h3>Checkout-local dependencies</h3>
    <p>Runs as your checkout user; only missing apt packages need <code>sudo</code>.</p>
    <div class="deneb-kv-list">
      <div class="deneb-kv-row">
        <span class="deneb-kv-label">Dependency tree</span>
        <code class="deneb-kv-cmd">build/deneb-cross/</code>
      </div>
      <div class="deneb-kv-row">
        <span class="deneb-kv-label">Setup script</span>
        <code class="deneb-kv-cmd">tools/setup-linux-build.sh</code>
      </div>
      <div class="deneb-kv-row">
        <span class="deneb-kv-label">Release script</span>
        <code class="deneb-kv-cmd">tools/build-update-release.sh</code>
      </div>
    </div>
  </div>
  <div class="deneb-compare-card is-warn">
    <span class="deneb-compare-kicker">Lane 2 · Windows + Debian WSL 2</span>
    <h3>Isolated WSL root layout</h3>
    <p>PowerShell wrapper drives Debian WSL 2 without modifying host Windows toolchains.</p>
    <div class="deneb-kv-list">
      <div class="deneb-kv-row">
        <span class="deneb-kv-label">Dependency tree (inside WSL)</span>
        <code class="deneb-kv-cmd">/root/deneb-build/</code>
      </div>
      <div class="deneb-kv-row">
        <span class="deneb-kv-label">Setup script</span>
        <code class="deneb-kv-cmd">tools/setup-wsl-build.sh</code>
      </div>
      <div class="deneb-kv-row">
        <span class="deneb-kv-label">Release script</span>
        <code class="deneb-kv-cmd">tools/build-update-release.ps1</code>
      </div>
    </div>
  </div>
</div>

<div class="deneb-callout deneb-callout-warn">
  <p class="deneb-callout-title">Keep the two build lanes isolated</p>
  <p>Do not mix the lanes: native Linux scripts keep dependencies in the checkout's <code>build/deneb-cross/</code> directory, while the Windows/WSL PowerShell wrapper stores its pinned toolchain and libraries under <code>/root</code> inside the WSL Debian distribution.</p>
</div>

## Choose a build lane

First-time printer installation also needs the stock-firmware bootstrap package
from `tools/build-get-started.sh` or `tools/build-get-started.ps1`. That package
does not require the MIPS cross toolchain. See
[Technical installation](/docs/getting-started/) and [Updating Deneb](/docs/updating/).

## Lane 1: native Debian/Linux

Install Git, clone the repository, and initialize its pinned submodules:

```sh
sudo apt-get update
sudo apt-get install --no-install-recommends \
  build-essential bzip2 ca-certificates cmake curl file \
  git make pkg-config python3 tar xz-utils zstd
git clone --recurse-submodules https://github.com/jatmn/Deneb.git
cd Deneb
```

Prepare the pinned cross-toolchain and Mbed TLS dependency, then create and audit an experimental package:

```sh
bash tools/setup-linux-build.sh "$PWD"
bash tools/build-update-release.sh --rebuild-zmq --rebuild-lighttpd
```

The setup uses separate OpenWrt dependency and component build directories.
Rerun the setup and first-build commands when upgrading from the older
musl.cc toolchain to build all inputs for the MT7688 soft-float ABI.

Later experimental builds reuse those dependency trees:

```sh
bash tools/build-update-release.sh
```

The script cross-builds all native services, packages
`dist/Deneb_Update_<git-describe>.deneb`, and audits the archive. Trust a
package only after it prints `Verified native-only print service package`,
exits zero, and publishes the matching post-audit `.deneb.sha256` sidecar.
Before installation, follow the source-and-USB verification handoff in
[Updating Deneb](/docs/updating/#verify-and-copy-the-update-package).

Nightly and stable packages require verified stock/native evidence summaries:

```sh
bash tools/build-update-release.sh \
  --release-channel nightly \
  --printsvc-stock-summary /absolute/path/to/stock-summary \
  --printsvc-native-summary /absolute/path/to/native-summary \
  --printsvc-native-evidence-summary /absolute/path/to/evidence-summary
```

## Lane 2: Windows checkout with Debian WSL 2

### Prerequisites

Use Windows 10 2004 or later or Windows 11 with virtualization enabled, Git, PowerShell, administrator access for WSL installation/repair, and internet access for the initial dependency setup.

```powershell
wsl --install -d Debian
wsl --update
wsl --status
wsl --list --verbose
wsl -d Debian -u root -- whoami
```

Reboot if requested and ensure Debian reports WSL version 2. The final command must print `root`; no `/etc/wsl.conf` default-user change is required.

Initialize the pinned repository submodules from Windows:

```powershell
git submodule update --init --recursive
```

Keep the checkout on a drive-letter path such as `C:\temp\Deneb`. The wrapper supports paths exposed to WSL as `/mnt/<drive>/...`; UNC-only paths are not supported.

### Setup

From PowerShell at the repository root, run the WSL setup command inside Debian:

```powershell
$repo = '/mnt/' + $PWD.Drive.Name.ToLower() + $PWD.Path.Substring(2).Replace('\', '/')
wsl -d Debian -u root -- sh "$repo/tools/setup-wsl-build.sh" "$repo"
```

The setup script installs Debian host tools (including Python 3 for host UI
screenshot conversion), refuses to overwrite incomplete dependency directories,
and verifies archives before extracting them.

<div class="deneb-pin-grid" aria-label="Pinned cross-build dependency hashes">
  <div class="deneb-pin-card">
    <div class="deneb-pin-top">
      <span class="deneb-pin-name">OpenWrt ramips/mt76x8 toolchain</span>
      <span class="deneb-pin-ver">25.12.6</span>
    </div>
    <code class="deneb-pin-hash">628559363d3e41da6cc298ed0a27b81fbc3843a2758228c7697861defd324da3</code>
  </div>
  <div class="deneb-pin-card">
    <div class="deneb-pin-top">
      <span class="deneb-pin-name">Mbed TLS (TF-PSA-Crypto 1.3.0)</span>
      <span class="deneb-pin-ver">4.3.0</span>
    </div>
    <code class="deneb-pin-hash">1c87cba094cb40f097ebe0eba440a74939b71dab4e1d0d566bc90749ff381d18</code>
  </div>
  <div class="deneb-pin-card">
    <div class="deneb-pin-top">
      <span class="deneb-pin-name">ZeroMQ</span>
      <span class="deneb-pin-ver">4.3.5</span>
    </div>
    <code class="deneb-pin-hash">6653ef5910f17954861fe72332e68b03ca6e4d9c7160eb3a8de5a5a913bfab43</code>
  </div>
  <div class="deneb-pin-card">
    <div class="deneb-pin-top">
      <span class="deneb-pin-name">lighttpd</span>
      <span class="deneb-pin-ver">1.4.85</span>
    </div>
    <code class="deneb-pin-hash">18de51b393bac4a6827879e1a7ff377c169e414bae92cd245091d80fc2601d13</code>
  </div>
</div>

The setup script prepares the toolchain and Mbed TLS. The release wrapper downloads and hash-verifies ZeroMQ and lighttpd when their rebuild switches are used.

### Build and audit

The first build creates the pinned ZeroMQ and lighttpd dependency trees:

```powershell
powershell -ExecutionPolicy Bypass -File tools/build-update-release.ps1 `
  -RebuildZmq -RebuildLighttpd
```

Later experimental builds reuse those trees:

```powershell
powershell -ExecutionPolicy Bypass -File tools/build-update-release.ps1
```

Nightly and stable packages additionally require verified stock/native evidence summaries through `-PrintsvcStockSummary`, `-PrintsvcNativeSummary`, and, when applicable, `-PrintsvcNativeEvidenceSummary`. The native Linux equivalents are `--printsvc-stock-summary`, `--printsvc-native-summary`, and `--printsvc-native-evidence-summary`. Do not bypass those gates.

```powershell
powershell -ExecutionPolicy Bypass -File tools/build-update-release.ps1 `
  -ReleaseChannel nightly `
  -PrintsvcStockSummary C:\evidence\stock-summary `
  -PrintsvcNativeSummary C:\evidence\native-summary `
  -PrintsvcNativeEvidenceSummary C:\evidence\native-evidence-summary
```

The PowerShell wrapper remains available for Windows worktrees. A package
exists before all checks finish, so the file alone is not proof of success.
The same zero-exit, verification-message, and matching `.deneb.sha256` sidecar
contract applies before the
[verified USB handoff](/docs/updating/#verify-and-copy-the-update-package).

## Stock menu compatibility audit

All `.deneb` build channels run the stock menu prune fixture using synthetic
inputs. When changing which stock menu files Deneb retains or which services
consume them, run the separate import inventory against a local extraction of
the stock firmware version you are investigating.

```sh
bash tools/deneb-stock-menu-import-check.sh --repo-root /path/to/stock-workspace
```

Use the directory that contains `rootfs/home/cygnus`. Keep the extraction
outside Git and record the stock firmware version with your compatibility
evidence. The inventory checks readable source files for single-line imports
and literal `menu_settings.NAME` references. Check multiline imports, aliases,
and dynamic imports separately before removing retained files or constants.

## Verify either lane

{{< tabs >}}
{{< tab name="Native Debian / Linux" selected=true >}}
```sh
test -x build/deneb-cross/openwrt-25.12.6/toolchain-mipsel_24kc_gcc-14.3.0_musl/bin/mipsel-openwrt-linux-musl-gcc
test -f build/deneb-cross/openwrt-25.12.6/mbedtls-4.3.0-mipsel/lib/libmbedtls.a
test -f build/deneb-cross/openwrt-25.12.6/zeromq-4.3.5/build-musl/lib/libzmq.a
test -x build/deneb-cross/openwrt-25.12.6/lighttpd-1.4.85/build-musl-static/build/lighttpd
git submodule status --recursive
git status --short
```
{{< /tab >}}
{{< tab name="Windows PowerShell" >}}
```powershell
wsl -d Debian -u root -- bash -lc '/root/deneb-build/openwrt-25.12.6/toolchain-mipsel_24kc_gcc-14.3.0_musl/bin/mipsel-openwrt-linux-musl-gcc --version'
wsl -d Debian -u root -- bash -lc 'test -f /root/deneb-build/openwrt-25.12.6/mbedtls-4.3.0-mipsel/lib/libmbedtls.a'
wsl -d Debian -u root -- bash -lc 'test -f /root/deneb-build/openwrt-25.12.6/zeromq-4.3.5/build-musl/lib/libzmq.a'
wsl -d Debian -u root -- bash -lc 'test -x /root/deneb-build/openwrt-25.12.6/lighttpd-1.4.85/build-musl-static/build/lighttpd'
git submodule status --recursive
git status --short
```
{{< /tab >}}
{{< /tabs >}}

## Windows/WSL backup and recovery

After the environment works, export it before major WSL or dependency changes:

```powershell
wsl --shutdown
wsl --export Debian C:\Backups\deneb-debian-wsl.tar
```

Never run `wsl --unregister Debian` without a verified export. If startup fails, try `wsl --shutdown`, `wsl --update`, a Windows reboot, and an elevated WSL service repair before replacing the distribution.
