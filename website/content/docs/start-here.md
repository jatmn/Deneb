---
title: Getting started
kicker: "Section 01 // Installation & Updates"
subtitle: "First-time two-stage migration from stock UltiMaker 2+ Connect firmware and day-2 .deneb stack updates."
badge: "3 guides"
badgeType: info
weight: 5
sidebar:
  separator: true
---

<div class="deneb-pipeline" aria-label="Two-stage install summary">
  <div class="deneb-stage deneb-stage-accent">
    <span class="deneb-stage-kicker">Stage 01 · Bootstrap</span>
    <h3>Stock firmware → Bootstrap bridge</h3>
    <span class="deneb-stage-file">Deneb_get_started.img</span>
    <p>Installed once from the stock USB updater to enable SSH, Deneb splash branding, and <code>.deneb</code> package support.</p>
  </div>
  <div class="deneb-stage">
    <span class="deneb-stage-kicker">Stage 02 · Native stack &amp; updates</span>
    <h3>Bootstrap → Full Deneb stack</h3>
    <span class="deneb-stage-file">Deneb_Update_&lt;version&gt;.deneb</span>
    <p>Built and audited locally; deploys the native LVGL UI, print service, Web UI, mDNS, and every later update.</p>
  </div>
</div>

<div class="deneb-hub-grid deneb-hub-3">
  <a class="deneb-hub-card" href="/docs/quick-start/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">01 · Beginner</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Getting started (easy guide)</span>
    <span class="deneb-hub-desc">Download the prebuilt bootstrap image and install it via FAT32 USB.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/getting-started/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">02 · Detailed</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Technical installation</span>
    <span class="deneb-hub-desc">Build packages, verify SHA-256 checksums, test SSH, and plan recovery.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/updating/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">03 · Day-2</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Updating</span>
    <span class="deneb-hub-desc">Install newer <code>.deneb</code> packages on an already-bootstrapped printer.</span>
  </a>
</div>
