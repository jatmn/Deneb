---
title: Technical reference
kicker: "Section 05 // Protocols & Integrations"
subtitle: "Motion-controller G-code contracts, mDNS discovery records, cluster REST endpoints, and safety boundaries."
badge: "2 guides"
badgeType: warn
weight: 130
sidebar:
  separator: true
---

<div class="deneb-callout deneb-callout-danger">
  <p class="deneb-callout-title">Physical hardware protocol boundary</p>
  <p>The UltiMaker 2+ Connect controller is not generic modern Marlin. Always verify G-code command semantics and slicer profile conformance before sending jobs to physical hardware.</p>
</div>

<div class="deneb-hub-grid">
  <a class="deneb-hub-card" href="/docs/slicer-compatibility/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">G-code contract</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Slicer compatibility</span>
    <span class="deneb-hub-desc">Supported slicers, Connect-vs-Marlin command hazards, safe command boundary, and conformance rules.</span>
  </a>
  <a class="deneb-hub-card" href="/docs/cura-technical/">
    <div class="deneb-hub-top">
      <span class="deneb-hub-tag">Integration</span>
      <span class="deneb-hub-arrow" aria-hidden="true">→</span>
    </div>
    <span class="deneb-hub-title">Cura technical guide</span>
    <span class="deneb-hub-desc">mDNS advertisement, cluster REST endpoints, UFP extraction flow, and building the plugin from source.</span>
  </a>
</div>
