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

The bootloader reported the expected byte count. The first CRC-32 query
produced no complete match. The second matched the full expected value. The runner
recognized the USB stop reply before kernel entry. Linux 6.12.112 reported
the expected printer board.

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
