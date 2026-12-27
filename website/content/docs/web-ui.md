---
title: Browser Web UI
kicker: "02 // Using Deneb"
subtitle: "A lightweight HTTPS dashboard served directly from the printer for live status, job uploads, manual control, and settings on a trusted LAN."
badge: "HTTPS · Trusted LAN"
badgeType: warn
audience: "Full Deneb stack"
artifact: "https://PRINTER_IP/"
weight: 50
---

<div class="deneb-callout deneb-callout-danger">
  <p class="deneb-callout-title">Trusted LAN only</p>
  <p>Keep the printer on a <strong>trusted local network</strong>. The Web UI uses HTTPS with a password or Open Access, while Cura routes stay open on plain HTTP so stock Cura can print. Never expose the printer to the public internet.</p>
</div>

<div class="deneb-mini-grid">
  <div class="deneb-mini-card">
    <h3>Live telemetry</h3>
    <p>Monitor printer state, nozzle and bed temperatures, active job progress, and faults from any browser on your LAN.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>Job uploads &amp; history</h3>
    <p>Upload G-code or <code>.ufp</code> jobs, reprint saved files, save copies from USB, and review print history.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>Print &amp; manual control</h3>
    <p>Pause, resume, cancel, preheat, jog axes, adjust the frame light, and confirm mismatches.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>Settings &amp; diagnostics</h3>
    <p>Configure Wi-Fi, sounds, G-code warnings, language, diagnostics, USB firmware checks, and restarts.</p>
  </div>
</div>

<div class="deneb-arch-flow" aria-label="Browser Web UI request architecture">
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">01 · Client</span>
    <span class="deneb-arch-node-title">LAN Browser</span>
    <span class="deneb-arch-node-desc">Opens <code>https://PRINTER_IP/</code> on your home or workshop network.</span>
  </div>
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">02 · HTTP Front End</span>
    <span class="deneb-arch-node-title">lighttpd</span>
    <span class="deneb-arch-node-desc">Serves the vanilla HTML/CSS/JS UI over HTTPS and proxies API routes.</span>
  </div>
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">03 · REST Backend</span>
    <span class="deneb-arch-node-title">deneb-api</span>
    <span class="deneb-arch-node-desc">Handles auth/Open Access, streaming uploads, and job commands.</span>
  </div>
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">04 · Motion Owner</span>
    <span class="deneb-arch-node-title">deneb-printsvc</span>
    <span class="deneb-arch-node-desc">Single native C backend shared by Web UI, Cura, and USB jobs.</span>
  </div>
</div>

## Open the Web UI

1. Put the printer on Ethernet or Wi-Fi ([Wi-Fi](/docs/wifi-setup/) / [Ethernet](/docs/ethernet-setup/)).
2. Browse to `https://PRINTER_IP/`.
3. Verify the [first browser warning](#the-first-browser-warning) against the fingerprint shown on the touchscreen before typing a password.
4. On the touchscreen, open **Settings → Access and storage → Web UI pairing code**. The code works once and lasts five minutes. **New code** replaces it.
5. Enter the code on the setup page, with or without the spaces, then set a **Web password** or choose **Open Access**. On a printer console, `deneb-api --pair` prints a code too.

<div class="deneb-compare" aria-label="Web UI authentication vs Cura cluster endpoints">
  <div class="deneb-compare-card is-accent">
    <span class="deneb-compare-kicker">Browser UI &amp; UM API v1</span>
    <h3>Password or Open Access</h3>
    <p>Setup is required before heating, moving, uploading prints, or changing settings. Status and print cancellation work before setup. In <strong>Open Access</strong>, anyone on the LAN can control the printer and change Wi-Fi or SSH.</p>
  </div>
  <div class="deneb-compare-card is-warn">
    <span class="deneb-compare-kicker">Cura Cluster API</span>
    <h3>Unauthenticated on LAN</h3>
    <p>Cura does not send Deneb session credentials, so <code>/cluster-api/v1/</code> stays open over plain HTTP on your LAN, including material uploads up to 128 KiB.</p>
  </div>
</div>

> **Development build note:** the standard RAM test leaves the Web UI off, and the interactive RAM preview offers only a read-only HTTPS dashboard (toggled under **Settings → Access and storage**). The dashboard needs the wired RAM preview: the printer takes its time from the network, and without it the switch reports that the clock is not set. Plug in the cable, wait a few seconds after the address appears, then tap the switch again. The regular interactive preview has no network and cannot start the dashboard. Full upload, control, and settings features belong to the installed build and currently have computer tests only.

## The first browser warning

The printer generates a self-signed certificate the first time the Web UI starts (valid for 10 years, named `deneb.local`). Your browser will show a privacy warning because no public authority signs it, even though the traffic is encrypted. If you open the Web UI by IP address, your browser may also warn that the address does not match the name on the certificate.

- **Verify the fingerprint first:** on the touchscreen, open **Settings → Network** and scroll to **Web UI certificate SHA-256** (32 hex pairs in four rows). Confirm it matches your browser's certificate viewer before setting or entering a password. If the card says **Cannot read the certificate**, do not enter a password.
- **HTTP redirects to HTTPS:** opening `http://PRINTER_IP/` redirects to `https://`; passwords and Web actions are refused over plain HTTP.
- **Clock & resets:** the printer will not create a certificate if its clock reads before 2025 (set the clock and restart). In-place updates keep the certificate; a factory reset creates a new one (HSTS is omitted so you can accept the new certificate). If the fingerprint changes unexpectedly, do not sign in.

## Dashboard pages

### Status

- **Live readings:** displays state, nozzle/bed temperatures and targets (responsive side-by-side layout on desktop, stacked on mobile), active material, and estimated total/remaining time. Readings stay live after a controller fault. Dashes (`--`) mean a reading is unavailable. If they stay for a minute during an error, [switch the printer off](/docs/touchscreen/#materials-and-temperatures).
- **Saved print settings:** click **Read settings** to inspect the configured nozzle size and material profile (always check the physical nozzle and spool before printing).
- **Faults and G-code warnings:** **Status** shows a controller fault with its UltiMaker ER code, if it has one, and the same advice as the touchscreen. During an active print, a **G-code warning** banner lists the first unreviewed command and line number without pausing the job ([slicer rules](/docs/slicer-compatibility/)).
- **Connection recovery:** if live updates stop for 5 seconds, Status clears readings and retries automatically. Hiding the browser tab pauses the live stream without affecting the print. If the API stops answering within 2.5 seconds, pages hide behind a connection help link; **Offline** still allows viewing saved history in **Jobs** and requesting Cancel or Cooldown.

### Jobs

- If the browser cannot read pending jobs and print history within 10 seconds, check the printer and choose **Refresh Jobs**. Refreshing never repeats a print command.
- **Upload and print:** streams G-code or `.ufp` files up to **50 MiB** (stalled transfers close after 30 seconds). Shows free microSD space and MiB sent; you can cancel while uploading, before the printer begins checking the completed file. A file that arrived right before **Cancel upload** can still start—check **Jobs** before retrying. If power is lost while the printer saves a file, the unfinished copy is cleared automatically before the next upload. A FAT-formatted card keeps it.
- **Saved files (`Show files`):** lists stored uploads (8 per page). Choose **Inspect** to view declared nozzle, material, estimated time, and build bounds; **Print again** to reprint after clearing the plate; or **Delete** when idle to free space.
- **microSD card problems:** if the card is missing, too small, changed, read-only, or blank, full or not set up, the upload form says which and what to do, and sends no file. **Settings → microSD** shows the same line. The browser cannot accept a changed card: open **Print from USB** on the touchscreen to check it or choose **Use as is**.
- **Browse USB:** browse non-hidden folders on the printer's USB drive and choose **Save to microSD** to copy G-code (or extract `.ufp`) without starting a print or overwriting existing files. Choose **Refresh this folder page** after a save.
- **Pending Jobs & refusals:** if a queued job mismatches the configured material or nozzle, **Pending Jobs** compares the printer settings with the file. The material shows as **Unknown** if it was selected on the touchscreen and nobody has [confirmed that it is loaded](/docs/touchscreen/#materials-and-temperatures). Check the actual fitted nozzle, loaded filament, and build plate before choosing **Continue anyway** (it can start the job immediately, and confirms the selected material if the file needs it), or choose **Cancel Print**. If a file is refused before printing, read the reason and click **Acknowledge file refusal** to clear the message (it never restarts a print). If an accepted upload does not start and Status shows **Storage fault**, do not send the file again: check the microSD card, then choose **Show files** and **Print again**.
- **Print size:** Deneb looks for `PRINT.SIZE` lines, or `PRINT.MIN` and `PRINT.MAX` lines, in the file header, both on upload and with **Save to microSD**. It refuses the file when that size is incomplete, unreadable, or outside 223 × 220 × 205 mm. [Travel moves count toward it](/docs/cura/#4-verify-the-connection). A file without these lines skips the check, also when it has a size in another form, such as `MINX` to `MAXZ`. Make sure yourself that such a print fits.
- **Print history & notices:** lists completed, stopped, error, and **Interrupted** prints newest first (sign in over HTTPS unless in Open Access). A print that ended because the plate or the nozzle did not get hot in time ([limits](/docs/touchscreen/#printing-from-usb-and-saved-jobs)) says which one, and **Stopped: file not readable** means that Deneb could no longer read the file or protect it from changes, for example because the USB drive was pulled out. Interrupted-print and firmware-update notices can be dismissed here; **Dismiss notice** only clears the message and never resumes, heats, or moves the printer.

### Control

- **Heaters & Cooldown:** drag sliders or type whole °C targets and click **Set**. **Cooldown** sets both heaters to 0 °C and reports each reply separately. Heaters that you set by hand turn off after 30 minutes without a new target or a material move, and the touchscreen shows a notice. Each **Set** starts the 30 minutes again, also with the same value. A print, also a paused one, keeps its heat.
- **Manual Control:** pick a **1**, **10**, or **50** mm step, or enter a whole number from 1 to 50, to jog X, Y, or Z. Any other entry stays in the field and blocks these jogs until you correct it or pick a step. Homing and jogging, also of the extruder, stay disabled while a finished print awaits build-plate removal on the touchscreen.
- **First move and axis ends:** After power-on, a print, leveling or an error, the first move homes its axis first, and X or Y also lowers the plate. A move stops at the end of its axis, and a message says so.
- **Extruder jog:** when the bed target is off, the nozzle target and temperature are both at least 170 °C, and the nozzle is between 2 °C below and 25 °C above its target, offers a guarded 1 mm feed or retraction (confirm within 5 seconds; never starts heating). The printer may first home and move the head to the front center, so keep your hands clear until it has stopped.
- **Print actions:** **Pause** ([lifts and parks the nozzle](/docs/touchscreen/#printing-from-usb-and-saved-jobs); disabled while **Resume** heats the nozzle and until the file has set a nozzle temperature), **Resume** (disabled if no valid nozzle target was saved—use **Cancel Print** to end that job; refused during a [filament change at the printer](/docs/touchscreen/#printing-from-usb-and-saved-jobs), until someone there has confirmed what is loaded), and **Cancel Print** (stays available while Pause/Resume is pending). If Pause or Resume is refused or unconfirmed after 10 seconds, check the printer before retrying—the warning stays while live status is unchanged (including across reconnects) and clears when the print state, file, or run changes. After the printer accepts Cancel, Control still shows why **Resume** is disabled but stops asking for **Cancel Print**—follow the Cancel message instead. An accepted cancel confirms the request, not that motion has stopped—check the printer, and if the UI reports the queue was not cleared, check **Jobs** and do not retry. If no cancel reply arrives within 10 seconds, a persistent **Cancel unconfirmed** notice warns you to check the printer immediately.
- **Frame light:** pick a temporary brightness (0–100%) and click **Set**, or click **Off** for 0%. Does not alter the saved startup brightness. **Last target** stays readable during a connected fault while controls are disabled.

### Settings

- **Wi-Fi over Ethernet:** enter SSID and WPA2/WPA3 password after verifying the HTTPS certificate; saving requests a reconnect.
- **Preferences:** set the browser language (English, Dutch, German, French, Simplified Chinese), toggle **Touch sounds**, and toggle **Reject jobs with G-code warnings** (shared with the touchscreen; defaults to off/Warn).
- **Diagnostics & LAN requests:** **Read diagnostics** shows a live snapshot and **Download redacted diagnostics** saves JSON with the versions, the current status, the last fault and up to 50 recent print service events from the microSD card. It leaves out file names, network details and passwords. **LAN requests → Check requests** lists up to five recent remote control attempts (**Denied** or **Routed**; clears on reboot).
- **USB firmware check:** **Scan USB** classifies top-level files on a FAT USB drive (up to 128 entries) by content and signature, flagging invalid signatures, old `.deneb` files, and UltiMaker 1.5.3 stock firmware. Never downloads or installs firmware.
- **Storage & power:** **Reformat microSD** shows a red wipe warning and requires one-time confirmation (refused during prints/uploads; unavailable on standard images without a formatter). **Restart printer** requires idle state with both heaters below 50 °C and confirmation within 15 seconds.
- **Optional update check:** installed developer builds with `--release-check` include **Check for update**, which queries `https://deneb3d.dev/firmware/stable.txt` for display only.

### About

Shows **Motion controller** firmware, machine type, and PCB ID from `M115` (**Partial** if some fields are omitted, **Unknown** if unreported, `--` when unavailable) plus **Target printer**.

**License files and source offer** opens the license texts, copyright notices and source offer that the image carries. You can also open `https://PRINTER_IP/legal/`. Anyone on the network can read them without signing in, while the Web pages are on.

## Cura and plain HTTP

Cura communicates over plain HTTP on port 80 without a password, even when the Web UI is password-protected. Print jobs, job controls, and material uploads from Cura are unencrypted on the LAN; browser requests on port 80 redirect to HTTPS. See [Network security](/docs/network-security/) for the full boundary.

## Limits, safety, and accessibility

- **Build-plate confirmation:** when Status or Jobs asks you to check the build plate, you must confirm removal on the touchscreen—the browser cannot dismiss it.
- **Unconfirmed uploads and retries:** if a connection drops mid-upload or reply, check **Jobs** before retrying. Retry the same file from the **same browser and printer address** without clearing site data—the request key is stored per origin, so switching addresses or clearing site data can start a second print. If **Resolve previous request** appears, verify the printer and plate first, then clear the reminder before starting a new print.
- **History storage warnings:** if Jobs reports history **unavailable**, **blocked** (for example leftover `deneb-print-history.json.corrupt-*` or `.deneb-print-history.json.*.tmp` files after an interrupted repair), **Unconfirmed**, **Pending**, or **dropped**, check and back up the microSD card.
- **Keyboard & screen readers:** press **Tab** on load to reach **Skip to content**, use heading navigation (`H1` page title, `H2` sections), and use **Tab** / **Shift+Tab** across controls. The pages also follow the light, dark and contrast themes of your system.
- **Error messages:** an error stays at the bottom of the window, or right below the content of a short page, until you choose **Dismiss** or use another button or link. Scroll down to reach what is behind it.

## Developer API notes

For LAN integrations on the full interactive build (all writes require HTTPS, auth/Open Access, and `X-Deneb-Request: 1`):

- **Printer telemetry:** `GET /api/v1/printer` and the SSE stream include `nozzle_temp_missing` / `bed_temp_missing` (ignore temperatures when `connected` is `false`), `controller_identity` (`partial` when `machine_type` is empty), and `frame_light_pct` (`-1` when unavailable).
- **Bed and nozzle routes:** the `temperature` object in `GET /api/v1/printer/bed`, `…/extruders`, `…/extruders/0` and `…/hotend`, and the two `…/temperature` routes, contain the same flag when that reading is missing or the connection is lost. Ignore the numbers next to it.
- **Network state:** `GET /api/v1/printer/network` returns `connected` and `enabled` for `ethernet` and `wifi`. `wifi.enabled` is the Wi-Fi switch on the touchscreen, so it can be `true` while `connected` is `false`. `wifi.ssid` is always empty, because anyone on the LAN can read this route. HTTP `503` means the state could not be read, not that the printer is disconnected.
- **Saved profile:** `GET /api/v1/deneb/admin/profile` returns configured nozzle size and material labels.
- **Browser locales:** `GET /api/v1/deneb/locale/{lang}` returns browser labels (`web.*` and `status.heating`); touchscreen catalogs live under [`ui/locales`](https://github.com/jatmn/Deneb/tree/main/ui/locales).
- **Frame light:** `GET`/`PUT /api/v1/printer/led` (`{"brightness":50}`, with `hue`/`saturation` omitted or `0`) and `GET`/`PUT /api/v1/printer/led/brightness` (`50`) accept 0–100%. Returns HTTP `204` on accept, or `503` (`{"outcome":"unknown"}`) if unconfirmed—do not retry automatically.

## Related

- [Network security](/docs/network-security/)
- [Cura plugin setup](/docs/cura/)
- [Slicer compatibility](/docs/slicer-compatibility/)
- [Installing Deneb](/docs/quick-start/)
