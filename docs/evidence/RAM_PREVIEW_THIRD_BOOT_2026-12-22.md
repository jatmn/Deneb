# Third printer check on the wired RAM preview, 2026-12-22

**TARGET · PARTIAL** on one UltiMaker 2+ Connect, for a RAM boot only.
This is the third printer run of 2026-12-22. It covers what the
[second run](RAM_PREVIEW_FOLLOWUP_2026-12-22.md#not-covered) left open
and a RAM boot can reach:

- The start-up time of the USB identity helper on the first scan after
  a boot ([issue 666](https://github.com/jatmn/Deneb/issues/666)).
- The two fixes of
  [pull request 676](https://github.com/jatmn/Deneb/pull/676): the
  message when the Web UI is refused because the clock is not set
  ([issue 673](https://github.com/jatmn/Deneb/issues/673)), and the
  apostrophe in French
  ([issue 674](https://github.com/jatmn/Deneb/issues/674)).
- **Run checks** done by hand in a language other than English.

All of it passed. What is still open is listed
[at the end](#not-covered).

There was no flash write, heating, motion, print or change to network
settings. Times are UTC on 2026-12-22. Console logs, panel captures and
addresses stay private.

## Build and boot

The [wired preview build](https://github.com/jatmn/Deneb/actions/runs/51136056702)
used `main` at `102e1df5e7ed46d19347583ffcc2847d0df6f2c4`. The RAM image
is 11,090,873 bytes with SHA-256
`f440a39c6898a470ee1cd99762475091112c943cf9f91c02c596f16d7567cea6`. Its
`build-info.json` names version `0.0.0-test+102e1df5e7ed`, and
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
| 4 KiB test load | 11 reports of `0x1000` |
| Full image load at `0x80000000`, 470 s | 8 reports of `0xa93bb9` (11,090,873 bytes) |
| CRC-32 query 1 over that range | One eight-digit field, `40488889`, matching the host CRC-32 |

The reply to the single `usb stop` matched the
[calibrated pattern](../../image/stock-ram/stop-reply.ere). After
`go 0x80000000`, Linux 6.12.112 reported board `ultimaker,um2-connect`
and version `0.0.0-test+102e1df5e7ed`. The print service and the
touchscreen program ran. The Web UI, SSH and the name service did not,
and no storage was mounted.

Available memory was 67,892 kB at the first console check and 67,600 kB
25 minutes after start, after every check below. The kernel log held no
out-of-memory, fault or panic line.

## How the screens were read

The owner handled the stick, the reset button and the network cable and
did **Run checks** by hand. Everything else was done from the root
console with [the two tools](../TOUCHSCREEN_CONSOLE_TESTING.md). 127
captures were taken in 18 console runs and the host tool decoded every
one.

One run ended early. Its first command held two taps, a drag and a
capture and took longer than the 8 seconds the runner was given, so the
runner stopped before the next command. The command itself had run. The
next run started with a capture, which showed the expected screen. No
tap landed on a screen it was not meant for, with one exception: the
last tap of the setup pages arrived when Home was already showing and
touched its **Run checks** button. The check did not start, and its log
has no entry for that moment.

## TARGET · Helper start-up on the first USB scan (issue 666)

**Maintenance → Update Firmware** was opened 203 seconds after start.
No helper process existed. **Scan USB** was then tapped. A console loop
listed the touchscreen program's processes about every 0.14 seconds,
with their state, processor time and start time. The kernel counts
those in steps of 10 ms.

| Moment, seconds after start | Observation |
| --- | --- |
| 228.14 | The tap command began |
| 228.66 | The identity helper started. First sample: running |
| 228.90 | Next sample: helper asleep, waiting for a request. It had used 50 ms of processor time |
| 228.97 | The scan process started. It gets the drive's identity as an argument, so the helper's answer had arrived by then |
| 236.0 to 236.1 | The scan process ended, about 7.1 s after its start |
| Capture after the loop | "USB install files 1" and the warning that UltiMaker firmware was found |

The helper's answer had arrived at most 0.31 s after the helper started.
The samples do not say when in that time it was sent. The helper was
asleep at the sample 0.24 s after its start and had used 50 ms of
processor time by then. The sampling loop and the screen were using the
processor at the same time, so the helper alone is faster:

| Helper run from the idle console | Time |
| --- | --- |
| `deneb-ui --usb-identity` with no socket, five runs | 0.06 s each, of which 0.05 to 0.06 s processor time |
| The same, ten runs in a row | 0.69 s in total |

With no socket the helper leaves at its first read, so this is the time
to start the program and reach the request loop.

The code before [pull request 671](https://github.com/jatmn/Deneb/pull/671)
waited 10 ms and tried once more at the next refresh of the page. The
page refreshes every 250 ms, so the second try came between 0 and
250 ms after the tap, depending on when the tap fell. A helper that had
not answered by then was replaced. On this printer the first helper
needed about 0.06 s when nothing else ran, and during a first scan its
answer was in use 0.31 s after its start at the latest. A helper that
slow can miss the old second try, which fits the failure of round 1. It
does not prove it: the old code was not run again.

The first scan after boot ended with the result, as in the second run.

## TARGET · The Web UI switch when the clock is not set (issue 673)

The cable was out from before the reboot until 14 minutes after the
start. The clock read 1970 at every check in that time. The newest file
under `/etc` was 35 seconds after the start of 1970.

**Web UI** on **Settings → Access and storage** was tapped four times
with the cable out, once in each of four languages.

| Language | Text under the button |
| --- | --- |
| English | "The clock is not set. Connect a network that provides the time, then try again." |
| Français | "L'horloge n'est pas réglée. Connectez un réseau qui fournit l'heure, puis réessayez." |
| 简体中文 | "时钟未设置。请连接提供时间的网络，然后重试。" |
| Nederlands | "De klok is niet ingesteld. Verbind een netwerk dat de tijd levert en probeer het opnieuw." |

Each text fitted in two lines or fewer and nothing was cut off. The two
Chinese characters that pull request 676 added to the font were drawn.
After each tap the button stayed at its "off" text, no Web process ran,
nothing listened on the network and `/etc/deneb/tls` held no
certificate.

The owner then put the cable back. The link came up 872.1 s after
start. The clock was correct at the first check after that, at 886.0 s.
One more tap switched the Web UI on: the message went away, the two Web
processes ran and only TCP port 443 listened. A further tap switched it
off again, and the processes and the listener were gone.

German, Pirate English and L33T English were not opened for this text.
The certificate was not read again and no browser was used; the
[second run](RAM_PREVIEW_FOLLOWUP_2026-12-22.md#target--a-boot-with-no-network-time)
did both.

## TARGET · The apostrophe in French (issue 674)

In French, **Maintenance → Diagnostic** now shows "Enregistrer les
températures et l'état sur USB" with no gap after the apostrophe. The
French clock message above has three apostrophes and all are drawn at
normal width. Other French screens were not opened again.

## TARGET · Run checks by hand in Dutch

The screen was set to Nederlands. A console tap started the check and
the owner did the steps by hand, twice.

The first try ended without a result. After the five touches the screen
asked for a brief press of the physical reset button, and the on-screen
**Terug naar status** (Back to status) button was touched instead. That
closed the check, as the button is meant to.

The second try passed.

| Step | Result |
| --- | --- |
| Controller link | Passed |
| Touch | 5 of 5 within 15 px. Largest error 11 px across and 11 px down |
| Brief press of reset | 113 ms |
| Long hold of reset | 6,673 ms |
| Controller updates during the check | 39 |
| Sampling of the reset button | Longest gap between two samples 156 ms |
| End screen | "CONTROLE GESLAAGD", with the touch score, both reset times, "Verbinding OK" and 66 MiB free |

The captures of the passing run show the controller step, the touch
targets, the brief press, the hold with its progress bar and the end
screen. All were in Dutch and nothing was cut off. The prompt to release
the button fell between two captures and was not seen.

Two holds before the passing one were not accepted. The log gives them
6,516 ms and 6,133 ms. The screen asks to hold until it says to
release, and the hold counts only up to the last sample that saw the
button down, so a release a few milliseconds past 6.5 s can still be
too early. The logged time runs to the release and can be longer than
the counted time. This matches the code and is not filed as a defect.

In the first try the second touch was 19 px across and 16 px down from
its target. The check still went on to the next step. That try ended
before its score was shown.

## Return to stock

The Web UI was off, nothing was listening and no storage was mounted.
The owner removed the stick and approved the return. One reboot started
the installed 4.14.81 system, and all six flash hashes matched the
baseline at 19:26:37.

## Not covered

- **The old scan code on this printer.** The timing above makes the
  cause given in issue 666 likely. It was not reproduced.
- **A boot with no network time on the installed image.** There the Web
  service is enabled at boot and the switch only shows or hides the
  pages. What that service does with no network time and no certificate
  yet is not verified.
- **The clock message in German, Pirate English and L33T English**, and
  the other strings that used the typographic apostrophe.
- **Run checks by hand in the other five languages.**
- **A real loss of the link to the controller.**
- Touch accuracy, brightness and readability on the glass, except what
  **Run checks** measured.
- Everything that needs the installed image: rounds 2 and 3 of
  [issue 366](https://github.com/jatmn/Deneb/issues/366).
