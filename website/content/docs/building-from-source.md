---
title: Building from source
kicker: "Section 04 // Cross-Compilation"
subtitle: "Prepare a reproducible MIPS little-endian musl release host on native Debian/Linux or Windows with Debian WSL 2."
badge: "OpenWrt 25.12.6"
badgeType: info
weight: 110
sidebar:
  separator: true
---

<div class="deneb-compare" aria-label="Supported release build lanes">
  <div class="deneb-compare-card is-accent">
    <span class="deneb-compare-kicker">Lane 1 · Native Linux</span>
    <h3>Debian / Debian-compatible</h3>
    <p>Stores cross-dependencies inside the checkout's ignored <code>build/deneb-cross/</code> directory and runs as your normal user.</p>
  </div>
  <div class="deneb-compare-card is-warn">
    <span class="deneb-compare-kicker">Lane 2 · Windows host</span>
    <h3>Windows + Debian WSL 2</h3>
    <p>Uses PowerShell wrappers invoking Debian WSL with an isolated <code>/root/deneb-build/</code> dependency layout.</p>
  </div>
</div>

<div class="deneb-hub-grid">
  <a class="deneb-hub-card" href="/docs/build-environment/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Toolchain &amp; audits</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Build environment</span>
    <span class="deneb-hub-desc">Pinned SHA-256 dependency manifest, setup scripts, release builds, and lane verification commands.</span>
  </a>
</div>
