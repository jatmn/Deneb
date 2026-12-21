---
title: Touchscreen
kicker: "02 // Using Deneb"
subtitle: "Explore the 320×240 LVGL touchscreen, swipe through menus, and use the status, temperature and manual controls."
badge: "Interactive gallery · Host examples"
badgeType: info
audience: "Printer operators"
artifact: "deneb-ui (LVGL)"
weight: 40
---

The default RAM diagnostic opens the status screen. The separate interactive
preview opens setup and lets you explore the menus, review USB files,
and check microSD and network status. It cannot start a
print, move the printer or heat it. Settings last until the next reboot.

On the installed touchscreen, the title bar on Home, Status and Digital
Factory can show [Receiving print](/images/screens/cloud-receiving-status.png)
or [Transfer failed](/images/screens/cloud-transfer-failed.png) while the
printer is idle. [Unconfirmed. Check Jobs](/images/screens/cloud-transfer-unconfirmed.png)
means the printer may already
have queued the file. Check the printer and [Jobs in the Web UI](/docs/web-ui/)
before sending another copy. The message clears on its own.

In the interactive preview, wait for Deneb to start, insert a trusted FAT
stick and choose **Print from USB**. Deneb automatically reads the first
partition without writing to it. Unplug the stick when you're done.

In the preview and the installed build, tap a folder to open it. The row
with the up arrow shows the current folder. Tap it to go up one level.
Swipe up to see more entries. **Review print** shows the path from the USB
root so you can tell files with the same name apart. Back returns to the
folder. In the RAM preview you can view a UFP file but cannot save or print it.

Use the left and right page arrows to browse 32 files and folders at a
time. Changing folders or pages clears the selection. The refresh icon
returns to page one of the USB root. Each page reads the directory
again, so adding or removing files can move a job to a different page.

The preview reads through the first entry on the next page to decide
whether to enable the forward arrow. It checks each name it reaches for valid
UTF-8 and a length of at most 63 bytes including the extension. The path
from the USB root can be at most 117 bytes, counting the slashes between
names. If a name or path fails a check or the preview cannot read the
directory or check a file, it hides the list and shows **USB scan incomplete**.

When you swap sticks, the browser refreshes the list and clears the old
selection. Choose a file on the new stick to review it.

If the file list times out, tap the refresh icon. If a file review times
out, tap **Review print** once more and leave the same file selected.
If **Waiting for USB to retry review...** appears, Deneb will retry
when the previous read finishes. Tapping the refresh icon, choosing
another file or leaving the screen cancels the queued retry.

If the wait continues, unplug and reinsert the stick. Deneb
can scan it again while one earlier read is still stuck. If two reads
stall, the next scan waits for one to finish.

On the installed image and in the interactive RAM preview, choose
**Maintenance → Update Firmware → Scan USB** to check the first FAT
partition for install files. The touchscreen mounts the stick read-only
for the scan and releases it afterwards.
Keep at most 128 files and folders at the top level of the stick, including
unrelated items. If you see **USB scan incomplete**, check the stick and
tap **Scan USB** again. The scan looks at each file's content, not its
name. It checks the signature of each Deneb image before it reads
the version record or payload, and shows **Deneb image with a valid signature** or
refuses the file as **Deneb image with an invalid signature**. It also
names and refuses OpenWrt images without a Deneb signature, old `.deneb`
packages and files built for another printer or flash layout. A file that
matches a recorded checksum of UltiMaker 1.5.3 firmware gets a red
warning. Checking a signature or such a file reads all of it, so a scan
can take several seconds and can report **USB scan incomplete**. Test
images trust only a test key, so they refuse every Deneb image, and no
release key exists yet.

On the installed image, **Install** follows the scan and lists up to three
files it found. Installation is disabled in every image: the screen says
**Installation is disabled until recovery is proven.** and its install
button stays off, so this screen cannot update the printer or return it to
UltiMaker firmware. Once enabled, it will copy the chosen file into the
printer's memory, check that copy again and ask you to confirm. A newer
Deneb image keeps your settings, passwords and card files. UltiMaker
firmware gets a red warning, because installing it erases Deneb and all
its settings. The same or an older Deneb version, the UltiMaker download
archive (use the `omega2.bin` inside it), OpenWrt images without a Deneb
signature and old `.deneb` packages are refused, and nothing starts during
a print, an upload or a pending Stop. Only a release build can offer a
Deneb update: current builds are test builds, which refuse every Deneb
image. The RAM preview has no **Install**
step. The scan and the install screen have been tested on a computer only.

**Reinstall and downgrade are unavailable on the printer.** In a computer
simulation, **Reinstall** keeps settings and passwords when the version
is the same. For an older release, a red warning shows both versions.
**Erase & revert** would erase settings and passwords. Older firmware
may lack security fixes. Neither choice would erase SD card files or
change the controller firmware.

The diagnostic monitors the controller. If the controller
link drops or either temperature stops updating for five seconds, the screen
shows **Offline** and hides both temperatures until fresh readings arrive.
If the controller reports a fault, the screen shows **Error** and labels
the temperatures **Last reported temperatures**. Polling stops, so those
numbers no longer update. A sensor that never reported on this connection
shows dashes. This behavior has been tested on a computer. Printer testing
is pending.

Deneb replaces the stock tap-only menus with a native LVGL UI at 320×240.
Unlike stock firmware, Deneb supports **vertical swipe scrolling** and
**horizontal drag sliders** on Temperature, material workflows, and Frame
Lighting. Dragging moves the visible content or control; it does not change
screens. Use the on-screen buttons and Back control to navigate.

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
      <li><span class="deneb-check-yes">✓</span> USB file import (<code>wifi.txt</code> / <code>eth.txt</code>) directly from Network</li>
      <li><span class="deneb-check-yes">✓</span> Status, Manual Control &amp; Temperature promoted to Home</li>
    </ul>
  </div>
</div>

These captures are layout references with placeholder data, not live printer
photos. Click any screen to inspect it at 2× pixel-crisp scale—use arrow keys
or the modal buttons to step through the filtered gallery.

## Interactive development screens

**Load / Change Material** and **Move Material** suggest the nozzle
temperature for the built-in profile selected in **Set Material**.
While the screen reads the selection, the target shows `---`.
Imported or unknown profiles and unavailable settings start at 210 °C.
Check the value against your filament. Moving the slider overrides
the suggestion, even during the lookup. Only **Set** starts heating.

Open **Material → Load / Change Material**, choose the nozzle temperature
and tap **Set**. The displayed temperature can already match the target
while **Load** and **Unload** are still disabled. **Waiting for status**
means the screen needs a fresh reading confirmed by the controller.
For a change, tap **Unload** and wait for the prompt to replace the
filament. Then tap **Load** and check the flow when the move finishes.
Tap **Stop** to cool down or to cancel a move and start cooling.

For a small adjustment, open **Material → Move Material**. Choose a
temperature and tap **Set**. Once the nozzle is ready, **Feed 1 mm**
moves the filament forward and **Retract 1 mm** pulls it back. Wait
for each move to finish before tapping again. Tap **Stop** to cool down.

In the interactive build, open **Material → Set Material** and choose
a brand, type and color. Review the profile and tap **Confirm** to save.
**Cancel** or the back arrow returns to the picker without saving.
If a USB import refreshes the catalog during review, choose again.
Brands, types and colors are listed
alphabetically, ignoring upper and lower case. Page arrows appear when
there are more than 16 choices. Tap the brand or material heading to go
back one level.
The refresh icon reloads the
catalog and returns to the first page of brands without changing your
selection. The picker supports the built-in materials and up to 256
profiles on the approved microSD card. Only valid profiles with
displayable brand, type and color appear. A profile that lacks one of
those names is stored on the card by its identity only and cannot be
chosen here.
If the card becomes unavailable or memory runs low, you can still
choose a built-in material. **Unknown** means the saved profile could
not be found. Reinsert the approved card and tap the refresh icon to look
it up again.

**Import Material**, at the bottom of Set Material, adds material profiles
(files ending in `.fdm_material`, `.xml` or `.material`) from a FAT USB
drive to the catalog on the card. It looks up to four folders deep, skips
hidden files and never follows links. It saves at most 256 profiles. The
touchscreen mounts the drive read-only only while it reads. Close **Print
from USB** first; while it is open, the import asks you to. If any profile
is refused, the import reports how many were saved.

Review the material and nozzle before confirming a USB job.
A question mark means the file did not provide that value.

On the installed build, select a USB file and tap **Review print**.
For plain G-code, **Start Print** uses the USB drive directly. Leave it
connected throughout the print.

To remove the drive before printing, choose **Save G-code**. Deneb copies
the G-code file, or extracts the model from a UFP archive, into **Saved jobs**
on the approved microSD card. Keep both devices in place until the new
review shows `deneb-uploads/` before the filename. You can now remove the
USB drive. Check the material and nozzle before tapping **Start Print**.
Saving alone never starts a print.

Back cancels a copy still in progress. A completed copy stays on the card.
The copy keeps its filename without the USB folder path. For example,
`Lenses/Macro Lens Cap.ufp` and `Macro Lens Cap.gcode` both save as
`Macro Lens Cap.gcode`. Deneb never replaces an existing file during this
import. If the name is taken, rename the file on USB and refresh the list.

The review shows the file's preview beside the requirements. For G-code,
Deneb reads a PNG preview stored in the file's opening comments as
`; thumbnail begin` blocks, which some slicers can add. It reads at most
the first megabyte and stops at the first command. Without a usable
preview it shows **No preview** and the review works as before. If the
material or nozzle differs from what is installed, the review says
**Print mismatch**, and **Start Print** opens a page that compares each
one. **Cancel** returns to the review. **Continue Anyway** starts the
job if the file and settings have not changed since you opened the
review. Neither page heats or moves the printer before you continue.
One printer showed PrusaSlicer and OrcaSlicer previews and the **Print
mismatch** line in a RAM test. The page that compares each value has
computer tests only. Jobs made with version 2 of the Deneb profiles for
those two slicers state their nozzle, and their material for common
filament types. Computer tests read those values. No printer has shown
them yet.

When **Review print** finds a G-code duration, it shows the estimate
beside the filename in hours, minutes and seconds. For example,
**~1:45:22** in the example means about an hour and 45 minutes. A slicer estimate can take a
moment to appear. An archive preview alone has no time estimate.

On the installed build, refresh after changing USB sticks or switching
between USB and local storage. If Deneb cannot check an individual file
or folder, it keeps the other entries visible and warns that the scan
is incomplete. If it cannot mount the drive or
read the directory, it hides the list. Neither error switches to local jobs.
With no USB partition or an empty USB root listing, a refresh can show
local jobs. Opening an empty folder keeps you on the USB drive.

To print a previous upload on the installed build, open **Print from USB**
and tap **Saved jobs** at the top of the list. This works without a USB
stick. Deneb lists the G-code saved in `deneb-uploads` on the approved
microSD card, including G-code extracted from uploaded UFP files. Choose
a file, tap **Review print** and check the material and nozzle before
starting. The review shows `deneb-uploads/` before the filename.

Refresh stays in **Saved jobs**. If the card or file changed, refresh and
review it again. Finish any pending upload first. Tap **Print from USB**
in the list to return to the USB browser.

On **Status** and **Print from USB**, **Pause**, **Resume** and **Stop**
report whether the printer accepted the request. **Failed** means the
request could not be sent or the printer refused it. **Unconfirmed**
means it may have acted. Check the printer and live status before trying
again. Deneb never retries for you. **Stop** stays available during a
pause or resume while live status allows it. If the nozzle target was
off when you paused, the printer cannot resume. When the printer reports
that it has no usable saved target, **Resume** is disabled on **Status**
and **Print**. Use **Stop** to end that print.

In the installed build, **Status** shows `-- / --` for a missing sensor
reading and its target. **Temperature** shows `--` for the reading and
keeps the slider setting visible to the right of the arrow. If the link
to the print service drops, both screens hide both readings. A reported
zero still appears as **0 °C**.

During a print, **Material** shows the type requested by the file.
Check the loaded spool separately. A `--` means Deneb could not identify
the requested material. **Total** and **Left** show the estimated full
print duration and remaining time in hours, minutes and seconds. An
unavailable estimate appears as `--:--`.

**Print from USB** shows the current job’s remaining time beside the
file selector, even [while paused](/images/screens/print-usb-paused.png).
Selecting another file leaves that estimate in place. If the label would
crowd the time, only the time appears.

If Deneb refuses a file before printing, tap **Error - tap for details**
on **Status**. When [File refused](/images/screens/file-refused.png) appears,
read the reason and note any command or line number shown. Tap
**Acknowledge** to clear only that message. **Back** leaves it in place.
While [Waiting for status](/images/screens/file-refused-waiting.png) is
visible, the button stays disabled. If the request
[fails](/images/screens/file-refused-failed.png) or the reply is
[unconfirmed](/images/screens/file-refused-unconfirmed.png), check **Status**
again. Deneb does not retry or start a print. Correct the file before
selecting it again. Printer faults have no **Acknowledge** button.

If an amber **G-code** button appears on **Status**, tap it to see the
first command outside the reviewed set, its line, the reason and the
number of affected lines. The [example warning](/images/screens/job-warning.png)
shows a file that requests a second tool. The print continues
while you read the report. Tap **Back** for the print controls.

Tap a fault for details. If the link drops during a print, check the
printer before taking action. Reconnection alone cannot confirm whether
a print finished. The LAN request badge shows recent control attempts
for 15 seconds. These screens have computer tests only.

On installed developer builds that include **Settings → Check for
update**, tap it to [check the stable version](/docs/network-security/#checking-for-updates)
once. This never downloads or installs firmware.

On the installed build, open **Settings → Touch sounds** and choose **on**
or **off** for brief tones on taps, swipes and slider moves. The check mark
shows the setting read back from storage. If a save is unconfirmed, tap
**Refresh** to check the saved setting.

For a short four-note melody when the printer starts, enable **Touch sounds**
and set **Settings → Startup melody** to [on](/images/screens/startup-melody-on.png).
Choose [off](/images/screens/startup-melody-off.png) to keep just the touch
feedback. The melody plays once, on the normal startup screen, if the
first status report from the printer shows it idle and arrives within five
seconds of the panel starting to check status. If that first report shows
the printer busy, the melody stays silent, even when a later report shows
it idle. It also stays silent during setup and when the touchscreen app
restarts.

Both sound settings are off after a fresh installation or factory reset.
They survive a restart. The settings backup for an in-place Deneb
update also keeps your choices. A computer test restored both **on** and
**off**. An update on the printer still needs testing.

On installed builds with the matching print service, open
**Settings → G-code warnings** to choose what happens when a new job
contains a command Deneb hasn't reviewed.
[Warn](/images/screens/gcode-warnings-warn.png) is the default.
It allows the job to proceed with a warning if it passes the other
checks. [Reject job](/images/screens/gcode-warnings-reject.png)
refuses it before homing or heating. Neither
choice overrides a refusal or changes a job already being checked or
printed.

The check mark shows the saved choice. If a save is unconfirmed, tap
**Refresh**. If the print service can't read a saved choice, it refuses
jobs with unreviewed commands. Select a choice to replace a damaged
setting. An in-place update keeps the saved choice.

In the installed build, **Settings → Access and storage → Reformat
microSD** opens a red warning: formatting erases the whole card, including
print files, print history, the material catalog, logs and any other files
you keep on it. Nothing is erased until you tap **Erase and format**.
Formatting is refused during a print, a pause, an error or a pending
Stop, and while an upload is using the card. No print or upload can start
until it ends. The standard images report that formatting is unavailable.
An experimental build with the formatter prepares separate log and print
volumes without a restart. Reformatting is not a secure erase. If the
operation fails, check the card before starting a new format. Do not
remove a card during formatting. Tests used a virtual card only.

The experimental installed build can also prepare a completely blank
first microSD card automatically. It checks every byte and requires
no saved card identity and no partitions. Leave the card in and the
printer on during the check. Reopen **Print** to check the result.
Allow up to 18 minutes for 4 GiB and up to two hours for larger cards.
A read error, any content or a
previously accepted card rules out automatic formatting. Replacement
cards still require your choice. Standard images and the RAM preview
do not prepare blank cards.

## Notices after a restart or update

The installed printer remembers when a print may still be on the build
plate, including after Stop, a restart or an in-place Deneb update that
keeps settings. **Check build plate** shows
the last nozzle and bed readings. Wait for both to cool and check the
plate in person. Tap **Print removed** only when the plate is empty.
The button needs both readings below 60 °C and both targets off. Those
readings cannot tell you the temperature of the part itself.

Back leaves the reminder in place. If **Review print** or **Start** says
**Check build plate**, reopen Status or Print to finish the check.
Until you confirm on the printer, new print jobs cannot start. Dismissing
an interruption notice does not clear the plate.

In the installed build, two notices can appear on their own:

- **Print interrupted** appears after the printer restarted or lost power
  during a print. It names the file and the last saved progress, which can
  trail the real progress by up to 5 % or 5 minutes. Deneb never resumes
  the print, and the notice never moves an axis or heats. Check the build
  plate and the nozzle before you start another print. Jobs lists the print
  as **interrupted**. Tap **Dismiss** to close the notice. Starting a new
  print also closes it.
- **Firmware updated** appears once, on the first start of a new Deneb
  version, and names the previous version. It does not appear after the
  first installation or a factory reset.

If you dismiss either notice through the API, the touchscreen closes it
when it sees the change. Both notices have computer tests only. They have
not been checked on the printer.

## LAN requests on the installed build

On **Status** (titled **Home**), tap **LAN request** within 15 seconds
of a control attempt. After the badge disappears, open **Maintenance →
Diagnostics** and scroll down to **LAN requests**. Both paths show up
to five recent attempts, newest first. The RAM preview has no history page.

**Denied** means an access check failed. **Routed** means the request
reached a handler. It can still be refused. Check Status before assuming
the printer acted. The list identifies neither the sender nor the result.
See [what the printer records](/docs/network-security/#knowing-when-someone-used-it).

## Screen catalog

These 320×240 examples come from the LVGL interface running on a computer
with sample data. The counts cover gallery entries. Available screens and
controls vary by build.

<div class="deneb-filter-bar" data-screen-filters role="region" aria-label="Filter touchscreen screens">
  <div class="deneb-filter-pills">
    <button type="button" class="deneb-filter-btn is-active" data-filter="all" aria-pressed="true">All (58)</button>
    <button type="button" class="deneb-filter-btn" data-filter="printing" aria-pressed="false">Printing (13)</button>
    <button type="button" class="deneb-filter-btn" data-filter="maintenance" aria-pressed="false">Maintenance (15)</button>
    <button type="button" class="deneb-filter-btn" data-filter="settings" aria-pressed="false">Settings (30)</button>
  </div>
  <input type="search" class="deneb-filter-search" data-screen-search placeholder="Filter screens…" aria-label="Search touchscreen screens">
  <span class="deneb-filter-count" data-screen-count aria-live="polite">Showing 58 of 58</span>
</div>

<div class="deneb-catalog">
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/home.png" data-title="Home" data-caption="Scroll to reach all controls. On the installed touchscreen, tap the printer name for Network or the connection indicator for Digital Factory. No live link means the connector has not confirmed a current connection. The Digital Factory page shows the last report and still offers a connection retry, even when that report says Connected.">
    <div class="deneb-bezel">
      <img src="/images/screens/home.png" width="320" height="240" alt="Home screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Home</h3>
    <p>Scroll to reach all controls. On the installed touchscreen, tap the printer name for Network or the connection indicator for Digital Factory. No live link means the connector has not confirmed a current connection. The Digital Factory page shows the last report and still offers a connection retry, even when that report says Connected.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/status.png" data-title="Status" data-caption="On the installed build, tap the LAN request badge within 15 seconds to see recent attempts.">
    <div class="deneb-bezel">
      <img src="/images/screens/status.png" width="320" height="240" alt="Status screen with a yellow LAN request badge">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Status</h3>
    <p>Check temperatures, file and progress, pause or resume, or stop a print. On the installed build, tap <strong>LAN request</strong> within 15 seconds to see recent attempts.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/printing.png" data-title="Printing" data-caption="Check the file, progress and remaining time. Tap Pause and wait for the printer to report Paused.">
    <div class="deneb-bezel">
      <img src="/images/screens/printing.png" width="320" height="240" alt="Bracket.gcode requests PLA and is 43% complete, with 57 minutes left of an estimated 1 hour 40 minutes" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Printing</h3>
    <p>Check the file, progress and remaining time. Tap Pause and wait for the printer to report Paused.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/paused.png" data-title="Paused" data-caption="The filename and progress stay visible. Tap Resume to continue the same print or Stop to end it.">
    <div class="deneb-bezel">
      <img src="/images/screens/paused.png" width="320" height="240" alt="Paused print with Resume and Stop available" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Paused</h3>
    <p>The filename and progress stay visible. Tap Resume to continue the same print or Stop to end it.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/print-from-usb.png" data-title="Print from USB" data-caption="Choose a folder on the USB drive or open Saved jobs on the microSD card.">
    <div class="deneb-bezel">
      <img src="/images/screens/print-from-usb.png" width="320" height="240" alt="Print from USB screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Print from USB</h3>
    <p>Choose a folder on the USB drive or open Saved jobs on the microSD card.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/print-folder.png" data-title="USB folder" data-caption="Tap a file and choose Review print. Tap the folder name with the up arrow to go back one level.">
    <div class="deneb-bezel">
      <img src="/images/screens/print-folder.png" width="320" height="240" alt="The Lenses folder with Macro Lens Cap.ufp selected" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>USB folder</h3>
    <p>Tap a file and choose Review print. Tap the folder name with the up arrow to go back one level.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/saved-jobs.png" data-title="Saved jobs" data-caption="Open a saved job to review it again. Tap Print from USB at the top of the list to return to the drive.">
    <div class="deneb-bezel">
      <img src="/images/screens/saved-jobs.png" width="320" height="240" alt="Saved jobs with a G-code file on the microSD card and a shortcut back to USB" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Saved jobs</h3>
    <p>Open a saved job to review it again. Tap Print from USB at the top of the list to return to the drive.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/print-review.png" data-title="Review print" data-caption="The estimated time appears beside the filename. Check the material and nozzle before printing. Use Save G-code to keep a copy on the card.">
    <div class="deneb-bezel">
      <img src="/images/screens/print-review.png" width="320" height="240" alt="Bracket.gcode with an estimated duration of 1 hour 45 minutes 22 seconds and a material and nozzle mismatch">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Review print</h3>
    <p>The estimated time appears beside the filename. Check the material and nozzle before printing. Use Save G-code to keep a copy on the card.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/print-import.png" data-title="Save a UFP model" data-caption="Tap Save G-code to copy the model to the card. Review the saved file before starting a print.">
    <div class="deneb-bezel">
      <img src="/images/screens/print-import.png" width="320" height="240" alt="Preview of Macro Lens Cap.ufp with only Save G-code available" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Save a UFP model</h3>
    <p>Tap Save G-code to copy the model to the card. Review the saved file before starting a print.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/print-conflict.png" data-title="Print conflict" data-caption="Compare the installed material and nozzle with what the file requires. Continue anyway, or cancel the queued job or USB start.">
    <div class="deneb-bezel">
      <img src="/images/screens/print-conflict.png" width="320" height="240" alt="Print conflict screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Print conflict</h3>
    <p>Compare the installed material and nozzle with what the file requires. Continue anyway, or cancel the queued job or USB start.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/print-interrupted.png" data-title="Print interrupted" data-caption="Shown after the printer restarts or loses power during a print. Names the file and its last saved progress. It only informs: Dismiss sends no motion or heat, and the print never resumes.">
    <div class="deneb-bezel">
      <img src="/images/screens/print-interrupted.png" width="320" height="240" alt="Print interrupted notice">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Print interrupted</h3>
    <p>Shown after the printer restarts or loses power during a print. Names the file and its last saved progress. It only informs: Dismiss sends no motion or heat, and the print never resumes.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/plate-cooling.png" data-title="Waiting for the plate to cool" data-caption="Wait for both heaters to cool. The printer keeps Print removed disabled while it reports hot parts.">
    <div class="deneb-bezel">
      <img src="/images/screens/plate-cooling.png" width="320" height="240" alt="Nozzle at 87 °C and bed at 48 °C with Print removed disabled" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Waiting for the plate to cool</h3>
    <p>Wait for both heaters to cool. The printer keeps Print removed disabled while it reports hot parts.</p>
  </div>
</article>
<article class="deneb-screen" data-category="printing">
  <a class="deneb-zoom" href="/images/screens/plate-removal.png" data-title="Confirm print removal" data-caption="Check the plate in person. Tap Print removed only after you have cleared it.">
    <div class="deneb-bezel">
      <img src="/images/screens/plate-removal.png" width="320" height="240" alt="Check build plate with cooled readings and Print removed available" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Printing &amp; Status</span>
    <h3>Confirm print removal</h3>
    <p>Check the plate in person. Tap Print removed only after you have cleared it.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/material.png" data-title="Material" data-caption="Load, unload, choose a material, move filament, finish movement, import profiles, and set the workflow temperature.">
    <div class="deneb-bezel">
      <img src="/images/screens/material.png" width="320" height="240" alt="Material screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Material</h3>
    <p>Load, unload, choose a material, move filament, finish movement, import profiles, and set the workflow temperature.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/change-material.png" data-title="Change Material" data-caption="The built-in Generic PETG profile suggests 245 °C. Imported profiles start at 210 °C. Check the temperature for your filament before tapping Set to heat the nozzle.">
    <div class="deneb-bezel">
      <img src="/images/screens/change-material.png" width="320" height="240" alt="Change Material showing the 245 °C suggestion for Generic PETG and the Set button" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Change Material</h3>
    <p>The built-in Generic PETG profile suggests 245 °C. Imported profiles start at 210 °C. Check the temperature for your filament before tapping Set to heat the nozzle.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/move-material.png" data-title="Move Material" data-caption="Wait for the printer to confirm the nozzle temperature. Each available move feeds or retracts 1 mm.">
    <div class="deneb-bezel">
      <img src="/images/screens/move-material.png" width="320" height="240" alt="Nozzle heating toward 245 °C with Feed 1 mm and Retract 1 mm disabled" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Move Material</h3>
    <p>Wait for the printer to confirm the nozzle temperature. Each available move feeds or retracts 1 mm.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/set-material.png" data-title="Set Material" data-caption="Choose a brand, then a material type and color.">
    <div class="deneb-bezel">
      <img src="/images/screens/set-material.png" width="320" height="240" alt="Set Material screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Set Material</h3>
    <p>Choose a brand and type, then tap a <a href="/images/screens/set-material-color.png">color</a>. Review the profile and tap Confirm. A check mark shows the current choice. Numbers distinguish profiles only when all three names match.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/material-confirm.png" data-title="Confirm material" data-caption="Check the brand, material and color. Confirm saves the profile. Cancel keeps the previous selection.">
    <div class="deneb-bezel">
      <img src="/images/screens/material-confirm.png" width="320" height="240" alt="Material confirmation showing a sample brand, PETG and Green" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Confirm material</h3>
    <p>Check the brand, material and color. Confirm saves the profile. Cancel keeps the previous selection.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/maintenance.png" data-title="Maintenance" data-caption="Temperature, Update Firmware, Move Build Plate, Level Build Plate, and Diagnostics.">
    <div class="deneb-bezel">
      <img src="/images/screens/maintenance.png" width="320" height="240" alt="Maintenance screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Maintenance</h3>
    <p>Temperature, Update Firmware, Move Build Plate, Level Build Plate, and Diagnostics.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/temperature.png" data-title="Temperature" data-caption="Drag the nozzle and bed targets, apply them, or cool down both heaters.">
    <div class="deneb-bezel">
      <img src="/images/screens/temperature.png" width="320" height="240" alt="Temperature screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Temperature</h3>
    <p>Drag the nozzle and bed targets, apply them, or cool down both heaters.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/update-firmware.png" data-title="Update Firmware" data-caption="Tap Scan USB to check for install files. Installation is disabled on current test images.">
    <div class="deneb-bezel">
      <img src="/images/screens/update-firmware.png" width="320" height="240" alt="Update Firmware screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Update Firmware</h3>
    <p>Tap Scan USB to check for install files. Installation is disabled on current test images.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/update-scan.png" data-title="USB scan results" data-caption="The scan identifies files on the drive. An old .deneb package is refused. The red warning explains what a return to UltiMaker firmware would replace.">
    <div class="deneb-bezel">
      <img src="/images/screens/update-scan.png" width="320" height="240" alt="Update screen refusing an old package and warning that UltiMaker firmware would replace Deneb" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>USB scan results</h3>
    <p>The scan identifies files on the drive. An old .deneb package is refused. The red warning explains what a return to UltiMaker firmware would replace.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/manual-control.png" data-title="Manual Control" data-caption="Jog X/Y, home XY, choose step size, home Z, and move the build plate up or down.">
    <div class="deneb-bezel">
      <img src="/images/screens/manual-control.png" width="320" height="240" alt="Manual Control screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Manual Control</h3>
    <p>Choose a step size, jog the axes, home the head or Z axis, or move the build plate up or down. If a print is waiting for removal, clear the plate and confirm on Home before moving the head or bed.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/jog-plate.png" data-title="Movement on hold" data-caption="The panel blocks travel and homing while a print is waiting for removal. Check the plate and confirm on Home.">
    <div class="deneb-bezel">
      <img src="/images/screens/jog-plate.png" width="320" height="240" alt="Manual Control with the reminder to clear the plate" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Movement on hold</h3>
    <p>The panel blocks travel and homing while a print is waiting for removal. Check the plate and confirm on Home.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/level-build-plate.png" data-title="Level Build Plate" data-caption="Guided leveling. Advance each step with the single action button.">
    <div class="deneb-bezel">
      <img src="/images/screens/level-build-plate.png" width="320" height="240" alt="Level Build Plate screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Level Build Plate</h3>
    <p>If a print is waiting for removal, return to Home and confirm the plate is clear before leveling. Cancel or Back clears progress. Wait for the current move and cancellation to finish. Start the next step within ten minutes of starting the previous one or the wizard resets. Starting Step 1 again homes the printer. Physical stopping remains unverified.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/level-plate.png" data-title="Leveling on hold" data-caption="If the printer is waiting for removal confirmation, return to Home and check the plate before starting Step 1.">
    <div class="deneb-bezel">
      <img src="/images/screens/level-plate.png" width="320" height="240" alt="Level Build Plate prompting the operator to return to Home" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Leveling on hold</h3>
    <p>If the printer is waiting for removal confirmation, return to Home and check the plate before starting Step 1.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/diagnostics.png" data-title="Diagnostics" data-caption="Scroll down to LAN requests on the installed build. The USB summary excludes request history, logs and settings.">
    <div class="deneb-bezel">
      <img src="/images/screens/diagnostics.png" width="320" height="240" alt="Diagnostics scrolled down to the LAN requests button below Save summary to USB">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>Diagnostics</h3>
    <p>On the installed build, scroll down to <strong>LAN requests</strong>. The USB summary includes connection state and, when connected, print and fault flags, Air Manager presence, temperatures and command counts. It excludes history, logs and settings. The RAM preview cannot save it.</p>
  </div>
</article>
<article class="deneb-screen" data-category="maintenance">
  <a class="deneb-zoom" href="/images/screens/lan-history.png" data-title="LAN requests" data-caption="Sample attempts on the installed build, newest first. Routed means sent for processing. Check Status to see what happened.">
    <div class="deneb-bezel">
      <img src="/images/screens/lan-history.png" width="320" height="240" alt="Five sample LAN requests showing age, API group, method and Routed or Denied">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Material &amp; Maintenance</span>
    <h3>LAN requests</h3>
    <p>View the five latest attempts from Status or Diagnostics on the installed build. <strong>Routed</strong> does not confirm that the printer acted.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/settings.png" data-title="Settings" data-caption="Choose a language, set the nozzle size, manage network access or open Digital Factory. Scroll down for more settings.">
    <div class="deneb-bezel">
      <img src="/images/screens/settings.png" width="320" height="240" alt="Settings screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Settings</h3>
    <p>Choose a language, set the nozzle size, manage network access or open Digital Factory. Scroll down for more settings.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/settings-sound.png" data-title="More settings" data-caption="Scroll down in Settings to find Touch sounds, Startup melody and G-code warnings.">
    <div class="deneb-bezel">
      <img src="/images/screens/settings-sound.png" width="320" height="240" alt="Lower Settings menu with Touch sounds, Startup melody, G-code warnings, Factory Reset and About Deneb" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>More settings</h3>
    <p>Scroll down in Settings to find Touch sounds, Startup melody and G-code warnings.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/touch-sounds.png" data-title="Touch sounds" data-caption="Choose on or off. The check mark shows the saved value. Tap Refresh to check it again.">
    <div class="deneb-bezel">
      <img src="/images/screens/touch-sounds.png" width="320" height="240" alt="Touch sounds set to off with a check mark and Refresh button" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Touch sounds</h3>
    <p>Choose on or off. The check mark shows the saved value. Tap Refresh to check it again.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/access-storage.png" data-title="Access and storage" data-caption="Check SSH, the Web UI and the card in use. Scroll down for the storage layout and reformat controls.">
    <div class="deneb-bezel">
      <img src="/images/screens/access-storage.png" width="320" height="240" alt="SSH off, Web UI on and microSD ready on partition 1" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Access and storage</h3>
    <p>Check SSH, the Web UI and the card in use. Scroll down for the storage layout and reformat controls.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/setup-welcome.png" data-title="Welcome to Deneb" data-caption="Setup starts here on the installed printer. Choose Language to switch languages or Next to check the microSD card.">
    <div class="deneb-bezel">
      <img src="/images/screens/setup-welcome.png" width="320" height="240" alt="First setup step with Language and Next buttons" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Welcome to Deneb</h3>
    <p>Setup starts here on the installed printer. Choose Language to switch languages or Next to check the microSD card.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/setup-ready.png" data-title="Print storage ready" data-caption="Leave the ready microSD card in place for print jobs and uploads. Tap Next to continue setup and review network access.">
    <div class="deneb-bezel">
      <img src="/images/screens/setup-ready.png" width="320" height="240" alt="Second setup step confirming that the microSD card is ready" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Print storage ready</h3>
    <p>Leave the ready microSD card in place for print jobs and uploads. Tap Next to continue setup and review network access.</p>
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
  <a class="deneb-zoom" href="/images/screens/setup-unsaved.png" data-title="Setup could not be saved" data-caption="Tap Try again to save setup. Continue once opens Status for this session. Setup may return on restart.">
    <div class="deneb-bezel">
      <img src="/images/screens/setup-unsaved.png" width="320" height="240" alt="Setup save warning with Continue once and Try again buttons" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Setup could not be saved</h3>
    <p>Tap Try again to save setup. Continue once opens Status for this session. Setup may return on restart.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/setup-card.png" data-title="First microSD card" data-caption="With the experimental formatter, leave the printer on and the card in place during the blank-card check. Reopen Print to check the result.">
    <div class="deneb-bezel">
      <img src="/images/screens/setup-card.png" width="320" height="240" alt="Setup checking the first card for automatic preparation" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>First microSD card</h3>
    <p>With the experimental formatter, leave the printer on and the card in place during the blank-card check. Reopen Print to check the result.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/replace-card.png" data-title="Replacement microSD card" data-caption="On builds with the formatter, Use as is keeps compatible files. Reformat microSD opens a separate warning.">
    <div class="deneb-bezel">
      <img src="/images/screens/replace-card.png" width="320" height="240" alt="Setup offering Reformat microSD and Use as is for a changed card" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Replacement microSD card</h3>
    <p>On builds with the formatter, Use as is keeps compatible files. Reformat microSD opens a separate warning.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/format-card.png" data-title="Review the card layout" data-caption="The experimental formatter shows the proposed split. Erase and format erases the entire card, including other files. Choose Cancel to leave it unchanged.">
    <div class="deneb-bezel">
      <img src="/images/screens/format-card.png" width="320" height="240" alt="Reformat warning with a sample split between data and logs and a red Erase and format button" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Review the card layout</h3>
    <p>The experimental formatter shows the proposed split. Erase and format erases the entire card, including other files. Choose Cancel to leave it unchanged.</p>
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
  <a class="deneb-zoom" href="/images/screens/nozzle-size.png" data-title="Nozzle Size" data-caption="Select the installed nozzle diameter.">
    <div class="deneb-bezel">
      <img src="/images/screens/nozzle-size.png" width="320" height="240" alt="Nozzle Size screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Nozzle Size</h3>
    <p>Select the installed nozzle diameter and tap Confirm to save. Cancel keeps the previous size.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/nozzle-confirm.png" data-title="Confirm nozzle size" data-caption="Check the diameter against the installed nozzle before you tap Confirm.">
    <div class="deneb-bezel">
      <img src="/images/screens/nozzle-confirm.png" width="320" height="240" alt="Confirmation of a change to a 0.6 mm nozzle" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Confirm nozzle size</h3>
    <p>Check the diameter against the installed nozzle before you tap Confirm.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/network.png" data-title="Network" data-caption="Use Set up Wi-Fi on the installed build or import settings from USB. Scroll down for Ethernet controls, Forget Wi-Fi and the Web certificate fingerprint.">
    <div class="deneb-bezel">
      <img src="/images/screens/network.png" width="320" height="240" alt="Network screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Network</h3>
    <p>Use Set up Wi-Fi on the installed build or import settings from USB. Scroll down for Ethernet controls, Forget Wi-Fi and the Web certificate fingerprint. Compare the SHA-256 fingerprint with the one in your browser on your first visit.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/wifi-keyboard.png" data-title="Wi-Fi password" data-caption="Enter the password for the network you named. Tap the check mark to review the connection settings.">
    <div class="deneb-bezel">
      <img src="/images/screens/wifi-keyboard.png" width="320" height="240" alt="On-screen password keyboard with masked characters, a cancel button and a check mark" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Wi-Fi password</h3>
    <p>Enter the password for the network you named. Tap the check mark to review the connection settings.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/wifi-save.png" data-title="Save Wi-Fi" data-caption="Check the network name and choose the security mode used by your network. Saving replaces the previous network.">
    <div class="deneb-bezel">
      <img src="/images/screens/wifi-save.png" width="320" height="240" alt="Sample network Studio Wi-Fi with separate Save WPA2 and Save WPA3 buttons" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Save Wi-Fi</h3>
    <p>Check the network name and choose the security mode used by your network. Saving replaces the previous network.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/wifi-forget.png" data-title="Forget Wi-Fi" data-caption="Forget Wi-Fi turns Wi-Fi off and removes the saved network and password. To keep them, cancel and use the Wi-Fi switch instead.">
    <div class="deneb-bezel">
      <img src="/images/screens/wifi-forget.png" width="320" height="240" alt="Confirmation before deleting Studio Wi-Fi from the printer" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Forget Wi-Fi</h3>
    <p>Forget Wi-Fi turns Wi-Fi off and removes the saved network and password. To keep them, cancel and use the Wi-Fi switch instead.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/digital-factory.png" data-title="Digital Factory" data-caption="Tap Connect and enter the PIN in Digital Factory. Retry connection requests another connection without first removing the saved pairing.">
    <div class="deneb-bezel">
      <img src="/images/screens/digital-factory.png" width="320" height="240" alt="Digital Factory screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Digital Factory</h3>
    <p>Sign in to Digital Factory, tap Connect on the printer and enter the PIN in your account. Wait for Connected. If the code expires or you see Request unconfirmed, check the network and the latest status. Retry connection requests another connection without first removing the saved pairing.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/digital-factory-pin.png" data-title="Pair Digital Factory" data-caption="Enter the PIN shown on your own printer in Digital Factory. The example code here is fictitious.">
    <div class="deneb-bezel">
      <img src="/images/screens/digital-factory-pin.png" width="320" height="240" alt="Digital Factory showing an example pairing PIN" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Pair Digital Factory</h3>
    <p>Enter the PIN shown on your own printer in Digital Factory. The example code here is fictitious.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/digital-factory-timeout.png" data-title="Unconfirmed request" data-caption="Check the network and the latest report before you retry. A late reply can still change the status.">
    <div class="deneb-bezel">
      <img src="/images/screens/digital-factory-timeout.png" width="320" height="240" alt="Digital Factory with Request unconfirmed and Retry connection" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Unconfirmed request</h3>
    <p>Check the network and the latest report before you retry. A late reply can still change the status.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/digital-factory-retry.png" data-title="Retry connection" data-caption="Retry connection keeps the saved pairing while requesting another connection.">
    <div class="deneb-bezel">
      <img src="/images/screens/digital-factory-retry.png" width="320" height="240" alt="Digital Factory reconnecting with Retry connection and Disconnect controls" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Retry connection</h3>
    <p>Retry connection keeps the saved pairing while requesting another connection.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/digital-factory-no-link.png" data-title="Connector stopped" data-caption="Home shows No live link, but the last report still says Connected. Retry connection keeps the saved pairing. If the link has already come back, the retry leaves it connected.">
    <div class="deneb-bezel">
      <img src="/images/screens/digital-factory-no-link.png" width="320" height="240" alt="Digital Factory with Connected as the last report and Retry connection available" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Connector stopped</h3>
    <p>Home shows No live link, but the last report still says Connected. Retry connection keeps the saved pairing. If the link has already come back, the retry leaves it connected.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/digital-factory-disconnect.png" data-title="Disconnect Digital Factory" data-caption="Tap Disconnect to confirm that you want to end the pairing. Cancel keeps the existing pairing.">
    <div class="deneb-bezel">
      <img src="/images/screens/digital-factory-disconnect.png" width="320" height="240" alt="End cloud pairing confirmation with Disconnect and Cancel buttons" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Disconnect Digital Factory</h3>
    <p>Tap Disconnect above Cancel to confirm. If the status changes, tap Cancel and check the latest report.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/frame-lighting.png" data-title="Frame Lighting" data-caption="Turn the frame light on or off and drag brightness.">
    <div class="deneb-bezel">
      <img src="/images/screens/frame-lighting.png" width="320" height="240" alt="Frame Lighting screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Frame Lighting</h3>
    <p>Drag to adjust brightness. If the light or save is unconfirmed, neither button is highlighted. Check the lamp, then choose On or Off to apply the slider value.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/factory-reset.png" data-title="Factory Reset" data-caption="The warning names what a reset would erase. Erase and reset is disabled in current images.">
    <div class="deneb-bezel">
      <img src="/images/screens/factory-reset.png" width="320" height="240" alt="Factory Reset screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Factory Reset</h3>
    <p>The warning names what a reset would erase. Erase and reset is disabled in current images.</p>
    <p>If a test build reports <strong>Reset incomplete</strong> or <strong>Maintenance incomplete</strong>, stop and request service. Prints and uploads stay blocked even if the touchscreen restarts. Restarting the printer clears the block but cannot undo a partial reset.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/about.png" data-title="About Deneb" data-caption="Check the full build version and platform. Test versions begin with 0.0.0-test+ and show the build commit. The example uses zeros.">
    <div class="deneb-bezel">
      <img src="/images/screens/about.png" width="320" height="240" alt="About Deneb screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>About Deneb</h3>
    <p>Open Settings → About Deneb to see the full Deneb version, OpenWrt release and running Linux version. Long build names move to a second line. The interactive preview says Deneb RAM.</p>
    <p>Test builds show <code>0.0.0-test+</code> followed by the commit. This example uses zeros. Test builds never count as newer than a release such as 1.2.3.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/printer-id.png" data-title="Printer ID" data-caption="Scroll down in About Deneb. When the printer has a valid UUID, the QR code contains the same ID printed above it.">
    <div class="deneb-bezel">
      <img src="/images/screens/printer-id.png" width="320" height="240" alt="Example printer UUID and its matching QR code on the About Deneb screen" loading="lazy">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Printer ID</h3>
    <p>Swipe up in About Deneb for the printer ID and certifications. Scan the QR code to copy the UUID shown above it. A fallback network address appears as text only.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/error.png" data-title="Error" data-caption="Status shows the current fault, a suggested check and the controller message. A recognized report also shows its UltiMaker ER code.">
    <div class="deneb-bezel">
      <img src="/images/screens/error.png" width="320" height="240" alt="Error screen">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Error</h3>
    <p>Tap the fault on Status. Read the suggested check and scroll for the complete report. Recognized controller messages include the UltiMaker ER code. This example shows ER203 for an invalid bed temperature.</p>
    <p>The page updates if the report changes. Status lost means the printer state is unknown. Even if no fault is reported, check the printer and job before use. OK closes the page without clearing a fault or resuming a print.</p>
  </div>
</article>
<article class="deneb-screen" data-category="settings">
  <a class="deneb-zoom" href="/images/screens/firmware-updated.png" data-title="Firmware updated" data-caption="Shown once on the first start of a new Deneb version, with the previous version. Not shown after first installation or factory reset.">
    <div class="deneb-bezel">
      <img src="/images/screens/firmware-updated.png" width="320" height="240" alt="Firmware updated notice">
      <div class="deneb-bezel-bar"><span>UM2C · 320×240</span><span class="deneb-bezel-led" aria-hidden="true"></span></div>
    </div>
    <span class="deneb-zoom-hint" aria-hidden="true">Zoom 2×</span>
  </a>
  <div class="deneb-screen-body">
    <span class="deneb-screen-cat">Settings &amp; System</span>
    <h3>Firmware updated</h3>
    <p>Shown once on the first start of a new Deneb version, with the previous version. Not shown after first installation or factory reset.</p>
  </div>
</article>
</div>

<p class="deneb-empty-state" data-screen-empty hidden>No examples match that filter. Try clearing the search box or switching to All.</p>

## Idle display

On the installed image, **Home** and **Status** dim in three steps
after one, two and three idle minutes. The first touch wakes the screen
without pressing a button. Printing, heating, a fault or a lost connection
restores full brightness. The effect changes the displayed colors and
leaves the backlight on.

## Compared with stock

Stock menus were tap-only. Deneb adds swipe scrolling and drag sliders, puts
Status, Manual Control, and Temperature on the home menu, and supports
network setup on the installed touchscreen or from USB. Update Firmware
can scan a USB drive and report refused files. See
[Installing Deneb](/docs/quick-start/) for the current installation options.

## Checking a slow touchscreen

On a development image with console access, run `logread -e deneb-ui`.
The system log reports a page change, redraw, status poll or printer
command that takes 250 ms or longer. Each type can appear once per
minute. A slow command warning describes a delay. Check the printer's
status before repeating an action.

The touchscreen also samples its resident memory (RSS) once a minute.
It reports growth of at least 1 MiB since the first sample or the last
report. Loading a print preview can increase memory use. A single
warning does not establish a leak.
These warnings contain only the activity and measurements. They stay
out of the USB summary and never restart the interface or stop a print.
If the system log is too busy to accept a warning, the touchscreen
drops that warning instead of waiting, so a missing line does not
prove that nothing was slow.

## Network from the panel

On the installed developer build, finish initial setup and open **Settings
→ Network → Set up Wi-Fi**. The [touchscreen Wi-Fi guide](/docs/wifi-setup/#set-up-wi-fi-on-the-touchscreen)
explains how to enter the name and password and confirm WPA2 or WPA3.
This has computer tests only. Network settings are read-only in RAM preview.

You can still import [Wi-Fi](/docs/wifi-setup/) and
[Ethernet](/docs/ethernet-setup/) settings from USB.
If time sync fails to restart after a [Wi-Fi import](/images/screens/wifi-time-sync.png)
or [Ethernet import](/images/screens/ethernet-time-sync.png), the printer has
saved the network settings. Restart the printer when idle to retry time sync.
