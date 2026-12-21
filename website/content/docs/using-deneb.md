---
title: Using Deneb
kicker: "Section 02 // Everyday Operation"
subtitle: "Control your UltiMaker 2+ Connect from the 320×240 LVGL touchscreen, the HTTPS browser Web UI, or UltiMaker Cura."
badge: "4 guides"
badgeType: info
weight: 30
sidebar:
  separator: true
---

<div class="deneb-arch-flow deneb-arch-3" aria-label="Three control surfaces sharing one print backend">
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">On-printer</span>
    <span class="deneb-arch-node-title">LVGL Touchscreen</span>
    <span class="deneb-arch-node-desc">Swipe scrolling, drag sliders, USB printing, leveling, and diagnostics at 320×240.</span>
  </div>
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">Trusted LAN</span>
    <span class="deneb-arch-node-title">Browser Web UI</span>
    <span class="deneb-arch-node-desc">Lightweight HTTPS dashboard at <code>https://PRINTER_IP/</code> over lighttpd + <code>deneb-api</code>.</span>
  </div>
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">Desktop slicer</span>
    <span class="deneb-arch-node-title">Cura 5.13 Plugin</span>
    <span class="deneb-arch-node-desc">Local mDNS discovery and cluster upload using Cura's stock UM2+ Connect profile.</span>
  </div>
</div>

<div class="deneb-hub-grid">
  <a class="deneb-hub-card" href="/docs/touchscreen/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">320×240 LVGL</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Touchscreen</span>
    <span class="deneb-hub-desc">Interactive screen gallery, gestures, and everyday printer tasks.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/web-ui/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">HTTPS · Trusted LAN</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Browser Web UI</span>
    <span class="deneb-hub-desc">Monitor status, upload G-code jobs, and control prints from any browser.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/cura/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Desktop slicer</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Cura plugin setup</span>
    <span class="deneb-hub-desc">Install the prebuilt Cura plugin and discover your Deneb printer on LAN.</span>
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
