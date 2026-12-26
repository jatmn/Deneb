---
title: Documentation
kicker: "Deneb // Operator Manual"
subtitle: "Install status, touchscreen and Web UI guides, network setup, and slicer reference for Deneb on the UltiMaker 2+ Connect."
badge: "11 guides · Touchscreen gallery"
badgeType: info
cascade:
  type: docs
---

<div class="deneb-compare deneb-compare-3" aria-label="Recommended starting points">
  <div class="deneb-compare-card is-accent">
    <span class="deneb-compare-kicker">01 · Printer on UltiMaker firmware</span>
    <h3>Installing Deneb</h3>
    <p>Not available yet. See what is being built, how the one-file USB install is planned to work, and current progress.</p>
    <a class="deneb-stage-link" href="/docs/quick-start/">Open install status →</a>
  </div>
  <div class="deneb-compare-card is-warn">
    <span class="deneb-compare-kicker">02 · Printer already running Deneb</span>
    <h3>Earlier two-file install</h3>
    <p>That install is retired and gets no fixes. Read what still works and how to return to UltiMaker firmware.</p>
    <a class="deneb-stage-link" href="/docs/earlier-install/">Open retired-install notes →</a>
  </div>
  <div class="deneb-compare-card is-ok">
    <span class="deneb-compare-kicker">03 · What Deneb does</span>
    <h3>Touchscreen, Web UI &amp; Cura</h3>
    <p>Browse the 320×240 touchscreen gallery, the HTTPS local Web UI, and Cura local-network printing.</p>
    <a class="deneb-stage-link" href="/docs/touchscreen/">Open touchscreen gallery →</a>
  </div>
</div>

<div class="deneb-callout">
  <p class="deneb-callout-title">Public docs vs. GitHub repository</p>
  <p>This site is the source of truth for what you can install and do with Deneb. Detailed project status, dated hardware evidence, and developer checklists live in the <a href="https://github.com/jatmn/Deneb/tree/main/docs" target="_blank" rel="noopener noreferrer">GitHub repository</a>.</p>
</div>

## Getting started

<div class="deneb-hub-grid">
  <a class="deneb-hub-card" href="/docs/quick-start/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">01 · Not available yet</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Installing Deneb</span>
    <span class="deneb-hub-desc">What is being built, the planned one-file USB install, recovery, and progress.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/earlier-install/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">02 · Retired</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Earlier two-file install</span>
    <span class="deneb-hub-desc">For printers already running <code>Deneb_get_started.img</code> and a <code>.deneb</code> package.</span>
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
    <span class="deneb-mini-bezel-label"><span>Network</span><span>Setup</span></span>
  </a>
</div>

<div class="deneb-hub-grid">
  <a class="deneb-hub-card" href="/docs/touchscreen/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Interactive gallery</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Touchscreen</span>
    <span class="deneb-hub-desc">Searchable 320×240 LVGL screen gallery, gestures, and everyday printer tasks.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/web-ui/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">HTTPS · Trusted LAN</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Browser Web UI</span>
    <span class="deneb-hub-desc">Trusted-LAN browser dashboard for status, uploads, manual control, and settings.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/cura/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Cura 5.13 and 5.14.1</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Cura plugin setup</span>
    <span class="deneb-hub-desc">Download the prebuilt <code>.curapackage</code> plugin and connect your printer over LAN.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/network-security/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Trusted LAN only</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Network security</span>
    <span class="deneb-hub-desc">Who on your network can control the printer, and what a Web password protects.</span>
  </a>
</div>

## Network setup

<div class="deneb-hub-grid">
  <a class="deneb-hub-card" href="/docs/wifi-setup/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Touchscreen &amp; wifi.txt</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Wi-Fi setup</span>
    <span class="deneb-hub-desc">Connect on screen, over Ethernet, or with an interactive <code>wifi.txt</code> USB builder.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/ethernet-setup/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">DHCP &amp; eth.txt</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Ethernet setup</span>
    <span class="deneb-hub-desc">DHCP out of the box, or generate <code>eth.txt</code> for static IP, DNS, hostname, and NTP.</span>
  </a>
</div>

## Building from source

<div class="deneb-hub-grid">
  <a class="deneb-hub-card" href="/docs/build-environment/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Early developer build</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Building Deneb</span>
    <span class="deneb-hub-desc">Build the developer OpenWrt RAM image on Linux and check its version and recovery hashes.</span>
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
    <span class="deneb-hub-desc">Cura support, PrusaSlicer/OrcaSlicer dev profiles, and Connect G-code safety rules.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/cura-technical/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">API &amp; mDNS</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Cura technical guide</span>
    <span class="deneb-hub-desc">mDNS discovery, cluster REST endpoints, UFP upload flow, and building the plugin.</span>
  </a>
</div>
