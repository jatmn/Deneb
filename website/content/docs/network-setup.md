---
title: Network setup
kicker: "Section 03 // Local Connectivity"
subtitle: "Client-only networking with no captive portal—connect via Ethernet DHCP, on-screen Wi-Fi setup, or plain-text USB config files."
badge: "Interactive builders"
badgeType: ok
weight: 80
sidebar:
  separator: true
---

<div class="deneb-arch-flow deneb-arch-3" aria-label="USB network import workflow">
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">Option A · On screen</span>
    <span class="deneb-arch-node-title">Touchscreen or Ethernet</span>
    <span class="deneb-arch-node-desc">Ethernet uses DHCP automatically; on the installed build, enter Wi-Fi in <strong>Settings → Network</strong> or the Web UI.</span>
  </div>
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">Option B · USB file</span>
    <span class="deneb-arch-node-title">Create wifi.txt / eth.txt</span>
    <span class="deneb-arch-node-desc">Generate a plain-text config for WPA2/WPA3, static IP, DNS, hostname, or NTP and copy it to a FAT32 USB root.</span>
  </div>
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">Import &amp; save</span>
    <span class="deneb-arch-node-title">Auto-connect on boot</span>
    <span class="deneb-arch-node-desc">Import from <strong>Settings → Network</strong> on the touchscreen. Settings persist across reboots.</span>
  </div>
</div>

<div class="deneb-hub-grid">
  <a class="deneb-hub-card" href="/docs/wifi-setup/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Wireless · wifi.txt</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Wi-Fi setup</span>
    <span class="deneb-hub-desc">On-screen setup, Ethernet Web setup, and interactive <code>wifi.txt</code> builder.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/ethernet-setup/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Wired · eth.txt</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Ethernet setup</span>
    <span class="deneb-hub-desc">DHCP out of the box, plus an interactive <code>eth.txt</code> builder for static IP, DNS, and NTP.</span>
  </a>
</div>
