---
title: Deneb
layout: hextra-home
---

<section class="deneb-hero">
  <div class="deneb-hero-copy">
    <p class="deneb-kicker"><span class="deneb-kicker-dot" aria-hidden="true"></span>Experimental community firmware · UM2+ Connect · no release yet</p>
    <h1>Deneb <span class="deneb-hero-sub">Tail of the Cygnus.</span></h1>
    <p class="deneb-lede">
      Local-first firmware for the UltiMaker 2+ Connect: compact native C services, a responsive 320×240 LVGL touchscreen, a trusted-LAN Web UI, and local Cura printing. It is being rebuilt as one complete firmware image and cannot be installed yet.
    </p>
    <div class="deneb-hero-actions">
      <a class="deneb-btn deneb-btn-primary" href="/docs/quick-start/">Install status →</a>
      <a class="deneb-btn deneb-btn-ghost" href="/docs/">Browse documentation</a>
      <a class="deneb-btn deneb-btn-subtle" href="/docs/touchscreen/">View all 22 screens</a>
    </div>
  </div>
  <div class="deneb-hero-visual">
    <figure class="deneb-hero-art-wrap">
      {{< deneb-artwork >}}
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
      <h3>A way back, by design</h3>
      <p>The image is planned to keep the printer's own bootloader. Recovery and the return to UltiMaker firmware must be proven before any install is offered.</p>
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
      Pixel-accurate 320×240 layout captures from the native interface. Explore all 22 screens in the <a href="/docs/touchscreen/">touchscreen catalog</a>.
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
        <p>A native C cloud connector with on-screen pairing PINs.</p>
      </div>
    </a>
  </div>
</section>

<section class="deneb-section" aria-labelledby="deneb-install-heading">
  <div class="deneb-section-head">
    <div>
      <p class="deneb-eyebrow">03 // One image, one file</p>
      <h2 id="deneb-install-heading" class="deneb-section-title">How installing is planned to work</h2>
    </div>
    <p class="deneb-section-note">
      Not available yet. Deneb is being rebuilt as a complete firmware image, and no install file is offered until recovery is proven on a printer and the known safety and release-blocking problems are fixed on the image.
    </p>
  </div>
  <div class="deneb-pipeline">
    <div class="deneb-stage deneb-stage-accent">
      <span class="deneb-stage-kicker">Planned · Install</span>
      <h3>One file on a USB drive</h3>
      <span class="deneb-stage-file">Maintenance &gt; Update Firmware</span>
      <p>Choose the Deneb install file in the firmware-update screen the printer already has.</p>
      <ul>
        <li>A full wipe: no settings or files are kept</li>
        <li>Writes the motion-controller firmware the image carries</li>
        <li>Later Deneb versions update from USB</li>
      </ul>
      <a class="deneb-stage-link" href="/docs/quick-start/">Read the install status →</a>
    </div>
    <div class="deneb-stage">
      <span class="deneb-stage-kicker">Required first · Recovery</span>
      <h3>Recover, or go back</h3>
      <span class="deneb-stage-file">Recovery partially tested</span>
      <p>Keep USB storage disconnected when starting the printer with reset held. On the test printer, a menu timeout starts USB recovery automatically and can overwrite the firmware.</p>
      <ul>
        <li>On one legacy install, the printer reported UltiMaker 1.5.3 and stock services started</li>
        <li>The first 324 firmware blocks were unchanged. The final 179 bytes differed from the file after startup for an unknown reason</li>
        <li>Recovery after a failed install and return from the new Deneb image still need testing</li>
        <li>UltiMaker's firmware is linked, never redistributed</li>
      </ul>
      <a class="deneb-stage-link" href="/docs/quick-start/#recovery-and-the-way-back">Read about recovery →</a>
    </div>
  </div>
</section>

<section class="deneb-section" aria-labelledby="deneb-start-heading">
  <div class="deneb-section-head">
    <div>
      <p class="deneb-eyebrow">04 // Where to go</p>
      <h2 id="deneb-start-heading" class="deneb-section-title">Start where you are</h2>
    </div>
  </div>
  <div class="deneb-pathways">
    <a class="deneb-pathway" href="/docs/quick-start/">
      <span class="deneb-pathway-kicker">Printer on UltiMaker firmware</span>
      <h3>Install status</h3>
      <p>Deneb cannot be installed yet. See what is being built and how far it is.</p>
    </a>
    <a class="deneb-pathway" href="/docs/earlier-install/">
      <span class="deneb-pathway-kicker">Printer already running Deneb</span>
      <h3>Earlier two-file install</h3>
      <p>That install is retired. Read what still works and the way back to UltiMaker firmware.</p>
    </a>
    <a class="deneb-pathway" href="/docs/cura/">
      <span class="deneb-pathway-kicker">Desktop slicer</span>
      <h3>Connect UltiMaker Cura</h3>
      <p>Drop the prebuilt <code>.curapackage</code> plugin into Cura 5.13 for local-network discovery.</p>
    </a>
  </div>
</section>
