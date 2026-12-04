---
title: Deneb
layout: hextra-home
---

<section class="deneb-hero">
  <div class="deneb-hero-copy">
    <p class="deneb-kicker"><span class="deneb-kicker-dot" aria-hidden="true"></span>Experimental community firmware · UM2+ Connect</p>
    <h1>Deneb <span class="deneb-hero-sub">Tail of the Cygnus.</span></h1>
    <p class="deneb-lede">
      Local-first firmware for the UltiMaker 2+ Connect. Replaces stock Python services with compact native C components, a responsive 320×240 LVGL touchscreen, a trusted-LAN Web UI, and local Cura printing.
    </p>
    <div class="deneb-hero-actions">
      <a class="deneb-btn deneb-btn-primary" href="/docs/quick-start/">Get started →</a>
      <a class="deneb-btn deneb-btn-ghost" href="/docs/">Browse documentation</a>
      <a class="deneb-btn deneb-btn-subtle" href="/docs/touchscreen/">View all 21 screens</a>
    </div>
  </div>
  <div class="deneb-hero-visual">
    <figure class="deneb-hero-art-wrap">
      <img
        src="/images/branding/deneb-readme-banner.jpg"
        width="640"
        height="430"
        alt="Deneb: Tail of the Cygnus artwork"
      >
    </figure>
    <div class="deneb-spec-strip" aria-label="Platform highlights">
      <div class="deneb-spec-cell">
        <span class="deneb-spec-label">Display</span>
        <span class="deneb-spec-value">320×240 LVGL</span>
      </div>
      <div class="deneb-spec-cell">
        <span class="deneb-spec-label">Runtime</span>
        <span class="deneb-spec-value">Native C stack</span>
      </div>
      <div class="deneb-spec-cell">
        <span class="deneb-spec-label">Network</span>
        <span class="deneb-spec-value">Trusted LAN</span>
      </div>
      <div class="deneb-spec-cell">
        <span class="deneb-spec-label">License</span>
        <span class="deneb-spec-value">MPL-2.0</span>
      </div>
    </div>
  </div>
</section>

<section class="deneb-section" aria-labelledby="deneb-pillars-heading">
  <div class="deneb-section-head">
    <div>
      <p class="deneb-eyebrow">01 // Architecture</p>
      <h2 id="deneb-pillars-heading" class="deneb-section-title">Built for constrained hardware</h2>
    </div>
    <p class="deneb-section-note">
      Engineered for the UM2+ Connect's limited CPU, memory, and flash without sacrificing day-to-day usability.
    </p>
  </div>
  <div class="deneb-pillars">
    <article class="deneb-pillar">
      <span class="deneb-pillar-num">01 / UI</span>
      <h3>Gesture-native touchscreen</h3>
      <p>Vertical swipe scrolling and horizontal drag sliders replace the stock tap-only menus across 21 rebuilt screens.</p>
    </article>
    <article class="deneb-pillar">
      <span class="deneb-pillar-num">02 / PRINT</span>
      <h3>Unified print backend</h3>
      <p>USB jobs, browser uploads, and Cura local-network prints all run through one native C print service.</p>
    </article>
    <article class="deneb-pillar">
      <span class="deneb-pillar-num">03 / LAN</span>
      <h3>No captive portal</h3>
      <p>Configure Wi-Fi or Ethernet by dropping <code>wifi.txt</code> or <code>eth.txt</code> on a FAT32 USB drive and importing on-screen.</p>
    </article>
    <article class="deneb-pillar">
      <span class="deneb-pillar-num">04 / RECOVERY</span>
      <h3>Official escape hatch</h3>
      <p>Experimental two-stage overlay that keeps official UltiMaker firmware documented as the recovery path.</p>
    </article>
  </div>
</section>

<section class="deneb-section" aria-labelledby="deneb-features-heading">
  <div class="deneb-section-head">
    <div>
      <p class="deneb-eyebrow">02 // On the printer</p>
      <h2 id="deneb-features-heading" class="deneb-section-title">Every screen, rebuilt in LVGL</h2>
    </div>
    <p class="deneb-section-note">
      Pixel-accurate 320×240 layout captures from the native interface. Explore all 21 screens in the <a href="/docs/touchscreen/">touchscreen catalog</a>.
    </p>
  </div>
  <div class="deneb-card-grid">
    <a class="deneb-card" href="/docs/touchscreen/">
      <figure class="deneb-card-screen">
        <div class="deneb-bezel">
          <img src="/images/screens/temperature.png" width="320" height="240" alt="Temperature screen with drag sliders">
          <div class="deneb-bezel-bar">
            <span>UM2C · 320×240</span>
            <span class="deneb-bezel-led" aria-hidden="true"></span>
          </div>
        </div>
      </figure>
      <div class="deneb-card-copy">
        <span class="deneb-card-tag">01 // Touchscreen</span>
        <h3>Native touchscreen <span class="deneb-card-arrow" aria-hidden="true">→</span></h3>
        <p>Swipe scrolling and drag sliders for nozzle, bed, material workflows, and frame lighting—instead of tap-only stock menus.</p>
      </div>
    </a>
    <a class="deneb-card" href="/docs/web-ui/">
      <figure class="deneb-card-screen">
        <div class="deneb-bezel">
          <img src="/images/screens/status.png" width="320" height="240" alt="Print status screen">
          <div class="deneb-bezel-bar">
            <span>UM2C · 320×240</span>
            <span class="deneb-bezel-led" aria-hidden="true"></span>
          </div>
        </div>
      </figure>
      <div class="deneb-card-copy">
        <span class="deneb-card-tag">02 // Local-network</span>
        <h3>Local-network printing <span class="deneb-card-arrow" aria-hidden="true">→</span></h3>
        <p>Cura mDNS discovery, a trusted-LAN browser Web UI over lighttpd, and USB jobs sharing one native print backend.</p>
      </div>
    </a>
    <a class="deneb-card" href="/docs/wifi-setup/">
      <figure class="deneb-card-screen">
        <div class="deneb-bezel">
          <img src="/images/screens/network.png" width="320" height="240" alt="Network setup screen">
          <div class="deneb-bezel-bar">
            <span>UM2C · 320×240</span>
            <span class="deneb-bezel-led" aria-hidden="true"></span>
          </div>
        </div>
      </figure>
      <div class="deneb-card-copy">
        <span class="deneb-card-tag">03 // Connectivity</span>
        <h3>USB network setup <span class="deneb-card-arrow" aria-hidden="true">→</span></h3>
        <p>Drop <code>wifi.txt</code> or <code>eth.txt</code> onto a FAT32 USB stick for DHCP or static IP, custom DNS, NTP, and hostname.</p>
      </div>
    </a>
    <a class="deneb-card" href="/docs/">
      <figure class="deneb-card-screen">
        <div class="deneb-bezel">
          <img src="/images/screens/digital-factory.png" width="320" height="240" alt="Digital Factory screen">
          <div class="deneb-bezel-bar">
            <span>UM2C · 320×240</span>
            <span class="deneb-bezel-led" aria-hidden="true"></span>
          </div>
        </div>
      </figure>
      <div class="deneb-card-copy">
        <span class="deneb-card-tag">04 // Cloud bridge</span>
        <h3>Digital Factory path <span class="deneb-card-arrow" aria-hidden="true">→</span></h3>
        <p>A native C cloud connector with on-screen pairing PINs, keeping official UltiMaker firmware documented for recovery.</p>
      </div>
    </a>
  </div>
</section>

<section class="deneb-section" aria-labelledby="deneb-install-heading">
  <div class="deneb-section-head">
    <div>
      <p class="deneb-eyebrow">03 // Two-stage install model</p>
      <h2 id="deneb-install-heading" class="deneb-section-title">How migration from stock works</h2>
    </div>
    <p class="deneb-section-note">
      Stock firmware only accepts <code>.img</code> files over USB, so Deneb uses a small bootstrap bridge before the full native stack.
    </p>
  </div>
  <div class="deneb-pipeline">
    <div class="deneb-stage deneb-stage-accent">
      <span class="deneb-stage-kicker">Stage 01 · One-time bootstrap</span>
      <h3>Prepare a stock printer</h3>
      <span class="deneb-stage-file">Deneb_get_started.img</span>
      <p>Download the prebuilt release image, copy it to a FAT32 USB drive, and install through the stock USB updater.</p>
      <ul>
        <li>Enables Dropbear SSH and Deneb boot splash</li>
        <li>Teaches the stock USB updater to accept <code>.deneb</code> packages</li>
        <li>Keeps the stock menu running until Stage 02</li>
      </ul>
      <a class="deneb-stage-link" href="/docs/quick-start/">Follow the easy guide →</a>
    </div>
    <div class="deneb-stage">
      <span class="deneb-stage-kicker">Stage 02 · Full native stack</span>
      <h3>Deploy UI &amp; services</h3>
      <span class="deneb-stage-file">Deneb_Update_&lt;version&gt;.deneb</span>
      <p>Build and audit a verified <code>.deneb</code> package on Debian/Linux or Windows WSL 2, then flash it via USB.</p>
      <ul>
        <li>Installs native LVGL touchscreen, print service, Web UI &amp; mDNS</li>
        <li>Replaces stock captive portal with USB network import</li>
        <li>Used for every day-2 Deneb update afterward</li>
      </ul>
      <a class="deneb-stage-link" href="/docs/getting-started/">Read technical installation →</a>
    </div>
  </div>
</section>

<section class="deneb-section" aria-labelledby="deneb-start-heading">
  <div class="deneb-section-head">
    <div>
      <p class="deneb-eyebrow">04 // Jump right in</p>
      <h2 id="deneb-start-heading" class="deneb-section-title">Start where you are</h2>
    </div>
  </div>
  <div class="deneb-pathways">
    <a class="deneb-pathway" href="/docs/quick-start/">
      <span class="deneb-pathway-kicker">First-time install</span>
      <h3>Stock printer → Bootstrap</h3>
      <p>Step-by-step USB install for printers still running original UltiMaker software.</p>
    </a>
    <a class="deneb-pathway" href="/docs/updating/">
      <span class="deneb-pathway-kicker">Day-2 updates</span>
      <h3>Already running Deneb</h3>
      <p>Build, checksum-verify, and install newer <code>.deneb</code> stack packages safely.</p>
    </a>
    <a class="deneb-pathway" href="/docs/cura/">
      <span class="deneb-pathway-kicker">Desktop slicer</span>
      <h3>Connect UltiMaker Cura</h3>
      <p>Drop the prebuilt <code>.curapackage</code> plugin into Cura 5.13 for local-network discovery.</p>
    </a>
  </div>
</section>
