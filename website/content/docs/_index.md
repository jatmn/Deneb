---
title: Documentation
kicker: "Deneb // Operator Manual"
subtitle: "Step-by-step installation, local-network setup, touchscreen references, and cross-build guides for experimental Deneb on the UltiMaker 2+ Connect."
badge: "11 guides · 21 screens"
badgeType: info
cascade:
  type: docs
---

<div class="deneb-compare deneb-compare-3" aria-label="Recommended starting tracks">
  <div class="deneb-compare-card is-accent">
    <span class="deneb-compare-kicker">Track 01 · Stock printer</span>
    <h3>First-time install</h3>
    <p>Still on official UltiMaker software? Flash the prebuilt bootstrap image via USB first.</p>
    <a class="deneb-stage-link" href="/docs/quick-start/">Open easy guide →</a>
  </div>
  <div class="deneb-compare-card is-ok">
    <span class="deneb-compare-kicker">Track 02 · Already running Deneb</span>
    <h3>Build &amp; update stack</h3>
    <p>Build, SHA-256 verify, and install newer <code>.deneb</code> stack packages over USB.</p>
    <a class="deneb-stage-link" href="/docs/updating/">Open updating guide →</a>
  </div>
  <div class="deneb-compare-card is-warn">
    <span class="deneb-compare-kicker">Track 03 · Desktop printing</span>
    <h3>Connect LAN &amp; Cura</h3>
    <p>Import <code>wifi.txt</code> or <code>eth.txt</code>, open the Web UI, and drop the plugin into Cura 5.13.</p>
    <a class="deneb-stage-link" href="/docs/cura/">Open Cura setup →</a>
  </div>
</div>

<div class="deneb-callout">
  <p class="deneb-callout-title">Public docs vs. GitHub repository</p>
  <p>This site hosts operator-facing installation, usage, network, build, and slicer guides. Project planning, dated evidence ledgers, and agent checklists remain in the <a href="https://github.com/jatmn/Deneb/tree/main/docs" target="_blank" rel="noopener noreferrer">GitHub repository</a>.</p>
</div>

## Getting started

<div class="deneb-hub-grid deneb-hub-3">
  <a class="deneb-hub-card" href="/docs/quick-start/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">01 · Beginner</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Getting started (easy guide)</span>
    <span class="deneb-hub-desc">Download the ready-made bootstrap image and install it from a FAT32 USB drive.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/getting-started/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">02 · Full flow</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Technical installation</span>
    <span class="deneb-hub-desc">Build packages, verify checksums and SSH, flash the full stack, and plan recovery.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/updating/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">03 · Day-2</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Updating</span>
    <span class="deneb-hub-desc">Build, verify, and install later <code>.deneb</code> stack packages on an already-bootstrapped printer.</span>
  </a>
</div>

## Using Deneb

<div class="deneb-mini-bezels" aria-label="Touchscreen preview strip">
  <a class="deneb-mini-bezel-card" href="/docs/touchscreen/">
    <img src="/images/screens/home.png" width="320" height="240" alt="Home screen preview">
    <span class="deneb-mini-bezel-label"><span>Home</span><span>320×240</span></span>
  </a>
  <a class="deneb-mini-bezel-card" href="/docs/touchscreen/">
    <img src="/images/screens/temperature.png" width="320" height="240" alt="Temperature screen preview">
    <span class="deneb-mini-bezel-label"><span>Temperature</span><span>Sliders</span></span>
  </a>
  <a class="deneb-mini-bezel-card" href="/docs/touchscreen/">
    <img src="/images/screens/status.png" width="320" height="240" alt="Status screen preview">
    <span class="deneb-mini-bezel-label"><span>Status</span><span>Live job</span></span>
  </a>
  <a class="deneb-mini-bezel-card" href="/docs/touchscreen/">
    <img src="/images/screens/network.png" width="320" height="240" alt="Network screen preview">
    <span class="deneb-mini-bezel-label"><span>Network</span><span>USB import</span></span>
  </a>
</div>

<div class="deneb-hub-grid deneb-hub-3">
  <a class="deneb-hub-card" href="/docs/touchscreen/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">21 screens</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Touchscreen</span>
    <span class="deneb-hub-desc">Searchable 320×240 LVGL screen catalog, swipe gestures, and drag sliders.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/web-ui/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Local LAN</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Web UI</span>
    <span class="deneb-hub-desc">Trusted-LAN browser control for status, job upload, pause, resume, and cancel.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/cura/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Cura 5.13</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Cura plugin setup</span>
    <span class="deneb-hub-desc">Download the prebuilt <code>.curapackage</code> plugin and connect your printer over LAN.</span>
  </a>
</div>

## Network setup

<div class="deneb-hub-grid">
  <a class="deneb-hub-card" href="/docs/wifi-setup/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Interactive builder · wifi.txt</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Wi-Fi setup</span>
    <span class="deneb-hub-desc">Generate and import <code>wifi.txt</code> from FAT32 USB for WPA2/WPA3, static IP, hostname, and NTP.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/ethernet-setup/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Interactive builder · eth.txt</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Ethernet setup</span>
    <span class="deneb-hub-desc">Generate and import <code>eth.txt</code> for wired static IP, DNS, and NTP, or reset back to DHCP.</span>
  </a>
</div>

## Building from source

<div class="deneb-hub-grid">
  <a class="deneb-hub-card" href="/docs/build-environment/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Cross-build · MIPS musl</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Build environment</span>
    <span class="deneb-hub-desc">Native Debian/Linux and Windows/WSL 2 lanes, pinned OpenWrt 25.12.6 toolchain, and audit verification.</span>
  </a>
</div>

## Technical reference

<div class="deneb-hub-grid">
  <a class="deneb-hub-card" href="/docs/slicer-compatibility/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Protocol safety</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Slicer compatibility</span>
    <span class="deneb-hub-desc">Cura support matrix, Connect controller G-code hazards, and third-party slicer requirements.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/cura-technical/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">API &amp; mDNS</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Cura technical guide</span>
    <span class="deneb-hub-desc">mDNS discovery, cluster REST endpoints, UFP extraction flow, and building the plugin from source.</span>
  </a>
</div>
