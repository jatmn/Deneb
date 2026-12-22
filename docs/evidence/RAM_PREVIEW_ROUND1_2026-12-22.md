# Round 1 of the printer test list on the wired RAM preview, 2026-12-22

**TARGET · PARTIAL** on one UltiMaker 2+ Connect, for a RAM boot only.
This is the first printer run of the work merged between 2026-12-18 and
2026-12-21. It covers round 1 of
[issue 366](https://github.com/jatmn/Deneb/issues/366):

- Seven languages on setup, Home, the main menu, Settings, About and the
  firmware scan.
- Folders, same-named jobs and the slicer's time in **Print from USB**.
- Nozzle, material and the **Print mismatch** line for jobs made with
  [version 2 of the slicer profiles](SLICER_MATERIAL_NOZZLE_2026-12-18.md).
- The read-only Web pages from a browser, by keyboard only, and with the
  network cable pulled.

The round found three defects, filed as issues
[665](https://github.com/jatmn/Deneb/issues/665),
[666](https://github.com/jatmn/Deneb/issues/666) and
[667](https://github.com/jatmn/Deneb/issues/667). Four checks on the list
were [not covered](#not-covered).

There was no flash write, heating, motion, print or change to network
settings. Times are UTC on 2026-12-22. Console logs, panel captures,
browser captures and addresses stay private.

## Build and boot

The [wired preview build](https://github.com/jatmn/Deneb/actions/runs/50926277202)
used `main` at `08ceab7531fcf992a0dc1a2c4f93a51c7b737b09`. The RAM image
is 11,081,465 bytes with SHA-256
`e1c4278ce81d84435177c7649969ad4d0772a172ec08bfd8d894e3c11bfade66`. Its
build record, both copies of `build-info.json` and the package inventory
name version `0.0.0-test+08ceab7531fc`, and
`image/check-ramboot.sh --embedded-dtb --ethernet-ram` passed on it.

**HOST.** All 59 private pseudo-terminal cases of the runner passed with
this image's size and CRC-32 before the boot. The runner and its
captures stay private.

**TARGET.** Before the boot the installed 4.14.81 system matched all six
baseline flash hashes. The installed system fetched the image over the
LAN, wrote it to the FAT stick and read the same SHA-256 back. The owner
authorized one reboot, held reset and inserted the stick at the
bootloader prompt.

| Check | Complete fields from the calibrated decoder |
| --- | --- |
| 4 KiB test load | 12 reports of `0x1000` |
| Full image load at `0x80000000`, 464 s | 10 reports of `0xa916f9` (11,081,465 bytes) |
| CRC-32 query 1 over that range | One eight-digit field, `2d3109c0`, matching the host CRC-32 |

The reply to the single `usb stop` matched the
[calibrated pattern](../../image/stock-ram/stop-reply.ere). After
`go 0x80000000`, Linux 6.12.112 reported board `ultimaker,um2-connect`
and version `0.0.0-test+08ceab7531fc`. The print service and the
touchscreen program ran. The Web UI, SSH and the name service did not,
and no storage was mounted. As on the earlier boots, the runner's last
step did not recognise the shell prompt and a separate console check
confirmed the kernel.

The clock was already set from the network at the first console check,
46 seconds after start. Available memory was 67,792 kB then and
67,876 kB after 109 minutes and every check below.

## Files on the stick

No job was meant to run, so each job file is a copy of a slicer export
with every line that is not a comment removed. The exports are four of
the 33 files of the
[version 2 host runs](SLICER_MATERIAL_NOZZLE_2026-12-18.md): the same
20 mm cube from PrusaSlicer 2.9.2 and OrcaSlicer 2.5.4 with the
repository's profiles. The review reader built on the host returned the
expected nozzle and material for each copy and failed a deliberately
wrong expectation.

| File on the stick | Source | Bytes | SHA-256 |
| --- | --- | --- | --- |
| `R1/A/Bracket.gcode` | PrusaSlicer, 0.4 mm, PLA | 17,757 | `b2595ce6b8457e53f3dbd45abea67e8c117b15f289f527c293028e541b0429d6` |
| `R1/B/Bracket.gcode` | OrcaSlicer, 0.4 mm, PETG | 37,205 | `20810c687b0eefdee5a0c2681c9bc143a539fc986b94fdfe2fcbb0fae2bfc18e` |
| `R1/Macro Lens Cap.gcode` | PrusaSlicer, 0.8 mm, PLA | 17,618 | `08b3b2976aac8ccc271783a9c57da3bc7991f48bdd59a4a69a0809a12eaa505f` |
| `R1/No material.gcode` | PrusaSlicer, 0.4 mm, ASA | 17,721 | `9c468ad369835a1f7c27100ead60c7867b2b22aa2940a387cb55bc3ca4c2fd53` |
| `R1/MOVE_BUILDPLATE_DOWN.ufp` | A ZIP archive with one comment-only file | 188 | `ffd0f3050eff5d39b53c0af9a1e7cdd30fedca35cde4dd1c7e2d6d8544bfc7fa` |

The installed firmware received the five files over the console, checked
each SHA-256 in RAM, wrote them into a new folder and matched all five
again on readback. The stick already held the eight job files of the
[December 18 boot](SLICER_PREVIEW_MATERIAL_RAM_2026-12-18.md#files-on-the-stick),
earlier RAM images and the `System Volume Information` folder that
Windows creates.

## How the screens were read

The owner approved the session, handled the stick, the reset button and
the network cable, and looked at two screens. Everything else was done
from the root console with
[`tools/panel-touch.sh`](../../tools/panel-touch.sh) and
[`tools/panel-capture.sh`](../../tools/panel-capture.sh), as
[the method](../TOUCHSCREEN_CONSOLE_TESTING.md) describes. This is the
first run of both tools on a printer.

- The 32 lines of the helper were sent one at a time. The first tap put
  the touch marker where it was aimed.
- 190 captures were taken in 48 console runs. The host tool decoded
  every one of them.
- A drag takes about four seconds and a capture about five. One run
  stopped on the host's own time limit because a line held two drags and
  a capture. The printer finished the line.

**One sequence went wrong.** A scripted run of 14 steps assumed that the
main menu kept its scroll position. A language change earlier in the
same run had rebuilt the menu at the top, so the tap meant for
**Maintenance** opened **Temperature**, and the two taps meant for
**Update Firmware** and **Scan USB** landed on that page. The RAM
preview shows it read-only. Both targets were 0 °C before and after, and
nothing was commanded. Every later run captured the screen after each
step and was checked before the next run. The method already asks for
that.

## TARGET · Languages

Each of the seven languages was chosen from the language list and these
screens were captured: the three setup pages, Home, the main menu at
both scroll positions, Settings at all three, About, Maintenance,
**Update Firmware** before, during and after a scan.

| Language | Text drawn, no empty boxes | Nothing cut off or overlapping | Stays English |
| --- | --- | --- | --- |
| English | Yes | Yes | |
| Nederlands | Yes | Yes | Setup bodies 1 and 3, Home notice and **Run checks** |
| Deutsch | Yes | Yes | The same |
| Français | Yes | Yes | The same, and three lines on the **Access and storage** page |
| 简体中文 | Yes | Yes | The same |
| Pirate English | Yes | Yes | The same, and the Settings rows **Access and storage** and **Check for update** |
| L33T English | Yes | Yes | The same, and the same two Settings rows |

The owner looked at the Settings page on the glass in Chinese and in
French and answered "Looks right" to both: real characters, accents
drawn, no empty boxes, nothing cut off.

Most of the English text is written in the source and not in the
language files, nearly all of it in code that only the RAM preview and
the test images compile. The two Settings rows are entries that the
Pirate and L33T files leave in English.
[Issue 665](https://github.com/jatmn/Deneb/issues/665) lists the
strings. It also records that L33T English rewrites the names in the
language list, which no other language does.

One capture in Chinese, taken three seconds after a scan was started,
shows the result text half drawn over the previous line. The capture six
seconds later is clean. The framebuffer was read while the page was
being redrawn.

## TARGET · About

**Settings → About** showed **Deneb RAM**, `0.0.0-test+08ceab7531fc`,
OpenWrt 25.12.6 and Linux 6.12.112 in every language. The whole version
fits on the first line next to the name. Two captures four seconds apart
are identical, so the version no longer scrolls.

## TARGET · Firmware scan

**Maintenance → Update Firmware** showed the version, the hint and the
amber notice that installation is disabled. **Scan USB** was tapped once
in each language.

- The first scan after boot showed **USB scan incomplete** at once, and
  still did five seconds later. A second tap minutes later gave the
  result below, and so did the first tap in each of the six other
  languages. [Issue 666](https://github.com/jatmn/Deneb/issues/666)
  records this with a likely cause that was not measured.
- The result was **USB install files 1**, with the red warning that
  UltiMaker firmware was found and is not available on this test image.
  The count line and the warning were translated in all seven languages.
  The warning took two lines in each and stayed clear of the button.
- The page has no install button in the RAM preview.

## TARGET · USB folders and job review

**Print from USB** listed the top folder of the stick: the
`System Volume Information` folder, the eight job files of the December
18 boot and the folder `R1`. The image files on the stick were not
listed. A hidden Windows folder should not be listed either:
[issue 667](https://github.com/jatmn/Deneb/issues/667).

`R1` opened and showed a row to go up, the folders `A` and `B`,
`Macro Lens Cap.gcode` and `No material.gcode`. The list ended there.
`MOVE_BUILDPLATE_DOWN.ufp` was not listed. Each folder opened, showed
its one `Bracket.gcode`, and the row at the top went back up.

| Review opened for | Path shown | Time shown | Slicer's own estimate | Installed | File requires | Mismatch line |
| --- | --- | --- | --- | --- | --- | --- |
| `Bracket.gcode` in `A` | `R1/A/Bracket.gcode` | ~0:08:58 | 8m 58s | Generic PLA / 0.4 | Generic PLA / 0.4 | No |
| `Bracket.gcode` in `B` | `R1/B/Bracket.gcode` | ~0:16:09 | 16m 9s | Generic PLA / 0.4 | Generic PETG / 0.4, amber | **Print mismatch** |
| `Macro Lens Cap.gcode` | `R1/Macro Lens Cap.gcode` | ~0:05:47 | 5m 47s | Generic PLA / 0.4 | Generic PLA / 0.8, amber | **Print mismatch** |
| `No material.gcode` | `R1/No material.gcode` | ~0:08:58 | 8m 58s | Generic PLA / 0.4 | Unknown / 0.4 | No |

The two same-named jobs kept their own paths, times and materials. The
ASA job states no material, as the profiles intend for a type Deneb does
not list. All four showed **No preview**: the exports carry no
thumbnail. The review has no **Start Print** button in the RAM preview.

## TARGET · Web pages from a browser

The Web UI was switched on with a console tap on
**Settings → Access and storage**. Only TCP port 443 was then listening,
and SSH and the name service stayed off.

A headless Chromium on the build machine, driven by Playwright over the
LAN, was the client. The certificate the printer presented was first
compared with the one printed on the console and was identical. The
connection used TLS 1.3. The browser sent only `GET` requests: the page,
five scripts, one style sheet, the version, the English text and the
event stream. All returned 200.

| Check | Result |
| --- | --- |
| First Tab on a fresh page | Focus on the **Skip to content** button |
| Enter on that button | Focus on the page content |
| Tab order | Skip button, **Status**, **About**, then out of the page. The preview offers no other page. |
| Enter on **About**, reached by Tab | Address `#/about`, focus on the page content, tab title "About · Deneb", heading "About" |
| Enter on **Status**, reached by Tab | Tab title "Status · Deneb", heading "Status", focus on the page content |
| An address that names no page | Status shown, title "Status · Deneb" |
| **About**, motion controller | M115 reply "Partial", firmware "Apr 4 2022 13:13:25", machine type "--", PCB ID 4 |

This is the first record of a printer's own controller supplying the
values on that page.

While the browser loaded the page, the Web server logged once that it
had reached its connection limit and accepted connections again within
the same second. The page loaded completely.

## TARGET · Network cable

With the browser on **Status** and readings changing every few seconds,
the owner pulled the printer's network cable and put it back.

| Time | Browser |
| --- | --- |
| 02:08:42 | Last live reading: nozzle 26.6 °C, bed 23.8 °C |
| 02:08:52 | Progress, both temperatures and all three positions show `--`. The badge says OFFLINE and the link "Live status unavailable. Check the printer before retrying." is shown |
| 02:08:54 | The Status cards are hidden. Only the link remains |
| 02:09:14 | Status is back with live readings: nozzle 26.8 °C, bed 23.8 °C |

No old reading stayed on the page during the outage. The printer got the
same address again and the Web UI was still on.

## Return to stock

The Web UI was switched off with a console tap. The Web processes ended
and nothing was listening. The owner removed the stick and approved the
return. One reboot started the installed 4.14.81 system, and all six
flash hashes matched the baseline.

## Not covered

- **Printer name and Digital Factory label on Home.** The RAM preview
  does not compile that part of Home, so this check belongs to the
  installed image.
- **Web About clearing the controller values when the link to the
  controller drops.** The link to the controller was not interrupted.
- **A boot with no network time.** The cable was in at boot and the
  clock was set.
- **Run checks**, Network, Diagnostics and Material were not opened.
- Touch accuracy, brightness and readability on the glass, except for
  the two screens the owner looked at.
- Everything that needs the installed image: rounds 2 and 3 of
  [issue 366](https://github.com/jatmn/Deneb/issues/366).
