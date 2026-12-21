---
title: Browser Web UI
kicker: "02 // Using Deneb"
subtitle: "A lightweight, trusted-LAN browser dashboard served directly from the printer—monitor status, upload jobs, and control prints without stock cloud lock-in."
badge: "MVP · Trusted LAN"
badgeType: warn
audience: "Full Deneb stack"
artifact: "https://PRINTER_IP/"
weight: 50
---

To skip the navigation links, press **Tab** when the dashboard opens.
When **Skip to content** appears, press **Enter** to move focus to the
current page. If the dashboard has hidden that page, focus moves to the
connection help link instead.

The standard RAM test leaves the Web service off. In the separate
interactive RAM preview, **Settings → Access and storage** can switch
on a read-only HTTPS dashboard. The tested preview disabled Ethernet,
so only the printer itself could reach the dashboard. A separate wired
test build requests an address over Ethernet. Check **Settings → Network**
for the address marked **(DHCP)**. Access from another device still
needs verification on the printer.
Anyone who can reach it can read status and version information without
signing in. It starts off again after reboot. There are no uploads,
Cura routes, pairing or printer controls in that preview.

In **About**, **Motion controller** shows the firmware, machine type and
PCB ID from the controller's `M115` reply. **Partial** means some fields
are missing. **Unknown** means no identity has been reported. Unavailable
values appear as `--`. The readings clear when the
connection drops. **Target printer** names the model Deneb was built for.

**Connection recovery has passed computer tests and still needs testing
on the printer.** If the live connection fails or stays silent for five
seconds, the dashboard clears the readings, requests status once and
retries the live connection three seconds later. When you hide the tab,
the dashboard releases its live connection. When you return, it waits
for fresh readings before enabling heating, motion, Pause or Resume.
Hiding the tab does not pause or cancel a print.

If the Web service reports **Offline**, you can still read saved history
in **Jobs**. Heating, motion, Pause and Resume are disabled until fresh
status permits them. If going offline disables or removes the control
with keyboard focus, focus moves to the top of the page. You can still
request Cancel or Cooldown in **Control**. Check the touchscreen to
confirm what the printer is doing.
If the Web service itself fails to return status within 2.5 seconds, the
dashboard hides Status, Jobs and Control and shows connection help.
If keyboard focus was on the hidden page, it moves to the help link.
If you stay on the link, focus returns to the page when the link disappears.

After you confirm **Cancel Print** on **Status** or **Control**, a notice
stays visible even if those pages become unavailable. An accepted request
does not prove that motion has stopped. Check the printer. If the queue
was not cleared, check **Jobs** and do not retry. If the request fails or
no reply arrives within ten seconds, the notice says **Cancel unconfirmed**.
Check the printer immediately. **Dismiss** only hides this notice.

When the printer reports an error, **Status** shows the fault code and
details it received, with guidance for that type of fault. If the
translation is unavailable, the guidance appears in English. The report
disappears if live readings stop. Check the printer before using it again.

The following controls belong to the full interactive development build.
They have computer tests and still need verification on the printer.

During a print, **Status** can show a **G-code warning** below the progress
bar. It names the first command outside the reviewed set, its line, the
reason and how many lines were flagged. The job has already been accepted.
Check the [slicer settings](/docs/slicer-compatibility/) before printing
the file again. A full status message can leave out the warning.

**Use a trusted network.** In Open Access anyone on the network can
change Wi-Fi, interrupt connectivity or request a print. A password
protects Web actions. Cura routes still accept unauthenticated requests.
The LAN request badge on the touchscreen reports recent attempts,
including refusals. It does not identify a user.

**Control** disables homing, jogging and bed movement while the printer
waits for print removal. Clear the build plate and confirm on the
touchscreen. Motion controls return when the printer reports it is
clear, idle and ready.

- **Settings** offers client Wi-Fi setup over Ethernet and a diagnostic
  summary. **Check for update** is off by default. Installed developer
  builds can include it with `--release-check`. Each press asks
  `https://deneb3d.dev/firmware/stable.txt` for the stable version.
  The printer verifies the TLS certificate and hostname. The answer
  is for display only. It never downloads or installs firmware.
  **Touch sounds** controls the printer's feedback tones for taps, swipes
  and slider changes. The switch starts off after installation or factory
  reset. It shares the touchscreen setting and survives a restart. Reopen
  Settings to see a change made on the printer.
- **Reject jobs with G-code warnings** starts off (**Warn**). It shares
  the touchscreen choice under **Settings → G-code warnings**. Reopen Web
  Settings to see a change made on the printer. Turning it on rejects
  files with unreviewed commands before homing or heating. Changes apply
  to new checks only. Blocked commands are always refused.
  If Deneb cannot read the saved choice, Web Settings hides the switch
  and offers a retry. The printer refuses files with unreviewed commands
  until it can read the setting. To replace a damaged choice, open
  **Settings → G-code warnings** on the touchscreen and select **Warn**
  or **Reject job**. In Open Access anyone on your trusted network can
  change this setting.
- **Jobs** shows transfer progress, in MiB sent, and what the upload is
  doing. You can cancel while the browser is sending. The printer releases
  the partial file if you cancel or the API stops during transfer.
  A file that arrived just before you cancelled
  can still start, so check Jobs before trying again. Once the whole file
  is sent, the printer checks it and the upload can no longer be
  cancelled. Check job status before trying again after an interruption.
  A receipt confirms the request. The printer can still refuse the file.
  Jobs refreshes the queue and history when a print starts or ends and
  shows the printer’s error details if a check fails.
  If **Acknowledge file refusal** appears in Jobs over HTTPS, read the
  reason first. Acknowledging clears that refusal only. It never restarts
  the print or resets the printer. If the reply is unconfirmed, check the
  printer and choose **Refresh Jobs**. Wait for the current status before
  trying again. Correct the file before submitting another print.
  Jobs also shows the free print storage on the microSD card. A G-code
  file larger than that is refused before anything is sent. A UFP file
  is unpacked on the printer, so Jobs only warns when the file itself is
  larger. The printer checks the space again when the file arrives.
  When Status or Jobs asks you to check the build plate, confirm removal
  at the touchscreen. The browser cannot dismiss this check. **Upload
  and print** and **Print again** become available after the printer
  reports that the plate is clear and it is idle.
  Use **Show files** to see saved G-code uploads and their sizes, eight
  at a time. For UFP uploads you see the extracted G-code. Choose
  **Inspect** to read the file’s nozzle, material, estimated print time
  and stated build limits. A dash means the nozzle, material or time
  is unavailable. Inspect says when the header declares no bounds.
  It flags incomplete or invalid bounds and bounds outside the build
  volume. For complete bounds within the build volume, Inspect shows
  the declared X, Y and Z dimensions in millimetres. These values come
  from the header and cannot verify the tool path.
  To reuse a file,
  clear the build plate, choose **Print again** and confirm the filename.
  Printing can start immediately. Check Jobs before retrying after a lost
  reply. For **Upload and print**, sign in again if prompted and select
  the same file in the same browser. Both actions reuse their own
  pending request when you retry.
  If **Resolve previous request** appears, check the printer, its history
  and the build plate. An empty queue does not tell you whether the file
  printed. Once you know what happened and the plate is clear, choose
  **Resolve previous request** and confirm the filename. This clears
  the reminder in this browser without sending a print. Choose
  **Upload and print** or **Print again** and confirm separately to start
  a new copy.
  To free space,
  wait for prints and uploads to finish, choose **Delete** and confirm
  the filename. This permanently removes that copy and keeps print history.
  If deletion is unconfirmed, use **Show files** again before retrying.
  The card must be accepted, writable and have some free space.
  With Open Access, anyone on the trusted LAN can list, print and delete uploads.
  On printers with **Browse USB**, open a folder on the printer's USB drive,
  choose **Save to microSD** and confirm the filename. This saves a copy
  without starting a print. It leaves the USB drive unchanged.
  **Browse USB** skips files and folders marked hidden on the FAT drive
  and those whose names start with a dot. For UFP
  archives, the copy contains the extracted G-code. Deneb will refuse to
  replace a file of the same name. Choose **Show files** to check the
  copy, including after a lost reply. After a save attempt, the result
  stays on the card. Choose **Refresh this folder page** to list the same
  folder page again before picking another file. Each save asks for
  confirmation again. With Open Access, anyone on the
  trusted LAN can see these folders and print filenames and save copies.
  If a job is waiting for a different material or nozzle, **Pending Jobs**
  compares the printer settings with the file. Check the actual filament,
  nozzle and build plate before choosing **Continue anyway**. It can start
  the job immediately. **Cancel Print** removes the waiting job. Both
  choices require confirmation. If the reply is missing or someone else
  changed the queue, check the printer and choose **Refresh Jobs**.
  To see saved history, finish Web setup and open Jobs over HTTPS.
  Sign in with the printer password unless you chose Open Access.
  Anyone on the trusted network can read history in Open Access.
  History lists the newest job first, with its result (completed,
  stopped or error) in your language and the date and time it ended.
  The time is left out when the printer clock was not set.
  If history is **unavailable**, check the accepted microSD card.
  If saves are **blocked**, back up the card before moving any files.
  An interrupted repair can leave `deneb-print-history.json.corrupt-*`
  files with no `deneb-print-history.json`. Saves resume when you restore
  a valid history file or move all those quarantine files off the card.
  If all temporary slots are full, move a leftover
  `.deneb-print-history.json.*.tmp` file off the card to free a slot.
  **Unconfirmed** means Deneb wrote a record but could not verify that it
  was saved. Check the microSD card. The warning lasts until the Web
  service restarts. Deneb skips retries to avoid duplicate entries.
  **Pending** entries wait in memory for their original card and are
  lost if the service restarts. A **dropped** warning means the queue
  filled and some completed jobs were lost from history. Jobs also
  warns if Deneb could not verify the original card and left records
  out of history. Both warnings clear when the Web service restarts.
  Jobs lists a print cut short by a restart or power loss as
  **Interrupted**. It is never listed twice, but in rare cases it is
  missing, for example after a crash just as the printer saves it, or
  when the microSD card was unavailable or refused the write. The
  [evidence record](https://github.com/jatmn/Deneb/blob/main/docs/evidence/RECOVERED_PRINT_UPDATE_NOTICE_2026-12-14.md#limits)
  lists every case.
  After setup, **Jobs** shows the interrupted print and any firmware
  update notice. **Last saved** marks the last progress save. The print
  may have continued after that time. If Jobs cannot read the interrupted
  print record, the warning is read-only. Check the microSD card and
  choose **Refresh Jobs** to load the record, or dismiss the warning
  on the touchscreen.
  **Dismiss notice** asks you to confirm. It only clears the message.
  It never resumes the print, heats the printer or moves it. If the
  notice changes or confirmation fails, check the printer and refresh
  Jobs. Deneb never retries a dismissal for you.
- In **Control → Manual Control**, choose a step of **1**, **10** or
  **50** mm, or enter a whole number from 1 to 50 and press Tab.
  The selected preset is underlined. Each X, Y and Z jog button
  gives screen readers the current step. Choosing a step does not
  move the printer.
- **Control** offers a single 1 mm feed or retraction when the bed
  target is off and nozzle feedback matches its hot target. Confirm
  within five seconds. The control never starts heating. If the result
  is uncertain, check the printer before another request.
- In **Control → Frame light**, use the **Temporary brightness** slider
  to pick a level from 0 to 100%, then choose **Set**. Moving the slider
  alone sends nothing. **Off** requests 0% immediately. Neither action
  changes the saved startup brightness.
  If you switch pages and return to **Control**, the card shows the
  requested level and whether the request is still sending, accepted,
  refused or unconfirmed. The controls stay disabled while you wait.
  Deneb never retries the request automatically.
  **Last target** shows the last brightness sent to the controller.
  During a fault, you can still read the target if the controller stays
  connected and reports it. The slider, **Set** and **Off** are disabled.
  A dash means the target is unavailable. If you see **Unconfirmed**,
  check the light on the printer before trying again. Older versions
  that lack light status hide this card.
- **Control** also shows each heater’s live reading and its active target.
  Use the slider or enter a whole number in °C, then choose **Set**.
  The response confirms only that the printer accepted the request.
  **Cooldown** requests zero for both heaters and reports each reply
  separately. If either reply is unconfirmed, check the touchscreen.
  While **Pause** or **Resume** waits for a reply, **Cancel Print**
  stays available. If the printer refuses the request or no reply arrives
  within ten seconds, Control shows an unconfirmed message and continues
  to display live status. Check the printer before trying again.
  The message stays while live status is unchanged, including after the
  connection drops and returns. It clears when live status shows a
  different print state, file or print run. If the
  nozzle target was off when you paused, the printer cannot resume.
  Control disables **Resume** when the printer reports that it has no
  usable saved nozzle target. Use **Cancel Print** to end that job.
  After the printer accepts Cancel, Control still shows why **Resume**
  is disabled but stops asking for **Cancel Print**. Follow the Cancel
  message instead.

In **Settings**, use **Read diagnostics** for a snapshot of nozzle, bed
and build volume temperatures, Air Manager presence and controller
message counts. A dash means the reading is unavailable. Check the read
time and press again for a fresh sample. **Download redacted diagnostics**
saves a separate sample as JSON.

In **Settings → LAN requests**, choose **Check requests** to read up to
five recent attempts, newest first. Times show how old each request was
when you checked. **Denied** means access was refused. **Routed** means
the request reached a handler, which can still refuse it. **Cura API**
identifies a route group. The list cannot identify a person or confirm
that the printer acted. It clears on reboot.

<div class="deneb-arch-flow" aria-label="Browser Web UI request architecture">
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">01 · Client</span>
    <span class="deneb-arch-node-title">LAN Browser</span>
    <span class="deneb-arch-node-desc">Opens <code>https://PRINTER_IP/</code> on your home or workshop network.</span>
  </div>
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">02 · HTTP Front End</span>
    <span class="deneb-arch-node-title">lighttpd</span>
    <span class="deneb-arch-node-desc">Serves the compact vanilla HTML/CSS/JS UI and proxies API routes.</span>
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

<div class="deneb-callout deneb-callout-danger">
  <p class="deneb-callout-title">Trusted LAN only</p>
  <p>Keep the printer on a <strong>trusted LAN</strong>. The Cura cluster upload/control path is intentionally unauthenticated so stock Cura can print; do not expose the printer to the public internet.</p>
</div>

## Open it

1. Use a printer that runs Deneb. [Installing Deneb](/docs/quick-start/) says what is available today.
2. Put the printer on Ethernet or Wi-Fi ([Wi-Fi](/docs/wifi-setup/) /
   [Ethernet](/docs/ethernet-setup/)).
3. Browse to `https://PRINTER_IP/`.
4. Expect a [certificate warning](#the-first-browser-warning) on the
   first visit. Verify the certificate fingerprint locally. Follow the
   [first-use pairing instructions](/docs/quick-start/) to set a password
   or choose Open Access.

<div class="deneb-compare" aria-label="Web UI authentication vs Cura cluster endpoints">
  <div class="deneb-compare-card is-accent">
    <span class="deneb-compare-kicker">Browser UI &amp; UM API v1</span>
    <h3>Password or Open Access</h3>
    <p>Choose a password or Open Access before using printer controls or uploading prints. The REST API still lets you check status and cancel a print before setup.</p>
  </div>
  <div class="deneb-compare-card is-warn">
    <span class="deneb-compare-kicker">Cura Cluster API</span>
    <h3>Unauthenticated on LAN</h3>
    <p>Stock Cura 5.13 does not send Deneb web-session credentials on cluster writes, so <code>/cluster-api/v1/</code> stays open on the local network.</p>
  </div>
</div>

On the full development image, anyone who can reach the Cura API can add
or update material profiles on the approved microSD card without signing
in. A Web UI password does not restrict these uploads. Each upload, with
its form data, can be up to 128 KiB. Use a trusted local network. The RAM
preview stays read-only.

The image under development limits multipart uploads to 50 MiB including
form data, shared across pending uploads. Its Web server can close a stalled
transfer after 30 seconds without progress. Check job status before retrying
a disconnected upload. In the interactive image, retry the same file from
the same browser and printer address. The browser keeps the request key
after a lost response so the printer can report an earlier acceptance.
Clearing site data or switching browsers can start a second print.

On the installed image, **Settings → Restart printer** works over HTTPS
after Web setup. In Open Access, anyone on the network can request it.
Finish all work and uploads, clear the queue and wait for the nozzle and
bed to cool below 50 °C with heating off. The printer checks the unrounded
readings, so it can offer confirmation when the display rounds up to
50.0 °C. Confirm within 15 seconds.
The printer checks again before it accepts. A restart closes all connections.
Wait for the printer to start, then reload the page.

If the result is unclear, check the printer screen instead of trying again.
After Deneb hands off the request, it blocks new work until the next boot,
even if the restart fails. This feature has computer tests only.

In the installed image, the microSD card on the Settings page warns in red
that reformatting erases the whole card: print files, print history, the
material catalog, logs and any other files on it. **Reformat microSD**
asks the printer for a one-time confirmation, shows the warning again and
formats only after you accept. It works only over HTTPS, after Web setup,
and with your password when one is set. In Open Access, anyone on your
network can request it. The printer refuses during a print, a pause, an
error or a pending Stop, and while an upload is using the card. If the
printer cannot confirm that manual operations have finished, wait until
it is idle and request a new confirmation. Standard images report that
formatting is unavailable. In experimental builds
with the formatter, reformatting prepares separate volumes for logs and
prints. It is not a secure erase. If the connection drops during
formatting, check the printer before trying again. Tests used a virtual
card only.

## Check firmware on a USB drive

After setup, open **Settings → USB firmware check** over HTTPS on an
installed image with the USB scanner. The card shows the running Deneb
build and platform. Place the files at the top level of a FAT USB drive
with at most 128 entries, plug it into the printer and choose **Scan USB**.
The printer reads the drive once. It never downloads or installs firmware
from this screen. If a scan is incomplete, check the drive and its file
count before scanning again. Scan again after changing drives.

The results count files by content. Deneb flags invalid signatures,
incompatible layouts, unsigned OpenWrt files and old packages. A valid
signature alone cannot establish that the version and controller match.
With version review, the printer groups signed Deneb files into newer,
same and older releases. Test builds and unreadable installed versions
appear separately because the printer cannot compare them.

**Back up settings before considering a rollback.** An older release may
lack fixes and may require erasing settings. A matching version is a
reinstall candidate. Neither result authorizes installation. Always check
the printer screen for the final decision.

The red UltiMaker 1.5.3 warning covers both the download archive and the
firmware image inside it. **Restoring stock firmware would remove Deneb
and erase its settings and passwords.** Installation is disabled on test
images. Review the drive on the [touchscreen](/docs/touchscreen/) under
**Maintenance → Update Firmware → Scan USB**. **Printer notices** opens
Jobs to check for any recorded update. This workflow has computer tests only.

## The first browser warning

The printer makes its own certificate the first time its Web UI starts.
No public authority signs it, so your browser warns on the first visit,
for example "Your connection is not private" or "Warning: Potential
Security Risk Ahead". The certificate names the printer `deneb.local`, so
opening it by its IP address also gives a name warning. The connection is
still encrypted. The warning means your browser cannot confirm that the
other end is your printer.

- Before you set a password, compare the SHA-256 fingerprint in your
  browser's certificate viewer with the printer's own. On the
  touchscreen, open **Settings → Network** and scroll to the bottom. The
  **Web UI certificate SHA-256** card shows the fingerprint as 32 pairs
  of letters and digits in four rows. Some browsers separate the pairs
  with spaces instead of colons; the pairs must match in the same order.
  The card says **Not created yet** until the Web UI has started once.
  If it says **Cannot read the certificate**, do not enter a password.
  On development builds you can also print the certificate on the
  printer console with the
  [certificate step in the image guide](https://github.com/jatmn/Deneb/blob/main/image/README.md#checking-four-live-connections),
  then run `openssl x509 -noout -fingerprint -sha256 -in public-cert.pem`
  on your computer.
- Continue past the warning only on a network you trust.
- The certificate lasts ten years from the day the printer makes it. The
  printer does not make one while its clock reads a date before 2025, so
  a certificate never starts out expired. In that case the Web UI and Cura
  printing over the network stay off until the printer is restarted with
  its clock set.
- An update keeps the certificate. A factory reset removes it, and the
  printer makes a new one, so the warning returns once. If the fingerprint
  changes at any other time, do not enter your password.
- If you open `http://PRINTER_IP/`, the printer sends your browser to the
  `https://` address. It refuses passwords and Web actions over plain HTTP.

The printer does not send HSTS, the header that tells a browser never to
use plain HTTP for a site again. With a certificate the printer makes
itself, HSTS would turn the warning after a factory reset into an error
with no way past it.

## Cura uses plain HTTP

Cura talks to the printer over plain HTTP on port 80, not HTTPS. What it
sends is not encrypted: print files, job controls such as pause and abort,
and material profiles. Cura needs no password, even when the Web UI has
one, and it never sends your Web UI password. On that port the printer
sends browser pages to HTTPS and refuses Web actions and passwords.

## Compact dashboard in development

Use your screen reader’s heading list to jump to a section such as
**Print History** in Jobs or **Temperature** in Control. The page title
is level one and section titles are level two.

On a wide screen, Status puts print progress, temperatures and position side
by side. On a phone the panels stack. Dashes mean a temperature reading
is unavailable. If only one sensor has a reading, Status still shows it.
The target for a missing reading stays hidden until the reading returns.

During a print, **Status** shows the file's material and the estimated
total and remaining times in hours, minutes and seconds. Dashes mean the
job has no reading for that field. Check the loaded spool separately.

For integrations, the live status stream and `GET /api/v1/printer`
include `nozzle_temp_missing` or `bed_temp_missing` when a reading is
unavailable. Ignore both temperatures when `connected` is false.
The individual bed and hotend endpoints keep Cura's numeric format and
omit these flags. Use the full printer response to check availability.

Both interfaces can report `controller_identity` as `partial` even when
`pcb_id_valid` is true. A controller can report its board number and
firmware build without a machine name. In that case `machine_type` is empty.

In Settings, choose English, Dutch,
German, French or Simplified Chinese. The browser remembers your choice
independently of the touchscreen. If the password setting cannot be read,
use **Retry** before changing it.

Use **Tab** to move forward and **Shift+Tab** to move back through the
controls. On narrow screens the navigation bar can take two lines. The
dashboard keeps the focused control below the bar as you move back.

For integrations, `GET /api/v1/deneb/locale/{lang}` now returns the browser
labels (`web.*` and `status.heating`). Clients that used the extra touchscreen
labels should bundle the corresponding
[touchscreen catalog](https://github.com/jatmn/Deneb/tree/main/ui/locales)
before updating.

### Frame light API

After Web setup, integrations can set the white frame light over HTTPS
in the full interactive development build. Sign in if a password is set.
Brightness changes are temporary. The saved startup level stays the same.

Include `X-Deneb-Request: 1` on both PUT requests, even in Open Access.
Without this header the printer returns HTTP 403. Send the body as
`Content-Type: application/json`.

- `PUT /api/v1/printer/led` takes a JSON object such as `{"brightness":50}`.
  If you include `hue` or `saturation`, each must be zero.
- `PUT /api/v1/printer/led/brightness` takes a number such as `50`.

Both routes accept 0 to 100 percent and round to the nearest whole
percent. Zero turns the light off. The printer refuses changes while
the controller is offline or reporting a fault.

HTTP 204 means the printer accepted the request. If the reply is lost
or HTTP 503 returns `{"outcome":"unknown"}`, check the light on the
printer before sending another request. Do not retry automatically.

`GET` on the same routes returns the light settings object or the
brightness number, respectively. The percentage is the last level sent
to the controller. The printer does not measure the light output.
If the target is unknown, the controller disconnects or status expires,
both reads return HTTP 503. In those cases, `GET /api/v1/printer` and
the live status stream report `frame_light_pct` as `-1`. A connected
controller reporting a fault still shows its last known target,
including `0` for Off.

## What it can do today

In **Status → Saved print settings**, choose **Read settings** to see
the last configured nozzle size, material brand, type and color. The
read time is local to your browser. Read again after changing the
selection on the touchscreen. Check the fitted nozzle and spool in
person before printing. If the saved material cannot be read, check its
microSD card and the selection on the printer.

<div class="deneb-mini-grid">
  <div class="deneb-mini-card">
    <h3>Live telemetry</h3>
    <p>Show current printer state, nozzle and bed readings, and active job status from any browser on your LAN.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>Local job upload</h3>
    <p>Upload and start local print jobs directly through the browser without swapping a USB stick.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>Print control</h3>
    <p>Pause, resume, and cancel active prints directly through the Web UI.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>Cura coexistence</h3>
    <p>Works alongside Cura local-network discovery and printing (see <a href="/docs/cura/">Cura plugin setup</a>).</p>
  </div>
</div>

<div class="deneb-callout deneb-callout-warn">
  <p class="deneb-callout-title">MVP status</p>
  <p>The Web UI is still an MVP. Connection cleanup, storage UX, security hardening, and failure recovery remain open on the <a href="https://github.com/jatmn/Deneb/blob/main/docs/PROJECT_STATUS.md" target="_blank" rel="noopener noreferrer">project status board</a>.</p>
</div>

## Check the saved print settings

On an installed build, `GET /api/v1/deneb/admin/profile` uses the same
HTTPS access rules as Settings. It reads the nozzle size in millimeters
and the material brand, type and color selected on the printer. These
settings cannot detect which nozzle or spool is actually fitted. If the
selected profile is unavailable, check the microSD card and the selection
on the touchscreen before printing.

## Related

- [Cura integration](/docs/cura/)
- [Slicer compatibility](/docs/slicer-compatibility/)
- [Installing Deneb](/docs/quick-start/)
