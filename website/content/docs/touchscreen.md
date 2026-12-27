---
title: Touchscreen
kicker: "02 // Using Deneb"
subtitle: "Browse the 320×240 LVGL touchscreen gallery and learn the gestures, printing flows, and settings."
badge: "Interactive gallery · Host examples"
badgeType: info
audience: "Printer operators"
artifact: "deneb-ui (LVGL)"
weight: 40
---

Deneb replaces the stock tap-only menus with a native 320×240 LVGL interface.

<div class="deneb-compare" aria-label="Stock UI vs Deneb LVGL touchscreen">
  <div class="deneb-compare-card">
    <span class="deneb-compare-kicker">Stock Cygnus UI</span>
    <h3>Tap-only legacy menus</h3>
    <ul class="deneb-compare-list">
      <li><span class="deneb-check-no">×</span> Tap-only pagination and incremental controls</li>
      <li><span class="deneb-check-no">×</span> Wi-Fi configured via AP captive portal</li>
      <li><span class="deneb-check-no">×</span> Status, Manual Control, and Temperature buried in submenus</li>
    </ul>
  </div>
  <div class="deneb-compare-card is-accent">
    <span class="deneb-compare-kicker">Deneb Native LVGL</span>
    <h3>Gesture-driven 320×240 interface</h3>
    <ul class="deneb-compare-list">
      <li><span class="deneb-check-yes">✓</span> Vertical swipe scrolling &amp; horizontal drag sliders</li>
      <li><span class="deneb-check-yes">✓</span> On-screen Wi-Fi setup &amp; USB config import (<code>wifi.txt</code> / <code>eth.txt</code>)</li>
      <li><span class="deneb-check-yes">✓</span> Status, Manual Control &amp; Temperature promoted to Home</li>
    </ul>
  </div>
</div>

- **Gestures:** swipe vertically to scroll lists and drag sliders horizontally on Temperature, Material, and Frame Lighting. Use the on-screen buttons and Back arrow to change screens.
- **Idle dimming:** on the installed build, **Home** and **Status** dim in three steps after 1, 2, and 3 idle minutes (first touch wakes without pressing a button; printing, heating, or faults restore full brightness).
- **Build modes:** the default RAM test opens a read-only status monitor, and the interactive RAM preview lets you browse menus and USB files without heating or printing. Full printing, material, and settings controls belong to the installed build (currently tested on a computer; hardware proof pending).

## Screen gallery

These 320×240 captures are rendered on a computer with sample data. Click any screen to zoom 2×, and use the arrow keys or modal buttons to step through the filtered set.

<div class="deneb-filter-bar" data-screen-filters role="region" aria-label="Filter touchscreen screens">
  <div class="deneb-filter-pills">
    <button type="button" class="deneb-filter-btn is-active" data-filter="all" aria-pressed="true">All (65)</button>
    <button type="button" class="deneb-filter-btn" data-filter="printing" aria-pressed="false">Printing (16)</button>
    <button type="button" class="deneb-filter-btn" data-filter="maintenance" aria-pressed="false">Maintenance (18)</button>
    <button type="button" class="deneb-filter-btn" data-filter="settings" aria-pressed="false">Settings (31)</button>
  </div>
  <input type="search" class="deneb-filter-search" data-screen-search placeholder="Filter screens…" aria-label="Search touchscreen screens">
  <span class="deneb-filter-count" data-screen-count aria-live="polite">Showing 65 of 65</span>
</div>

<div class="deneb-catalog">
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/home.png" data-title="Home" data-caption="Scroll to reach all controls. Tap the printer name for Network or the connection indicator for Digital Factory.">
    <div class="deneb-bezel">
      <img src="/images/screens/home.png" width="320" height="240" alt="Home screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Home</h3>
    <p>Scroll to reach all controls. Tap the printer name for Network or the connection indicator for Digital Factory.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/status.png" data-title="Status" data-caption="Check temperatures, active job progress, or pause/stop controls. Tap LAN request within 15 seconds to inspect recent remote attempts.">
    <div class="deneb-bezel">
      <img src="/images/screens/status.png" width="320" height="240" alt="Status screen with a yellow LAN request badge">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Status</h3>
    <p>Check temperatures, active job progress, or pause/stop controls. Tap <strong>LAN request</strong> within 15 seconds to inspect recent remote attempts.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/printing.png" data-title="Printing" data-caption="Shows the active file, requested material, progress, and estimated remaining time. Tap Pause and wait for Paused.">
    <div class="deneb-bezel">
      <img src="/images/screens/printing.png" width="320" height="240" alt="Bracket.gcode requests PLA and is 43% complete, with 57 minutes left of an estimated 1 hour 40 minutes" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Printing</h3>
    <p>Shows the active file, requested material, progress, and estimated remaining time. Tap Pause and wait for Paused.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/paused.png" data-title="Paused" data-caption="The nozzle is off and usually parked at the front left. The plate stays warm. Tap Resume to continue the print, Material to change the filament or Stop to end the print.">
    <div class="deneb-bezel">
      <img src="/images/screens/paused.png" width="320" height="240" alt="Paused print with Resume, Material and Stop available" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Paused</h3>
    <p>The nozzle is off and usually parked at the front left. The plate stays warm. Tap Resume to continue the print, Material to change the filament or Stop to end the print.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/stop-print.png" data-title="Stop this print?" data-caption="Stop asks before it ends a print or a pause. No, go back leaves the job as it is. The page closes by itself when the job ends.">
    <div class="deneb-bezel">
      <img src="/images/screens/stop-print.png" width="320" height="240" alt="Question before a print is stopped, with Stop and No, go back" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Stop this print?</h3>
    <p>Stop asks before it ends a print or a pause. <strong>No, go back</strong> leaves the job as it is. The page closes by itself when the job ends.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/print-from-usb.png" data-title="Print from USB" data-caption="Browse a FAT USB drive or tap Saved jobs at the top to print files stored on the microSD card.">
    <div class="deneb-bezel">
      <img src="/images/screens/print-from-usb.png" width="320" height="240" alt="Print from USB screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Print from USB</h3>
    <p>Browse a FAT USB drive or tap Saved jobs at the top to print files stored on the microSD card.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/print-folder.png" data-title="USB folder" data-caption="Select a file and tap Review print. Tap the folder row with the up arrow to go back one level.">
    <div class="deneb-bezel">
      <img src="/images/screens/print-folder.png" width="320" height="240" alt="The Lenses folder with Macro Lens Cap.ufp selected" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>USB folder</h3>
    <p>Select a file and tap Review print. Tap the folder row with the up arrow to go back one level.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/saved-jobs.png" data-title="Saved jobs" data-caption="Reprint G-code saved on the microSD card without a USB drive. Tap Print from USB to switch back.">
    <div class="deneb-bezel">
      <img src="/images/screens/saved-jobs.png" width="320" height="240" alt="Saved jobs with a G-code file on the microSD card and a shortcut back to USB" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Saved jobs</h3>
    <p>Reprint G-code saved on the microSD card without a USB drive. Tap Print from USB to switch back.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/saved-job-review.png" data-title="Review a saved job" data-caption="Start a job from the microSD card again, or tap Delete to remove it.">
    <div class="deneb-bezel">
      <img src="/images/screens/saved-job-review.png" width="320" height="240" alt="Bracket.gcode from the microSD card with Start Print on the left and Delete on the right" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Review a saved job</h3>
    <p>Start a job from the microSD card again, or tap Delete to remove it.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/saved-job-delete.png" data-title="Delete a saved job" data-caption="Check the name, then tap Delete to remove the job from the microSD card for good. Cancel keeps it.">
    <div class="deneb-bezel">
      <img src="/images/screens/saved-job-delete.png" width="320" height="240" alt="Question whether to permanently delete Bracket.gcode from the microSD card, with Delete and Cancel buttons" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Delete a saved job</h3>
    <p>Check the name, then tap Delete to remove the job from the microSD card for good. Cancel keeps it.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/print-review.png" data-title="Review print" data-caption="Check thumbnail, estimated print time, material, and nozzle before starting. Leave the USB drive in until the print ends, or tap Save G-code first and print the copy on the microSD card.">
    <div class="deneb-bezel">
      <img src="/images/screens/print-review.png" width="320" height="240" alt="Bracket.gcode with an estimated duration of 1 hour 45 minutes 22 seconds and a material and nozzle mismatch">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Review print</h3>
    <p>Check thumbnail, estimated print time, material, and nozzle before starting. Leave the USB drive in until the print ends, or tap Save G-code first and print the copy on the microSD card.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/print-import.png" data-title="Save a UFP model" data-caption="Tap Save G-code to extract a UFP archive onto the microSD card, then review the saved copy before printing.">
    <div class="deneb-bezel">
      <img src="/images/screens/print-import.png" width="320" height="240" alt="Preview of Macro Lens Cap.ufp with only Save G-code available" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Save a UFP model</h3>
    <p>Tap Save G-code to extract a UFP archive onto the microSD card, then review the saved copy before printing.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/print-conflict.png" data-title="Print conflict" data-caption="Compares the installed material and nozzle against the file. If the material differs, Change Material opens the Material pages. A job from Cura or the Web UI waits meanwhile.">
    <div class="deneb-bezel">
      <img src="/images/screens/print-conflict.png" width="320" height="240" alt="Print mismatch showing Ultimaker PLA Black installed and Generic PETG required, with Cancel, Change Material and Continue Anyway">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Print conflict</h3>
    <p>Compares the installed material and nozzle against the file. If the material differs, Change Material opens the Material pages. A job from Cura or the Web UI waits meanwhile.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/print-interrupted.png" data-title="Print interrupted" data-caption="Shown after a restart or power loss during a print. Informational only: Dismiss never resumes, heats, or moves the printer.">
    <div class="deneb-bezel">
      <img src="/images/screens/print-interrupted.png" width="320" height="240" alt="Print interrupted notice">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Print interrupted</h3>
    <p>Shown after a restart or power loss during a print. Informational only: Dismiss never resumes, heats, or moves the printer.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/plate-cooling.png" data-title="Waiting for the plate to cool" data-caption="Wait for nozzle and bed readings to drop below 60 °C with both targets off. Print removed stays disabled until then; check the part itself before handling.">
    <div class="deneb-bezel">
      <img src="/images/screens/plate-cooling.png" width="320" height="240" alt="Nozzle at 87 °C and bed at 48 °C with Print removed disabled" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Waiting for the plate to cool</h3>
    <p>Wait for nozzle and bed readings to drop below 60 °C with both targets off. Print removed stays disabled until then; check the part itself before handling.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/plate-removal.png" data-title="Confirm print removal" data-caption="Check the build plate in person and tap Print removed only after clearing it.">
    <div class="deneb-bezel">
      <img src="/images/screens/plate-removal.png" width="320" height="240" alt="Check build plate with cooled readings and Print removed available" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Confirm print removal</h3>
    <p>Check the build plate in person and tap Print removed only after clearing it.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/material.png" data-title="Material" data-caption="Select the material, load or change the filament, or move it by 1 mm. For another material, start with Set Material.">
    <div class="deneb-bezel">
      <img src="/images/screens/material.png" width="320" height="240" alt="Material screen with Set Material, Load / Change Material and Move Material">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Material</h3>
    <p>Select the material, load or change the filament, or move it by 1 mm. For another material, start with Set Material.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/change-material.png" data-title="Change Material" data-caption="Suggests the nozzle temperature for the selected material. Tapping Set brings the head to the front, then heats.">
    <div class="deneb-bezel">
      <img src="/images/screens/change-material.png" width="320" height="240" alt="Change Material showing the 245 °C suggestion for Generic PETG and the Set button" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Change Material</h3>
    <p>Suggests the nozzle temperature for the selected material. Tapping <strong>Set</strong> brings the head to the front, then heats.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/load-steps.png" data-title="Load steps" data-caption="Names what to do by hand before the feeder moves: open the lever, push the filament to the nozzle, close the lever.">
    <div class="deneb-bezel">
      <img src="/images/screens/load-steps.png" width="320" height="240" alt="Three numbered steps for loading filament above Back, Load and Stop" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Load steps</h3>
    <p>Names what to do by hand before the feeder moves: open the lever, push the filament to the nozzle, close the lever.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/move-material.png" data-title="Move Material" data-caption="Heat the nozzle with Set, then use Feed 1 mm or Retract 1 mm for small filament adjustments.">
    <div class="deneb-bezel">
      <img src="/images/screens/move-material.png" width="320" height="240" alt="Nozzle heating toward 245 °C with Feed 1 mm and Retract 1 mm disabled" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Move Material</h3>
    <p>Heat the nozzle with Set, then use Feed 1 mm or Retract 1 mm for small filament adjustments.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/set-material.png" data-title="Set Material" data-caption="Pick a brand, type, and color from built-in or imported microSD profiles, then confirm.">
    <div class="deneb-bezel">
      <img src="/images/screens/set-material.png" width="320" height="240" alt="Set Material with the brands Generic and Ultimaker">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Set Material</h3>
    <p>Pick a brand, type, and <a href="/images/screens/set-material-color.png">color</a> from built-in or imported microSD profiles, then tap Confirm.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/material-confirm.png" data-title="Confirm material" data-caption="Review the selected brand, material, and color. Switch on Already in the nozzle only if you have just loaded this material. Tap Confirm to save or Cancel to keep the previous profile.">
    <div class="deneb-bezel">
      <img src="/images/screens/material-confirm.png" width="320" height="240" alt="Material confirmation showing Ultimaker, PLA and Blue, with the Already in the nozzle switch off" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Confirm material</h3>
    <p>Review the selected brand, material, and color. Switch on Already in the nozzle only if you have just loaded this material. Tap Confirm to save or Cancel to keep the previous profile.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/maintenance.png" data-title="Maintenance" data-caption="Shortcuts to Temperature, Update Firmware, Move Build Plate, Level Build Plate, and Diagnostics.">
    <div class="deneb-bezel">
      <img src="/images/screens/maintenance.png" width="320" height="240" alt="Maintenance screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Maintenance</h3>
    <p>Shortcuts to Temperature, Update Firmware, Move Build Plate, Level Build Plate, and Diagnostics.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/temperature.png" data-title="Temperature" data-caption="Drag nozzle and bed sliders, apply targets, or cool down both heaters. Unused heaters turn off after 30 minutes.">
    <div class="deneb-bezel">
      <img src="/images/screens/temperature.png" width="320" height="240" alt="Temperature screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Temperature</h3>
    <p>Drag nozzle and bed sliders, apply targets, or cool down both heaters. Unused heaters turn off after 30 minutes.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/heaters-off.png" data-title="Heaters turned off" data-caption="Shown when the printer turned off heaters that were on for 30 minutes without use. Informational only: Dismiss never heats or moves the printer.">
    <div class="deneb-bezel">
      <img src="/images/screens/heaters-off.png" width="320" height="240" alt="Heaters turned off notice" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Heaters turned off</h3>
    <p>Shown when the printer turned off heaters that were on for 30 minutes without use. Informational only: Dismiss never heats or moves the printer.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/update-firmware.png" data-title="Update Firmware" data-caption="Scan a FAT USB drive for firmware files. Writing flash is disabled on all current test images.">
    <div class="deneb-bezel">
      <img src="/images/screens/update-firmware.png" width="320" height="240" alt="Update Firmware screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Update Firmware</h3>
    <p>Scan a FAT USB drive for firmware files. Writing flash is disabled on all current test images.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/update-scan.png" data-title="USB scan results" data-caption="Classifies firmware files by content and signature, refusing old .deneb packages and warning before stock firmware.">
    <div class="deneb-bezel">
      <img src="/images/screens/update-scan.png" width="320" height="240" alt="Update screen refusing an old package and warning that UltiMaker firmware would replace Deneb" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>USB scan results</h3>
    <p>Classifies firmware files by content and signature, refusing old <code>.deneb</code> packages and warning before stock firmware.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/manual-control.png" data-title="Manual Control" data-caption="Pick a step size, jog X/Y, home XY or Z, and move the build plate up or down. After power-on, a print, leveling or an error, the first move homes its axis first, and X or Y also lowers the plate. No move goes past the end of its axis.">
    <div class="deneb-bezel">
      <img src="/images/screens/manual-control.png" width="320" height="240" alt="Manual Control screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Manual Control</h3>
    <p>Pick a step size, jog X/Y, home XY or Z, and move the build plate up or down. After power-on, a print, leveling or an error, the first move homes its axis first, and X or Y also lowers the plate. No move goes past the end of its axis.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/jog-plate.png" data-title="Movement on hold" data-caption="Blocks jogging and homing while a finished print still needs removal confirmation on Home.">
    <div class="deneb-bezel">
      <img src="/images/screens/jog-plate.png" width="320" height="240" alt="Manual Control with the reminder to clear the plate" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Movement on hold</h3>
    <p>Blocks jogging and homing while a finished print still needs removal confirmation on Home.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/level-build-plate.png" data-title="Level Build Plate" data-caption="Guided leveling with the calibration card. Step 1 homes the printer and moves the nozzle to the back wheel. Cancel or Back ends the wizard; an idle step times out after 10 minutes.">
    <div class="deneb-bezel">
      <img src="/images/screens/level-build-plate.png" width="320" height="240" alt="Level Build Plate screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Level Build Plate</h3>
    <p>Guided leveling with the calibration card. Step 1 homes the printer and moves the nozzle to the back wheel. Cancel or Back ends the wizard; an idle step times out after 10 minutes.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/level-wheel.png" data-title="Leveling at a wheel" data-caption="At each stop the page names the wheel to turn. Turn it until the card drags slightly, take out the card, then tap the next step.">
    <div class="deneb-bezel">
      <img src="/images/screens/level-wheel.png" width="320" height="240" alt="Level Build Plate asking for the front right wheel" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Leveling at a wheel</h3>
    <p>At each stop the page names the wheel to turn. Turn it until the card drags slightly, take out the card, then tap the next step.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/level-plate.png" data-title="Leveling on hold" data-caption="Clear the build plate and confirm on Home before starting Step 1.">
    <div class="deneb-bezel">
      <img src="/images/screens/level-plate.png" width="320" height="240" alt="Level Build Plate prompting the operator to return to Home" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Leveling on hold</h3>
    <p>Clear the build plate and confirm on Home before starting Step 1.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/diagnostics.png" data-title="Diagnostics" data-caption="View controller health, save versions, status, the last fault and recent print service events to USB, or open LAN requests.">
    <div class="deneb-bezel">
      <img src="/images/screens/diagnostics.png" width="320" height="240" alt="Diagnostics scrolled down to the LAN requests button below Save summary to USB">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Diagnostics</h3>
    <p>View controller health, save a summary to USB, or open <strong>LAN requests</strong>. The file holds the versions, the current status, the last fault and up to 50 recent print service events. It leaves out file names, network details and passwords.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/lan-history.png" data-title="LAN requests" data-caption="Shows up to five recent network control attempts, newest first. Routed means the API received it—check Status to see what happened.">
    <div class="deneb-bezel">
      <img src="/images/screens/lan-history.png" width="320" height="240" alt="Five sample LAN requests showing age, API group, method and Routed or Denied">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>LAN requests</h3>
    <p>Shows up to five recent network control attempts, newest first. <strong>Routed</strong> does not confirm the printer acted.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/settings.png" data-title="Settings" data-caption="Language, Nozzle Size, Network, Access and storage, and Digital Factory. Scroll down for sound and safety options.">
    <div class="deneb-bezel">
      <img src="/images/screens/settings.png" width="320" height="240" alt="Settings screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Settings</h3>
    <p>Language, Nozzle Size, Network, Access and storage, and Digital Factory. Scroll down for sound and safety options.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/settings-sound.png" data-title="More settings" data-caption="Scroll down in Settings for Touch sounds, Startup melody, G-code warnings, Factory Reset, and About Deneb.">
    <div class="deneb-bezel">
      <img src="/images/screens/settings-sound.png" width="320" height="240" alt="Lower Settings menu with Touch sounds, Startup melody, G-code warnings, Factory Reset and About Deneb" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>More settings</h3>
    <p>Scroll down in Settings for Touch sounds, Startup melody, G-code warnings, Factory Reset, and About Deneb.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/touch-sounds.png" data-title="Touch sounds" data-caption="Enable or disable brief feedback tones for taps, swipes, and sliders. The check mark shows the saved state.">
    <div class="deneb-bezel">
      <img src="/images/screens/touch-sounds.png" width="320" height="240" alt="Touch sounds set to off with a check mark" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Touch sounds</h3>
    <p>Enable or disable brief feedback tones for taps, swipes, and sliders. The check mark shows the saved state.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/access-storage.png" data-title="Access and storage" data-caption="Switch SSH or the Web UI on/off, create a pairing code for Web setup, and check microSD status. Scroll down for storage layout and reformat controls.">
    <div class="deneb-bezel">
      <img src="/images/screens/access-storage.png" width="320" height="240" alt="SSH off, Web UI on and a Web UI pairing code button" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Access and storage</h3>
    <p>Switch SSH or the Web UI on/off, create a pairing code for Web setup, and check microSD status. Scroll down for storage layout and reformat controls.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/web-pairing-code.png" data-title="Web UI pairing code" data-caption="A one-use code for Web setup, valid for five minutes. It leaves the screen when it is used, when time runs out, or when you go back. Tap New code to replace it.">
    <div class="deneb-bezel">
      <img src="/images/screens/web-pairing-code.png" width="320" height="240" alt="A made-up 16-digit code in four groups, valid for 4 minutes 52 seconds, above a New code button" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Web UI pairing code</h3>
    <p>A one-use code for Web setup, valid for five minutes. It leaves the screen when it is used, when time runs out, or when you go back. Tap New code to replace it.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/setup-welcome.png" data-title="Welcome to Deneb" data-caption="First-run setup step 1: pick a language or tap Next to check the microSD card.">
    <div class="deneb-bezel">
      <img src="/images/screens/setup-welcome.png" width="320" height="240" alt="First setup step with Language and Next buttons" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Welcome to Deneb</h3>
    <p>First-run setup step 1: pick a language or tap Next to check the microSD card.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/setup-ready.png" data-title="Print storage ready" data-caption="First-run setup step 2: confirms the microSD card is ready for prints and uploads. Tap Next to review network access.">
    <div class="deneb-bezel">
      <img src="/images/screens/setup-ready.png" width="320" height="240" alt="Second setup step confirming that the microSD card is ready" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Print storage ready</h3>
    <p>First-run setup step 2: confirms the microSD card is ready for prints and uploads. Tap Next to review network access.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/setup-network.png" data-title="Use a trusted network" data-caption="Anyone on the local network can send print jobs. If the Web UI uses Open Access, they can also enable SSH. Change the default root password (deneb). Tap Finish to save setup.">
    <div class="deneb-bezel">
      <img src="/images/screens/setup-network.png" width="320" height="240" alt="Third of three setup steps, Use a trusted network, showing the network warning above the Back and Finish buttons" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Use a trusted network</h3>
    <p>Anyone on the local network can send print jobs. If the Web UI uses Open Access, they can also enable SSH. Change the default root password (deneb). Tap Finish to save setup.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/setup-unsaved.png" data-title="Setup could not be saved" data-caption="Tap Try again to save setup, or Continue once to open Status for this session.">
    <div class="deneb-bezel">
      <img src="/images/screens/setup-unsaved.png" width="320" height="240" alt="Setup save warning with Continue once and Try again buttons" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Setup could not be saved</h3>
    <p>Tap Try again to save setup, or Continue once to open Status for this session.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/setup-card.png" data-title="First microSD card" data-caption="On experimental formatter builds, checks a completely blank first card before preparing it automatically.">
    <div class="deneb-bezel">
      <img src="/images/screens/setup-card.png" width="320" height="240" alt="Setup checking the first card for automatic preparation" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>First microSD card</h3>
    <p>On experimental formatter builds, checks a completely blank first card before preparing it automatically.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/replace-card.png" data-title="Replacement microSD card" data-caption="When a different card is inserted, choose Use as is to keep compatible files or Reformat microSD to open the format warning.">
    <div class="deneb-bezel">
      <img src="/images/screens/replace-card.png" width="320" height="240" alt="Setup offering Reformat microSD and Use as is for a changed card" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Replacement microSD card</h3>
    <p>When a different card is inserted, choose Use as is to keep compatible files or Reformat microSD to open the format warning.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/format-card.png" data-title="Review the card layout" data-caption="Shows the 1 GiB log + remaining data split. Erase and format wipes the entire card; Cancel leaves it untouched.">
    <div class="deneb-bezel">
      <img src="/images/screens/format-card.png" width="320" height="240" alt="Reformat warning with a sample split between data and logs and a red Erase and format button" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Review the card layout</h3>
    <p>Shows the 1 GiB log + remaining data split. Erase and format wipes the entire card; Cancel leaves it untouched.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/language.png" data-title="Language" data-caption="English, Dutch, German, French, Simplified Chinese, Pirate English, or L33T English.">
    <div class="deneb-bezel">
      <img src="/images/screens/language.png" width="320" height="240" alt="Language screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Language</h3>
    <p>English, Dutch, German, French, Simplified Chinese, Pirate English, or L33T English.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/nozzle-size.png" data-title="Nozzle Size" data-caption="Select the installed nozzle diameter and confirm to save.">
    <div class="deneb-bezel">
      <img src="/images/screens/nozzle-size.png" width="320" height="240" alt="Nozzle Size screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Nozzle Size</h3>
    <p>Select the installed nozzle diameter and confirm to save.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/nozzle-confirm.png" data-title="Confirm nozzle size" data-caption="Verify the diameter against the physical nozzle before tapping Confirm.">
    <div class="deneb-bezel">
      <img src="/images/screens/nozzle-confirm.png" width="320" height="240" alt="Confirmation of a change to a 0.6 mm nozzle" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Confirm nozzle size</h3>
    <p>Verify the diameter against the physical nozzle before tapping Confirm.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/network.png" data-title="Network" data-caption="Set up Wi-Fi, import wifi.txt/eth.txt from USB, reset Ethernet to DHCP, forget Wi-Fi, or view the Web UI certificate SHA-256 fingerprint.">
    <div class="deneb-bezel">
      <img src="/images/screens/network.png" width="320" height="240" alt="Network screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Network</h3>
    <p>Set up Wi-Fi, import <code>wifi.txt</code>/<code>eth.txt</code> from USB, forget Wi-Fi, or view the Web UI certificate SHA-256 fingerprint.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/wifi-keyboard.png" data-title="Wi-Fi password" data-caption="Enter your network password on the masked keyboard and tap the check mark to review.">
    <div class="deneb-bezel">
      <img src="/images/screens/wifi-keyboard.png" width="320" height="240" alt="On-screen password keyboard with masked characters, a cancel button and a check mark" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Wi-Fi password</h3>
    <p>Enter your network password on the masked keyboard and tap the check mark to review.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/wifi-save.png" data-title="Save Wi-Fi" data-caption="Verify the SSID and choose Save WPA2 or Save WPA3 to replace the saved network.">
    <div class="deneb-bezel">
      <img src="/images/screens/wifi-save.png" width="320" height="240" alt="Sample network Studio Wi-Fi with separate Save WPA2 and Save WPA3 buttons" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Save Wi-Fi</h3>
    <p>Verify the SSID and choose Save WPA2 or Save WPA3 to replace the saved network.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/wifi-forget.png" data-title="Forget Wi-Fi" data-caption="Turns Wi-Fi off and removes the saved SSID and password. Use the Wi-Fi switch instead to keep them.">
    <div class="deneb-bezel">
      <img src="/images/screens/wifi-forget.png" width="320" height="240" alt="Confirmation before deleting Studio Wi-Fi from the printer" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Forget Wi-Fi</h3>
    <p>Turns Wi-Fi off and removes the saved SSID and password. Use the Wi-Fi switch instead to keep them.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/digital-factory.png" data-title="Digital Factory" data-caption="Pair with an UltiMaker account using an on-screen PIN, retry an existing pairing, or disconnect.">
    <div class="deneb-bezel">
      <img src="/images/screens/digital-factory.png" width="320" height="240" alt="Digital Factory screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Digital Factory</h3>
    <p>Pair with an UltiMaker account using an on-screen PIN, retry an existing pairing, or disconnect.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/digital-factory-pin.png" data-title="Pair Digital Factory" data-caption="Enter your printer's PIN in Digital Factory (example code shown is fictitious).">
    <div class="deneb-bezel">
      <img src="/images/screens/digital-factory-pin.png" width="320" height="240" alt="Digital Factory showing an example pairing PIN" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Pair Digital Factory</h3>
    <p>Enter your printer's PIN in Digital Factory (example code shown is fictitious).</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/digital-factory-timeout.png" data-title="Unconfirmed request" data-caption="Check your network and latest status before retrying—a late reply can still update the connection.">
    <div class="deneb-bezel">
      <img src="/images/screens/digital-factory-timeout.png" width="320" height="240" alt="Digital Factory with Request unconfirmed and Retry connection" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Unconfirmed request</h3>
    <p>Check your network and latest status before retrying—a late reply can still update the connection.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/digital-factory-retry.png" data-title="Retry connection" data-caption="Requests a fresh cloud connection while keeping the saved pairing.">
    <div class="deneb-bezel">
      <img src="/images/screens/digital-factory-retry.png" width="320" height="240" alt="Digital Factory reconnecting with Retry connection and Disconnect controls" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Retry connection</h3>
    <p>Requests a fresh cloud connection while keeping the saved pairing.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/digital-factory-no-link.png" data-title="Connector stopped" data-caption="Home shows No live link even if the last report says Connected. Retry connection keeps the saved pairing without disrupting a recovered link.">
    <div class="deneb-bezel">
      <img src="/images/screens/digital-factory-no-link.png" width="320" height="240" alt="Digital Factory with Connected as the last report and Retry connection available" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Connector stopped</h3>
    <p>Home shows No live link even if the last report says Connected. Retry connection keeps the saved pairing without disrupting a recovered link.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/digital-factory-disconnect.png" data-title="Disconnect Digital Factory" data-caption="Confirm Disconnect to remove the cloud pairing, or Cancel to keep it.">
    <div class="deneb-bezel">
      <img src="/images/screens/digital-factory-disconnect.png" width="320" height="240" alt="End cloud pairing confirmation with Disconnect and Cancel buttons" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Disconnect Digital Factory</h3>
    <p>Confirm Disconnect to remove the cloud pairing, or Cancel to keep it.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/frame-lighting.png" data-title="Frame Lighting" data-caption="When the printer starts, the light is on at full brightness unless another setting is saved here. Drag to set brightness and tap On or Off. Neither button highlights if a save is unconfirmed.">
    <div class="deneb-bezel">
      <img src="/images/screens/frame-lighting.png" width="320" height="240" alt="Frame Lighting screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Frame Lighting</h3>
    <p>When the printer starts, the light is on at full brightness unless another setting is saved here. Drag to set brightness and tap On or Off. Neither button highlights if a save is unconfirmed.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/factory-reset.png" data-title="Factory Reset" data-caption="Lists what a reset erases. Erase and reset is disabled in all current images.">
    <div class="deneb-bezel">
      <img src="/images/screens/factory-reset.png" width="320" height="240" alt="Factory Reset screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Factory Reset</h3>
    <p>Lists what a reset erases. Erase and reset is disabled in all current images.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/about.png" data-title="About Deneb" data-caption="Shows the Deneb build version, OpenWrt release, and Linux kernel version. Test builds start with 0.0.0-test+. The license files are on the About page of the Web UI.">
    <div class="deneb-bezel">
      <img src="/images/screens/about.png" width="320" height="240" alt="About Deneb screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>About Deneb</h3>
    <p>Shows the Deneb build version, OpenWrt release, and Linux kernel version. Test builds start with <code>0.0.0-test+</code>. The license files are on the <a href="/docs/web-ui/#about">About page of the Web UI</a>.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/printer-id.png" data-title="Printer ID" data-caption="Swipe up in About Deneb to view the printer UUID and matching QR code.">
    <div class="deneb-bezel">
      <img src="/images/screens/printer-id.png" width="320" height="240" alt="Example printer UUID and its matching QR code on the About Deneb screen" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Printer ID</h3>
    <p>Swipe up in About Deneb to view the printer UUID and matching QR code. It is the same ID the printer has with UltiMaker firmware.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/error.png" data-title="Error" data-caption="A new fault opens this screen once, with a suggested check and the controller report (including UltiMaker ER codes). OK closes the screen without clearing the fault. Tap the fault on Status to open it again.">
    <div class="deneb-bezel">
      <img src="/images/screens/error.png" width="320" height="240" alt="Error screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Error</h3>
    <p>A new fault opens this screen once, with a suggested check and controller report (including ER codes). OK closes the screen without clearing the fault. Tap the fault on Status to open it again.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/firmware-updated.png" data-title="Firmware updated" data-caption="Shown once on the first start of a new Deneb version, naming the previous version.">
    <div class="deneb-bezel">
      <img src="/images/screens/firmware-updated.png" width="320" height="240" alt="Firmware updated notice">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Firmware updated</h3>
    <p>Shown once on the first start of a new Deneb version, naming the previous version.</p>
  </div>
</article>
</div>

<p class="deneb-empty-state" data-screen-empty hidden>No examples match that filter. Try clearing the search box or switching to All.</p>

## Common tasks

### Printing from USB and saved jobs

- **Browse USB folders:** insert a FAT32 drive and open **Print from USB**. Deneb mounts the first partition read-only and shows 32 entries per page; tap the up-arrow row to go up one folder. Files and folders that the drive marks hidden, such as the `System Volume Information` folder from Windows, are not listed. If a scan times out or shows **USB scan incomplete**, tap Refresh or replug the drive.
- **Review before starting:** tap **Review print** to check the embedded PNG thumbnail (if present), estimated duration, and required material and nozzle (`?` means the file omitted that field). If material or nozzle differs from what is configured, **Start Print** opens **Print conflict** so you can confirm or cancel. If the material differs, you can also tap **Change Material** there. When you leave the Material pages, the review comes back and shows what is loaded now. **Start Print**, **Save G-code** and **Continue Anyway** stay grey for the first second of their page, so that a double tap cannot start a print. When the print starts, **Status** opens. The loaded material is **Unknown** after **Unload**, and while nobody has confirmed the selected one: load it and tap **Done**, or switch on [Already in the nozzle](/images/screens/material-confirm.png) in **Set Material**. **Continue Anyway** also settles this when the file needs the selected material, so choose it only if that material is loaded.
- **Change the material while a job waits:** when a job from Cura, the Web UI or Digital Factory waits because of the material, tap **Change Material** on [Print conflict](/images/screens/print-conflict.png). The job stays in the queue while you [select and load the material](#materials-and-temperatures). When you leave the Material pages, the question comes back and shows what is loaded now. The job starts only when you tap **Continue Anyway** there, or continue it from another client, such as the Web UI or Cura (**Override**). The page on the touchscreen then closes by itself.
- **Save to microSD (or extract UFP):** plain G-code can print directly from USB. The printer reads the file until the print ends, so leave the drive in: when it needs a part of the file and the drive is gone, it stops the print, turns the heaters off and shows why. Then clear the plate as after **Stop**. Tap **Save G-code** to copy G-code or extract a `.ufp` archive into **Saved jobs** on the microSD card without overwriting existing files—once the review shows `deneb-uploads/`, you can remove the USB drive. Deneb refuses a file when the size in its header is incomplete, unreadable, or outside 223 × 220 × 205 mm. [Travel moves count toward that size](/docs/cura/#4-verify-the-connection).
- **If the microSD card comes out:** leave the card in while the printer is on. A print directly from a USB drive goes on without it. A print of a file on the card, such as an upload or a saved job, goes on with the part it has already read. When it needs the next part, it stops, turns the heaters off and shows why. Then clear the plate as after **Stop**. Once no print is running, put the card back and open **Print from USB**, or tap the refresh button if the page is already open: Deneb finds the card and its files again. Until then it refuses uploads. If it is a different card, Deneb [asks first](/images/screens/replace-card.png).
- **Delete a saved job:** in **Saved jobs**, select the job and tap **Review print**, then [Delete](/images/screens/saved-job-review.png). [The next page names the job](/images/screens/saved-job-delete.png); tap **Delete** there to remove it from the microSD card for good. Deneb keeps the job and says why if the printer is busy, a file is being uploaded, or the file or card changed after the list was loaded. If the result is [unconfirmed](/images/screens/saved-job-unconfirmed.png), the job may be back after a restart, so check **Saved jobs** again. Files on a USB drive are never deleted.
- **Pause, Resume, and Stop:** use the buttons on **Status**. It shows whether each command was accepted, **Failed**, or **Unconfirmed** (check the printer before retrying; Deneb never retries automatically). Remaining time stays visible even [while paused](/images/screens/paused.png). **Pause** is grey while **Resume** heats the nozzle, and until the file has set a nozzle temperature. If the nozzle target was off when paused, **Resume** stays disabled—use **Stop**. **Stop** [asks first](/images/screens/stop-print.png), because a stopped print cannot be continued: tap **Stop** again to end it or **No, go back** to leave it as it is. It does not ask during a controller fault, when only a heater is on, or when you repeat a Stop that was not carried out.
- **What a pause does:** the printer finishes the moves it already has, pulls the filament back, lifts the nozzle up to 10 mm above the print, parks it at the front left, and turns it off. The plate stays warm. The nozzle waits above the highest printed point. If the print or its brim reaches the front left corner, look for a drip there before you tap **Resume**. **Resume** heats the nozzle there, pushes the filament forward again, and returns to the same point before the print continues. The nozzle stays where it is instead if you pause while the print is preparing or waiting for a heater, if the print has come within 3 mm of the top, or if the file has set a flow below 50% or contains a command that leaves the position uncertain. After such a flow it stays in place for the rest of the print. Keep your hands away: the head moves after both buttons. **Stop** leaves the head where it is and the filament pulled back, so the start of the next print can come out thin.
- **Change the filament while paused:** use this when the spool runs out. Tap **Material** on **Status**.
  1. If the new filament is another material, select it under **Set Material** first.
  2. Open **Load / Change Material** and tap **Set**. The page suggests a temperature that also melts the filament of the print, and does not accept a lower one. The plate moves down, then the head moves to the front center without homing. Keep your hands clear until it stops.
  3. Tap **Unload** if there is still filament in the feeder, then **Load**, and **Done** when clean filament comes out, as in [Change the filament](#materials-and-temperatures). The nozzle switches off. Remove the filament that hangs from it. If the page then names a material, tap **Done** again if that is what came out.
  4. Go back to **Status** and tap **Resume**. The print continues at its own temperature. After a change at a higher temperature the first lines can still print hotter, because **Resume** does not wait for the nozzle to cool down. If nobody has confirmed the new filament yet, **Resume** opens that question first. Answer it, go back and tap **Resume** again.
- **While you change the filament:** the print stays paused and the plate warm. **Stop** on the material page and going back only end the change and switch the nozzle off. After an unload, **Resume** stays disabled and Status says **Load material first**. The nozzle also goes off after 30 minutes without use; tap **Set** to go on. **Move Material** does not work in a pause. If Pause did not park the nozzle, the page says so and the filament cannot be changed.
- **Faults:** a new controller fault opens the [Error](/images/screens/error.png) screen whatever page is open. It waits while setup, factory reset, or a firmware installation is on the screen, or while you type Wi-Fi details. After **OK** it stays closed until the fault clears or a different one is reported. Tap **Error - tap for details** on **Status** to read it again. If it says that the controller has stopped itself, switch the printer off and on at its power switch. When only the software restarts, for example after an update, the controller stays stopped. If **Storage fault** appears before a print starts, wait until the printer is idle. Check that the USB drive or microSD card with the file is in place and that the file is still there, then start the job again. A file sent from Cura or the browser is on the microSD card, under **Print from USB → Saved jobs**.
- **Slow heating:** a print waits up to 30 minutes for the plate and up to 3 minutes for the nozzle, or 10 minutes after **Resume**. Time in Pause does not count. A heater that takes longer ends the print like **Stop**, and the **Error** screen names it. Confirm the clear build plate to start again.
- **File refusals and G-code warnings:** a refused job opens [File refused](/images/screens/file-refused.png) in the same way. Note the reason/line, and tap **Acknowledge** ([waiting](/images/screens/file-refused-waiting.png), [failed](/images/screens/file-refused-failed.png), [unconfirmed](/images/screens/file-refused-unconfirmed.png)). During a print, an amber **G-code** button opens [unreviewed-command warnings](/images/screens/job-warning.png) without pausing.
- **Cloud transfers:** while idle, the title bar on Home, Status, and Digital Factory can briefly show [Receiving print](/images/screens/cloud-receiving-status.png), [Transfer failed](/images/screens/cloud-transfer-failed.png), or [Unconfirmed. Check Jobs](/images/screens/cloud-transfer-unconfirmed.png) (check the printer and [Web UI Jobs](/docs/web-ui/) before resending).

### Materials and temperatures

- **Set Material:** open **Material → Set Material** to browse the generic and UltiMaker materials for this printer and up to 512 profiles from the microSD card alphabetically by brand, type, and color, then tap **Confirm**. When Cura first connects, it adds its other materials for 2.85 mm filament to a writable card. Leave **Already in the nozzle** off, unless clean filament of this material already came out of it.
- **Import from USB:** tap **Import Material** at the bottom of Set Material to import from a FAT USB drive (close **Print from USB** first). It reads `.fdm_material`, `.xml`, and `.material` files, such as a material of your own that you exported in Cura. It also takes the materials out of `.ufp` print jobs and out of the `.umm` archive that Cura saves for UltiMaker S series printers. The page then shows how many it saved. Profiles for 1.75 mm filament are skipped, because this printer uses 2.85 mm. So are materials in these jobs and archives that are already built in. A material that you duplicated in Cura counts as its original until you click **Unlink Material** there.
- **Change the filament:** open **Material → Load / Change Material**.
  1. If the new filament is another material, select it under **Material → Set Material** first. The printer needs to know both materials to suggest the right temperature.
  2. Check the temperature and tap **Set**. The printer homes, moves the head to the front and then heats the nozzle, so keep your hands clear.
  3. Tap **Unload** and read the steps, then tap **Unload** again. When the feeder stops, open its lever and pull the rest of the filament out by hand. Skip this step if the feeder is empty.
  4. Tap **Load** and [follow the steps](/images/screens/load-steps.png): open the feeder lever, push the new filament in until it reaches the nozzle, close the lever. Then tap **Load** again. **Done** stays grey until the feeder moves.
  5. Tap **Done** when clean filament comes out of the nozzle. The feeder pulls the filament back 2 mm and the nozzle switches off.
  6. If you did not select another material before, the page now names the selected one. Tap **Done** again if that is what came out. If not, see **Material selected after the load** below.
- **Until you confirm the load:** from the first tap on **Unload** or **Load** on, a file that names its material asks before it starts, also if you then go **Back**. A file without a material does not, so check such a file yourself. If the page says **Save failed** or **Save unconfirmed**, the printer could not note the change and does not show the steps: tap the button again.
- **Load without a tap on Done:** the load ends after three minutes in the same way. If clean filament came out, tap **Done** now. If not, heat and load again.
- **Suggested temperature:** each built-in or imported material suggests its own nozzle temperature, within the 170 to 260 °C of this page. A profile without a temperature starts at 210 °C, and the page says **Print temperature unknown** when the old or the new material is one of those. Then set the temperature of the hotter of the two yourself. Profiles saved by an older Deneb have no temperature until you import them again. After you select another material, the page suggests the higher value of the old and the new one, because the old filament in the nozzle has to melt too. If you select several materials in turn, the hottest one counts. This ends when you confirm a load with **Done**, never by itself after some time. You can change the value with the slider.
- **Material selected after the load:** if you loaded another material than the selected one, select it in **Set Material** and switch on [Already in the nozzle](/images/screens/material-confirm.png) before you tap **Confirm**. Without the switch the printer still counts the previous material as in the nozzle, and asks before the next print. The switch also helps after a selection by mistake: select the material that is loaded again, with the switch on.
- **Plate first:** while a finished or stopped print waits for **Print removed**, these pages heat and move nothing and open that question instead.
- **Move Material:** heats in the same way, then **Feed 1 mm** and **Retract 1 mm** make small adjustments.
- **When the buttons work:** they need a target and a nozzle temperature of at least 170 °C, and work from 2 °C below to 25 °C above the target; while the nozzle is hotter than that, the page says **Cooling**. The load speed fits the set **Nozzle Size**. **Stop** drops the moves that wait and switches the heater off. The movement that already runs can still finish, so keep your hands clear until everything has stopped.
- **Temperature:** the page opens with the targets that are set now. **Set** and **Cooldown** also work while a heater is on. They are grey during a print or pause, during an **Error**, and while the printer moves an axis or material.
- While [**Cooldown…**](/images/screens/temperature-pending.png) is running, the sliders keep your choices and the buttons are disabled. **Status** can already show zero targets while the commands are still queued. Wait for Cooldown to finish and watch the measured temperatures fall.
- If a change fails, look beside **Nozzle**, **Bed** or **Cooldown**. **Failed** means the request was refused, could not be sent or did not finish successfully. [**Unconfirmed**](/images/screens/temperature-unconfirmed.png) means Deneb could not verify the outcome. Check the live readings and any error on **Status**. Zero targets alone cannot confirm Cooldown. Deneb never retries the request automatically.
- **Heaters turn off by themselves:** a nozzle or bed that you heated by hand goes off after 30 minutes without use, and a notice says so. If the printer does not confirm that they are off, you get an error instead: switch it off. Each **Set** starts the 30 minutes again, also with the same value. So does feeding, loading or unloading material. If the nozzle goes off while you change the filament, tap **Set** on that page again: the old filament still counts as in the nozzle. The same limit covers heat that was set in the Web UI or over the API. A print, also a paused one, keeps its heat. Only the nozzle goes off if you leave a [change in a pause](#printing-from-usb-and-saved-jobs) unfinished.
- **Temperature readings:** `--` means a sensor has not reported; **Offline** hides readings if updates stop for 5 seconds. During an **Error** the readings stay live, so you can watch the nozzle and bed cool down. They change to `--` if the controller does not answer for 5 seconds. If they are still `--` after a minute, switch the printer off, because a heater can still be on. The controller's own cut-off, after five minutes without a command, works only while the nozzle or bed is above 50 °C. The default RAM test stops reading instead and shows **Last reported temperatures**.

### Leveling the build plate

Level the plate when the first layer does not stick evenly or the nozzle scrapes. You need the calibration card that came with the printer. Let the nozzle cool down, clean it, and take everything off the plate.

1. Open **Maintenance → Level Build Plate** and tap **Level Step 1**. The printer homes, then stops the nozzle 0.1 mm above the plate at the back wheel.
2. Slide the card between nozzle and plate and [turn the wheel named on the screen](/images/screens/level-wheel.png) until you feel a slight drag. Then take out the card and keep your hands clear: the next tap moves the plate and the head.
3. Tap **Level Step 2** for the front right wheel and **Level Step 3** for the front left wheel, and do the same there.
4. Tap **Level Step 4** to check the back wheel once more, because turning the front wheels moves the back too.
5. Tap **Finish Leveling**. The plate and head go home and the motors switch off.

**Cancel** ends the wizard. A move that has started still runs to its end, and the nozzle can then stand 0.1 mm above the plate. Do not push the head by hand there: start again with **Level Step 1**, or tap **Z Home** in **Manual Control** to lower the plate. A step left alone for 10 minutes ends the wizard as well. Starting again always homes first.

### Settings, sound, and network

- **Network:** enter Wi-Fi directly under **Settings → Network → Set up Wi-Fi** ([Wi-Fi setup](/docs/wifi-setup/#set-up-wi-fi-on-the-touchscreen)), or import `wifi.txt` / [eth.txt](/docs/ethernet-setup/) from USB. If time sync fails to restart ([Wi-Fi](/images/screens/wifi-time-sync.png) / [Ethernet](/images/screens/ethernet-time-sync.png)), your network settings are already saved—restart when idle.
- **Sounds:** **Touch sounds** and **Startup melody** ([on](/images/screens/startup-melody-on.png) / [off](/images/screens/startup-melody-off.png)) start off after install or factory reset. With both enabled, the four-note melody plays once on normal startup if the first printer status the panel sees is idle within five seconds of starting to check (if it sees busy first, it stays silent even if idle moments later; it also stays silent during setup and touchscreen restarts).
- **G-code warnings:** under **Settings → G-code warnings**, pick [Warn](/images/screens/gcode-warnings-warn.png) (default) or [Reject job](/images/screens/gcode-warnings-reject.png) for commands outside the reviewed set. Blocked commands are always refused.
- **Access, storage, and updates:** **Settings → Access and storage** toggles SSH and the Web UI, creates the [pairing code for Web setup](/docs/web-ui/#open-the-web-ui) (**Web UI pairing code**, available while the Web UI is on), and manages microSD status. **Reformat microSD** erases the entire card on experimental formatter builds (standard test images report formatting unavailable; experimental builds can also auto-prepare a completely blank first card). Optional developer builds include **Check for update** ([details](/docs/network-security/#checking-for-updates)).

### Firmware updates

- **Scan USB:** **Maintenance → Update Firmware → Scan USB** inspects top-level files on a FAT USB drive (up to 128 entries) by content and signature. It flags valid/invalid Deneb signatures, refuses old `.deneb` packages and unsigned OpenWrt images, and warns in red on official UltiMaker 1.5.3 firmware.
- **Install disabled:** writing flash, reinstalling, and downgrading from the touchscreen are disabled on all current images until recovery is proven on hardware. See [Installing Deneb](/docs/quick-start/).

### Notices after a restart or update

- **Check build plate:** after a print or Stop, Deneb blocks new prints, homing, and leveling until nozzle and bed readings drop below 60 °C with both targets off and you clear the plate in person and tap **Print removed**. Deneb records the request when it accepts a job, so it also applies after a restart or power loss in the middle of a print, and a restart or in-place update does not clear it. Those readings cannot measure the temperature of the printed part itself—check that it is cool enough to handle before clearing the plate.
- **Print interrupted:** shown after a restart or power loss mid-print with the last progress that the microSD card finished saving. Deneb saves at every 5% and at least every 5 minutes. A slow card can finish later, so the print can have been further along than the notice says. Deneb turns both heaters off as it starts, removes the job from the queue and never resumes it. Status shows **Preparing** until that is done, and **Print removed** stays disabled. **Stop** adds nothing during that time, and an upload that waits stays in the queue. If the connection to the controller has failed, Deneb cannot turn the heaters off: when **Preparing** stays for more than a minute, or the temperatures do not fall, switch the printer off. The notice itself is only information.
- **Firmware updated:** shown once on the first start of a newer Deneb version, naming the previous version.
- **LAN requests:** tap the **LAN request** badge on Status within 15 seconds, or open **Maintenance → Diagnostics → LAN requests**, to see the five latest remote attempts ([what is recorded](/docs/network-security/#knowing-when-someone-used-it)).
