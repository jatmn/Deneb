---
title: Network setup
kicker: "Section 03 // Local Connectivity"
subtitle: "No stock captive portal—configure Wi-Fi or wired Ethernet with plain-text USB files imported directly from the touchscreen."
badge: "Interactive builders"
badgeType: ok
weight: 80
sidebar:
  separator: true
---

<div class="deneb-arch-flow deneb-arch-3" aria-label="USB network import workflow">
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">Step 01</span>
    <span class="deneb-arch-node-title">Create config file</span>
    <span class="deneb-arch-node-desc">Generate <code>wifi.txt</code> or <code>eth.txt</code> (UTF-8, no BOM) and copy to FAT32 USB root.</span>
  </div>
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">Step 02</span>
    <span class="deneb-arch-node-title">Import on screen</span>
    <span class="deneb-arch-node-desc">Open <strong>Settings &gt; Network</strong> on the touchscreen and tap the matching USB import button.</span>
  </div>
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">Step 03</span>
    <span class="deneb-arch-node-title">Auto-connect on boot</span>
    <span class="deneb-arch-node-desc">Settings persist in UCI across reboots, including custom hostname, static IP, DNS, and NTP.</span>
  </div>
</div>

<div class="deneb-hub-grid">
  <a class="deneb-hub-card" href="/docs/wifi-setup/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Wireless · wifi.txt</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Wi-Fi setup</span>
    <span class="deneb-hub-desc">Interactive <code>wifi.txt</code> generator, encryption types, field aliases, and SSH NTP guide.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/ethernet-setup/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Wired · eth.txt</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Ethernet setup</span>
    <span class="deneb-hub-desc">Interactive <code>eth.txt</code> generator for static IP, DNS, and NTP, or resetting back to DHCP.</span>
  </a>
</div>
