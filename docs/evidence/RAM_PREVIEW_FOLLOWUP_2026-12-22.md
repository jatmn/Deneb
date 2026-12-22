# Follow-up printer check on the wired RAM preview, 2026-12-22

**TARGET · PARTIAL** on one UltiMaker 2+ Connect, for a RAM boot only.
This is the second printer run of 2026-12-22. It checks the three fixes
of [pull request 671](https://github.com/jatmn/Deneb/pull/671) and the
checks that [round 1](RAM_PREVIEW_ROUND1_2026-12-22.md#not-covered) left
open and a RAM boot can reach:

- The screens that stayed English, in all seven languages
  ([issue 665](https://github.com/jatmn/Deneb/issues/665)).
- The first **Scan USB** after a boot
  ([issue 666](https://github.com/jatmn/Deneb/issues/666)).
- The hidden Windows folder in **Print from USB**
  ([issue 667](https://github.com/jatmn/Deneb/issues/667)).
- **Run checks**, Network, Diagnostics and Material.
- A boot with no network time.
- Web About when the print service stops.

All three fixes held. The run found two new defects, filed as issues
[673](https://github.com/jatmn/Deneb/issues/673) and
[674](https://github.com/jatmn/Deneb/issues/674). What it still leaves
open is listed [at the end](#not-covered).

There was no flash write, heating, motion, print or change to network
settings. Times are UTC on 2026-12-22. Console logs, panel captures,
browser captures and addresses stay private.

## Build and boot

The [wired preview build](https://github.com/jatmn/Deneb/actions/runs/51000853576)
used `main` at `6b41849a5193f05e9b33a73ec17d96612411982f`. The RAM image
is 11,090,937 bytes with SHA-256
`dce6cf8099b5ee0834a3cbe69c327289e7d20a8f259e906a2eb3bca0dcd90224`. Its
build record and `build-info.json` name version
`0.0.0-test+6b41849a5193`, and
`image/check-ramboot.sh --embedded-dtb --ethernet-ram` passed on it.

**HOST.** All 59 private pseudo-terminal cases of the runner passed with
this image's size and CRC-32 before the boot.

**TARGET.** Before the boot the installed 4.14.81 system matched all six
baseline flash hashes. The installed system fetched the image over the
LAN, wrote it to the FAT stick and read the same SHA-256 back. The owner
authorized one reboot, removed the stick and the network cable, held
reset and inserted the stick at the bootloader prompt.

| Check | Complete fields from the calibrated decoder |
| --- | --- |
| 4 KiB test load | 7 reports of `0x1000` |
| Full image load at `0x80000000`, 463 s | 5 reports of `0xa93bf9` (11,090,937 bytes) |
| CRC-32 query 2 over that range | One eight-digit field, `d80e1fa9`, matching the host CRC-32. Query 1 returned no complete field |

The reply to the single `usb stop` matched the
[calibrated pattern](../../image/stock-ram/stop-reply.ere). After
`go 0x80000000`, Linux 6.12.112 reported board `ultimaker,um2-connect`
and version `0.0.0-test+6b41849a5193`. This time the runner's last step
recognised the shell. The print service and the touchscreen program ran.
The Web UI, SSH and the name service did not, and no storage was
mounted.

Available memory was 68,416 kB at the first console check and 67,960 kB
after 49 minutes and every check below.

The stick held what it held [after round 1](RAM_PREVIEW_ROUND1_2026-12-22.md#files-on-the-stick).
No test file was added.

## How the screens were read

As in round 1, the owner handled the stick, the reset button and the
network cable, and everything else was done from the root console with
[the two tools](../TOUCHSCREEN_CONSOLE_TESTING.md). 258 captures were
taken in 43 console runs and the host tool decoded every one. Each run
was checked on its captures before the next one started. No tap landed
on a screen it was not meant for.

The owner did **Run checks** by hand, because its touch step does not
accept a tap from the console (see [below](#target--run-checks)).

## TARGET · A boot with no network time

The cable was out from before the reboot until 13 minutes after the
start.

| Observation | Result |
| --- | --- |
| Clock at the first console check | `1970-01-01T00:01:42Z` |
| Newest file under `/etc` | 35 seconds after the start of 1970 |
| Clock nine minutes after start | Still 1970 |
| **Web UI** tapped on **Access and storage** | No certificate: `/etc/deneb/tls` was created and stayed empty. No Web process and no listener |
| Text on the screen | "Outcome unknown. Check settings before retrying." The button stayed at "Off - tap to turn on" |
| Cable back in | Link up at 787.6 s after start, an address by DHCP in the same second, clock correct by 800 s |
| **Web UI** tapped again | On. Only TCP port 443 listening. Certificate valid from 14:58:03 on 2026-12-22 for 3,650 days |

The refusal is the intended one: the generator makes no certificate
while the clock reads before 2025. Two things are not as the documents
describe them. The message does not name the clock, and the
[HTTPS record](WEB_HTTPS_ROUTES_2026-12-14.md) expected `sysfixtime` to
raise the clock to about the build date. On a RAM boot the files carry
no build time, so it does not.
[Issue 673](https://github.com/jatmn/Deneb/issues/673) records both. The
installed image was not checked.

**Settings → Network** showed the SHA-256 fingerprint of the Web UI
certificate. It was the same as the fingerprint computed on the build
machine from the certificate printed on the console, and the browser
below was presented that same certificate.

## TARGET · First USB scan after boot (issue 666)

**Maintenance → Update Firmware → Scan USB** was tapped 428 seconds
after start. The touchscreen had not used the stick before that. A
console loop
recorded when the screen changed.

| Scan | "Scanning USB…" shown | Result |
| --- | --- | --- |
| First after boot | More than 5.0 s. The loop ended before the result | "USB install files 1" and the warning that UltiMaker firmware was found |
| Second, 35 s later | 7.5 s | The same screen, identical in every pixel |

In round 1 the first scan ended with "USB scan incomplete". Here it
ended with the result. The time on the screen covers the whole scan,
reading the firmware file included. The start-up time of the identity
helper alone was not measured, so this run confirms the fix and not the
cause, and [issue 666](https://github.com/jatmn/Deneb/issues/666) stays
open for that one measurement.

## TARGET · Print from USB (issue 667)

The top folder listed `Preview.gcode`, `MISMATCH.gcode`,
`OS-NONE.gcode`, `OS-PNG.gcode`, `PS-NONE.gcode`, `PS-PNG.gcode`,
`PS-QOI.gcode`, `PS-WIDE.gcode` and the folder `R1`, and ended there.
`System Volume Information` was not listed. A read-only mount from the
console showed that the folder is still on the stick.

`R1` opened and showed the row to go up, the folders `A` and `B`,
`Macro Lens Cap.gcode` and `No material.gcode`, as in round 1.

## TARGET · Languages (issue 665)

In each of the six other languages these screens were captured: the
three setup pages, Settings at two scroll positions, **Access and
storage**, Network, the main menu, Home, the first prompt of **Run
checks** and its stop message, **Print from USB**, Material, **Set
Material**, Maintenance, **Update Firmware** after a scan and
Diagnostics. The English screens were captured during the other checks
on this page.

| Language | Text drawn, no empty boxes | Nothing cut off or overlapping | Stays English |
| --- | --- | --- | --- |
| English | Yes | Yes | |
| Nederlands | Yes | Yes | Nothing |
| Deutsch | Yes | Yes | Nothing |
| Français | Yes | Yes | Nothing. One apostrophe is drawn too wide, see below |
| 简体中文 | Yes | Yes | Nothing. The row "Reset Ethernet to DHCP" reads "Ethernet DHCP", as its language file has it |
| Pirate English | Yes | Yes | Nothing |
| L33T English | Yes | Yes | The firmware warning on **Update Firmware**. The L33T file keeps warnings and errors in plain English |

Product and file names stay as they are in every language, for example
Digital Factory, Air Manager and Generic PLA.

Every line that round 1 listed as English is now translated: setup
bodies 1 and 3, the Home notice, **Run checks**, the lines on **Access
and storage** and the two Settings rows in Pirate and L33T English. No
native speaker reviewed the wording.

**New defect.** In French, Diagnostics shows "et l’ état" with a gap as
wide as a letter after the apostrophe. The typographic apostrophe comes
from the Chinese font, which draws it wide. French text with the plain
apostrophe is drawn correctly.
[Issue 674](https://github.com/jatmn/Deneb/issues/674).

## TARGET · Run checks

A tap from the console opened the screen in every language and showed
the first prompt. In the six other languages a second console tap then
stopped the check with the heading and message that English words as
"CHECKS STOPPED" and "Check touch report". The touch step counts
fingers from the touch controller's own reports, which the console
helper does not send. That is the intended refusal, and it means this
screen needs a hand.

The owner then did the whole check by hand in English while the screen
was captured every few seconds.

| Step | Shown on the screen | Logged by the touchscreen program |
| --- | --- | --- |
| Touch 1/5 to 5/5 | "Tap the gold dot", "Lift fully before the next tap" | Five taps, largest error 15 px across and 14 px down, no miss |
| Reset 1/2 | "Tap reset briefly", "Use the physical button" | 130 ms |
| Reset 2/2 | "Hold reset until prompted", a bar and the time held | 6890 ms |
| Result | "CHECKS PASSED", touch 5/5 within 15 px, reset 130 ms / 6890 ms, link OK, 65 MiB available | Pass, 28 controller updates, longest sampling gap 157 ms |

The captures ran during the check and did not disturb it.

## TARGET · Network, Diagnostics and Material

Nothing was pressed on these three screens.

- **Network** showed the host name, "WiFi not configured", the wired
  address with "(DHCP)", the read-only notice, **Refresh**, four rows
  marked "Disabled in RAM preview" and the certificate fingerprint.
- **Diagnostics** showed the note about what the summary holds, "Air
  Manager: present" and "Build volume: 23 C". The buttons **Air Manager
  fan** and **Save summary to USB** were drawn disabled.
- **Material** showed two rows marked "Disabled in RAM preview" and
  **Set Material**. That page showed "Current material: Generic PLA",
  the brand Generic and the line "Storage unavailable. Check the card
  and wait for maintenance to finish." No material was chosen.

## TARGET · Web About when the print service stops

The controller could not be unplugged. As a stand-in, the print service
was stopped from the console for 21 seconds and started again, the same
start every boot does. A headless Chromium on the build machine had
**About** open over the LAN, after the same certificate comparison as in
round 1.

| Time | Motion controller on About | Badge |
| --- | --- | --- |
| 14:59:21 | M115 reply "Partial", firmware "Apr 4 2022 13:13:25", machine type "--", PCB ID 4 | IDLE |
| 14:59:34 | Print service stopped | |
| 14:59:39 | M115 reply "Offline", firmware, machine type and PCB ID all "--" | OFFLINE |
| 14:59:55 | Print service started | |
| 14:59:56 | M115 reply "Unknown", the other three "--" | IDLE |
| 14:59:59 | The values of 14:59:21 again | IDLE |

No old value stayed on the page while the service was down. Home on the
touchscreen showed live temperatures again afterwards. This is a stopped
service, not a lost cable to the controller: the path through the
service's own "controller unavailable" state was not produced.

## Return to stock

The Web UI was switched off with a console tap. The Web processes ended
and nothing was listening. The owner removed the stick and approved the
return. One reboot started the installed 4.14.81 system, and all six
flash hashes matched the baseline at 16:18:38.

## Not covered

- **The start-up time of the USB identity helper on the first scan.**
  [Issue 666](https://github.com/jatmn/Deneb/issues/666) asks for it.
  It needs a fresh boot, because only the first scan starts the helper
  cold.
- **A real loss of the link to the controller.** Only a stopped print
  service was checked.
- **A boot with no network time on the installed image.** See
  [issue 673](https://github.com/jatmn/Deneb/issues/673).
- **The other strings with the typographic apostrophe.** Only the
  French Diagnostics text was seen.
- **Run checks by hand in the other six languages.** Their later prompts
  were not seen on the printer.
- **About** on the touchscreen and the Web pages other than About were
  not opened again.
- Touch accuracy, brightness and readability on the glass, except what
  **Run checks** measured.
- Printer name and Digital Factory label on Home, and everything else
  that needs the installed image: rounds 2 and 3 of
  [issue 366](https://github.com/jatmn/Deneb/issues/366).
