# The installed image on an emulated printer

**HOST · 2026-12-24.** The installed image starts from an emulated flash
chip, drives UltiMaker's own controller firmware and prints from start to
finish. No printer was used. Nothing here shows that the image installs,
starts or prints on hardware.

## The emulated printer

- **Main board:** QEMU's `malta` machine with a 24KEc processor, 128 MB of
  memory, a 32 MB flash chip that holds the installed image, a microSD
  card and a USB drive. The image starts from its flash and keeps its
  settings there.
- **Controller:** UltiMaker's controller firmware 1.5.3 runs unmodified in
  [simavr](https://github.com/buserror/simavr) and talks to the image over
  the serial port. A model supplies the heaters, sensors, end switches and
  axes.
- **Panel:** taps go in through the kernel's input device. Pictures come
  from the framebuffer.

**Not covered:** the printer's bootloader, Wi-Fi, flash and card drivers,
the touch controller and real speed. The kernel has the same Linux version
as the image but is built for the emulated board. Programs, start-up
scripts, settings and Web server are those of the image.

## Network and access

Image `0.0.0-test+7b81f48a387b`: `main` at `702f450e` with pull requests
704 and 707 added before they were merged.

| Check | Result |
| --- | --- |
| Open ports, all 65,535 TCP and UDP ports over IPv4 and IPv6 | With SSH off: TCP 80 and 443 and UDP 5353, IPv4 only. With SSH on also TCP 22 on both. The two buses, 5555 and 5556, answer on the printer itself only |
| Route matrix, 108 routes | As documented before setup, with a Web password (no, valid, old and expired session) and in Open Access |
| 138 request probes in each state | Wrong origin or host, cross-site, oversized, chunked, traversal and malformed requests are refused |
| Session life | Valid after 29 days, refused after 30 days |
| Web sign-in limit | Five wrong passwords pause sign-in for 15 seconds |
| Pairing code | Works once. A new code cancels the old one. It ends after five minutes on the panel and at the API, and it is not in the log |
| SSH | Both switches, the password change and the length rule work. Wrong and empty passwords are refused. State, password and host key survive a restart, a power cut and an update |
| Certificate | Made at the first start. The panel shows the fingerprint that a client receives. A start without settings makes another one. TLS 1.3 only |
| **LAN request** badge | Appears within a second, still shown after 13 seconds, gone after 17 |
| Activity file | Mode 0600. All 80 records hold a time, decision, group and method, and no address |
| Diagnostics | The USB file and the HTTPS download held numbers only. Without a session the download is refused |

The run found that Digest sign-ins from Open Access outlived it, that an
imported printer name needed a restart and that the network state over the
API was always "not connected". All three are fixed
([718](https://github.com/jatmn/Deneb/issues/718),
[719](https://github.com/jatmn/Deneb/issues/719),
[721](https://github.com/jatmn/Deneb/issues/721)). Uploads that the saved
files list cannot show are now refused
([720](https://github.com/jatmn/Deneb/issues/720)).

After the route matrix the settings area held 736 KiB of 25 MiB and 62 MiB
of memory was available. The Web server used 1.9 MB of resident memory, the
API 3.7 MB, the touchscreen 4.1 MB, the print service 3.5 MB and name
discovery 0.8 MB.

## Update, reset and wrong files

- **Settings kept.** `sysupgrade` with the installer's arguments wrote the
  same version again. Name, language, nozzle, material, Wi-Fi, Web
  password, SSH, certificate, host key, sounds, print history and saved
  jobs were unchanged. Web sessions ended, as documented.
- **Settings not kept.** Everything returned to its default and the setup
  wizard opened. SSH was off. Files on the card stayed.
- **Wrong files.** The panel and the Web UI gave the same answer for a bad
  signature, a raw OpenWrt image, an old `.deneb` package, random data and
  a cut-off file. **Install** stayed disabled.
- **Factory reset** opens its page and refuses, because no image has a safe
  way to reset the controller's own settings.
- **Another version.** On 2026-12-25 two emulated printers went from
  `0.0.0-test+aa68ce217032` to `0.0.0-test+ad4363a0ed94`, built from
  `main` at `ad4363a0`. Every settings file and the certificate were
  identical afterwards. On one of them the print history, material profiles
  and saved jobs on the card were compared too, also identical. The panel
  showed **Firmware updated** with both versions. **Dismiss** removed the
  notice, and it did not return after a restart.
- **One failed attempt.** The first attempt at that update ended in a
  watchdog restart while the updater was moving itself to memory. It had
  written nothing, so the old version started again with its settings, and
  the second attempt worked. The same update then ran again and again on
  copies of the printer, most of them with a full file cache and two mounted
  USB drives. Of all 79 updates that began to close the programs, 78
  completed. The cause of the one restart is not known. Watch for it during
  the first updates on a printer.

The real **Install** button was not run. No image can use it yet.

## Long run

The same image ran for 4.55 hours in 30-minute cycles: prints, dashboards,
Cura polls, uploads, sign-ins and taps on the panel. The last three minutes
of each cycle were quiet, to compare like with like.

- **Jobs:** all 56 ended as asked. 28 completed, 11 completed after one or
  two pauses and 17 were stopped while heating, printing or paused.
- **Load:** 26,654 HTTP requests, 341 live status streams and 793 page
  changes on the panel. No service restarted and the panel never stalled.
- **Open files, sockets, processes and temporary files:** the same in every
  quiet period.

| Program | Private memory at the start | At the end | Highest | Growth per hour after warm-up |
| --- | ---: | ---: | ---: | ---: |
| Print service | 448 KiB | 420 KiB | 508 KiB | 10.0 ± 3.6 KiB |
| Touchscreen | 412 KiB | 440 KiB | 468 KiB | 5.2 ± 2.2 KiB |
| API | 332 KiB | 412 KiB | 440 KiB | 22.8 ± 3.8 KiB |
| Name discovery | 64 KiB | 64 KiB | 64 KiB | none |
| Web server | 512 KiB | 252 KiB | 784 KiB | none |

**Why the growth is not a leak:** a second run repeated one activity at a
time and counted live allocations inside the services. Message queues fill
once, after about 300 commands. Another 1,200 commands and 6,230 requests
then added nothing. Growth below a few KiB per hour cannot be ruled out.

The run found these faults, which are fixed in later images unless noted:

- Pause was offered but refused while the nozzle heated up after Resume
  ([771](https://github.com/jatmn/Deneb/issues/771)).
- Deleting a saved job on an idle printer usually failed
  ([762](https://github.com/jatmn/Deneb/pull/762)).
- A stopped print lost its name in the history
  ([773](https://github.com/jatmn/Deneb/issues/773)).
- Notes about the connection limit filled more than half of the system log
  ([775](https://github.com/jatmn/Deneb/issues/775)).

## A slow memory card

A microSD card can take seconds to confirm a write. The service used to save
the print record on the thread that feeds the controller, so the print waited
for the card ([780](https://github.com/jatmn/Deneb/issues/780)). For this check
each confirmation took 1.5 or 4 seconds longer. Both services printed the same
file of 2.4 minutes, before the fix and with its revision `f88d2312`:

| | 1.5 s, before | 1.5 s, after | 4 s, before | 4 s, after |
| --- | ---: | ---: | ---: | ---: |
| Longest time without a new status | 4.0 s | 1.0 s | 8.9 s | 1.0 s |
| Longest stop of the head during the moves | 1.0 s | 1.0 s | 11.0 s | 1.0 s |
| From **Stop** to the plate question | 2.6 s | 1.2 s | 5.1 s | 1.4 s |
| Confirmations that held up the print | all 13 | none of 14 | all 16 | none of 14 |

Pause took 13 to 15 seconds in all four runs, because the moves that are
already planned and the way to the parking place come first. A slow card still
delays a save, so an interrupted print can show less progress than it had.

## Prints and panel

Every function of the
[comparison with UltiMaker firmware](../STOCK_UI_COVERAGE.md) that the
emulated printer can show was used by taps on the panel, files on a USB
drive and uploads like Cura's. The rows marked **emulated** there passed.
This list adds what no other record holds. The image was
`0.0.0-test+aa68ce217032`, which is `main` at `09c1e60c` with pull requests
785 and 786 before their last changes. The two rows about pulled and changed USB
drives ran with the programs of pull requests
[791](https://github.com/jatmn/Deneb/pull/791) and
[792](https://github.com/jatmn/Deneb/pull/792), which came from this check.
The last two rows ran on 2026-12-25 in the image `0.0.0-test+ad4363a0ed94` with the
programs of pull request [793](https://github.com/jatmn/Deneb/pull/793).

| Check | Result |
| --- | --- |
| Start | No axis moves and no heater turns on |
| Move by hand | An axis with an unknown position homes first, the plate before the head. A move past the end of an axis is shortened and the page says so |
| Heat by hand | Nozzle and plate stay on after leaving the page. Both went off after 30 minutes without use, and a notice says why |
| Material | An imported profile can be selected. A 1.75 mm profile is skipped and counted. Loading fed 27 mm at the set temperature, and **Done** turned the nozzle off |
| Fixed address from USB | Address, gateway, name server and printer name came from `eth.txt`. **Reset Ethernet to DHCP** gave the old address back |
| Dimming | Three steps after one, two and three minutes on Home. The first tap only wakes the screen |
| Languages | Dutch and Chinese change every page at once |
| File with `G10` | "unsupported G-code G10 on line 63", without heat or motion |
| Header outside the printer | "X max 223 mm, got 240 mm", without heat or motion |
| File with `M600` | Prints to the end. The controller does not know the command and skips it, as on stock |
| Nozzle heater without power | The controller reports the fault within a minute. Error page ER202, plate heater off |
| Weak nozzle heater | "nozzle did not reach 210 C within 3 minutes". The nozzle was at 135 °C, and both heaters went off |
| Power cut while the plate waits | **Print removed** is still asked for after the restart, and an upload is refused until then |
| Large `.ufp` from a USB drive | The page shows the picture in the archive. **Save G-code** unpacked 40 MB in less than ten seconds, and the copy was identical. It holds only the G-code, so its page has no picture |
| USB drive pulled out during a print | The print goes on with what the service and Linux have already read. When the service needs more, the print ends as with **Stop**, with the reason "file not readable", both heaters off and the plate question. After **Print removed** the next job is accepted |
| USB drive plugged in again, or another one | It gets the letter `sdb` while the page is open. **Refresh** lists it and **Review print** opens its file. A second drive under `sda` does not disturb that file |
| Controller that has stopped itself | With a hot plate and a frozen print service, the controller stopped after five minutes without a command and turned the heater off. After a restart of the service alone, **Bed** up ended on the Error page with `controller_stopped` and the advice to switch the printer off and on. The plate did not move |
| The same work on a working controller | Unload 360 mm, Load, plate and head moves and a print to the end, without a false alarm |

## Memory checks

All host tests of the print service (35), the API (32), the touchscreen (49)
and the Digital Factory client (4) also ran with GCC's address, leak and
undefined-behavior checks, on the branch of pull request
[774](https://github.com/jatmn/Deneb/pull/774) with the storage features of
the image on. All passed without a report.

The same tests of `main` at `b49ac85e` then ran under Valgrind 3.24 Memcheck,
without the five that only run browser code and the two that only start CMake:

| Tests | Passed | Stopped at a time limit |
| --- | ---: | ---: |
| Print service | 36 | 0 |
| API | 25 | 1 |
| Touchscreen | 37 | 11 |
| Digital Factory client | 4 | 0 |

Programs run many times slower under Memcheck, so 12 tests ended at one of their
own time limits. What they did until then is checked too, and GCC's checks cover
the rest. Memcheck reported no error in Deneb's own code and no lost memory in a
service. It reported this, and none of it needs a change:

- When Deneb reads the card marker, it starts a short process that exits after one
  read. That process has a copy of a folder handle that another thread of the
  service has open. The service itself closes the handle.
- A request to the helper that formats a card has four unused bytes between two
  fields, and they are not set. The helper does not read them.
- LVGL compares the new, still empty buffer of a QR code with the signature of a
  PNG file before it draws into it.
- The shell that runs some tests loses a few bytes.

These checks run on a PC, not on the printer's processor.
