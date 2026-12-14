# USB review in the interactive RAM preview, 2026-12-14

**TARGET · PASSED** on one UltiMaker 2+ Connect. The owner completed
touchscreen setup and saw live temperatures on Status. In **Print from USB**,
the owner selected `Preview.gcode` and opened **Review print**. The review
showed PLA and a 0.4 mm nozzle. When the owner pulled the stick with the
review open, the review closed and the file disappeared from the list.
The owner reported no alerts.

## Build and transfer

The [interactive RAM build](https://github.com/jatmn/Deneb/actions/runs/49321458127)
used commit `04eb7521953e6bb8c593454aa42c53c7e6bfed86` and OpenWrt
25.12.6. Both files on the stick matched their host SHA-256 digests on
readback.

| File | SHA-256 |
| --- | --- |
| RAM image, 10,945,537 bytes | `184051d0cf5892b6cbee840e59b62a3a2b20d0111a39b1c1055329fb51ad55d6` |
| `Preview.gcode`, comments only | `ea3973fbe1e774f770b3574edd6565ebbe27446582b2587ff835018030ad0728` |

## Bootloader checks

**HOST · Attempt 27, 2026-12-14** · All 59 private pseudo-terminal
cases passed before the boot. The bench log and individual case results
agree. The runner completed 15 simulated boots, including adapter replay,
and stopped as expected in 44 cases, including an altered length, an
altered CRC and missing or changed USB stop messages or prompts.
The [earlier bench record](STOCK_RAM_COUNTS_2026-12-13.md#host--decoding-and-replay)
describes the decoding method and the separate attempt 20 test run.
The [public stop-reply tests](../../image/stock-ram/selftest.sh) check
the calibrated pattern. The attempt 27 runner and captures stay private.

**TARGET** · The owner approved kernel entry with USB potentially still
active. One process held the port through reboot and Linux startup. It
checked character echoes and sent no blank line after `usb start`. The
[serial workaround](../../image/README.md#unreliable-usb-serial-adapters)
detected no adapter replay during the loads, CRC queries or USB stop.
The runner decoded the original replies at 115200 7N1. No complete
plain-text count or CRC fields came through.

| Check | Complete fields from the calibrated decoder |
| --- | --- |
| 4 KiB test load | 11 reports of `0x1000` |
| Full image load at `0x80000000` | 11 reports of `0xa70401` (10,945,537 bytes) |
| First CRC-32 query over that range | None |
| Second CRC-32 query over the same range | One eight-digit field, `060b4510`, matching the host CRC-32 |

No decoded value conflicted with another. Only the CRC query was repeated.
The second reply supplied all eight digits on its own.

The runner sent `usb stop` once. Neither the plain-text message and
prompt check nor the calibrated check requiring a final line break
recognized the reply. Neither produced a conflicting result, and the
runner detected no explicit error or adapter replay.

The runner checked the same reply against the [calibrated pattern](../../image/stock-ram/stop-reply.ere)
for all known message and prompt forms with both line and idle endings.
The final 22 bytes matched the stop message followed by a fresh prompt
that ended in idle instead of a line break. The prompt matched the one
after the full image load. This confirmed return to the command line.
USB hardware shutdown remained unverified.

**HOST** · An independent decode of the saved replies reproduced the
counts, CRC and stop match above. Recomputing CRC-32 over the complete
image gave `060b4510`. The raw capture stays private.

## USB state at review

**TARGET** · The stick stayed in through kernel entry. Linux 6.12.112
reported the expected board. Before the touchscreen test, the console
check found no USB drive in `/proc/mounts`. There was no separate mount
sample at the instant of removal.

**SOURCE** · On the tested build, each listing or review child opened a
[detached, read-only VFAT mount](https://github.com/jatmn/Deneb/blob/04eb7521953e6bb8c593454aa42c53c7e6bfed86/ui/src/usb_media.c#L162-L197).
The [Print screen](https://github.com/jatmn/Deneb/blob/04eb7521953e6bb8c593454aa42c53c7e6bfed86/ui/src/screens/screen_print.c#L642-L693)
waited for the child to exit before using its result. The child's mount
reference was gone by the time the owner saw the review.

## Return to installed firmware

With the stick out and reset released, one approved reboot returned to
installed firmware. The serial capture missed the full early banner.
The console confirmed Linux 4.14.81 on the expected board with no USB storage.

Before and after the RAM test, all six SHA-256 comparisons matched the
baseline. These covered U-Boot, its environment, factory, kernel, user
and the first 324 blocks of 65,536 bytes in firmware. The writable overlay
was excluded.

## Limits

This was a single-file review on the named build. No print, heating,
motion or installation was requested. The run did not test later USB
scanner changes, page navigation, imported material selection, persistence
across reboots or recovery from a failed installation.
