# Stock application read from USB into RAM

**TARGET · FAILED, 2026-12-12.** One UltiMaker 2+ Connect reported
transfer progress but no complete length. The host stopped before
requesting a RAM checksum. [Phase 0 item 3](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline)
was still open. Recovery and return to stock were **BLOCKED**.

## HOST — files and backups

The [offline checks](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md) and self-test
passed for the pinned archive and payload (21,233,843 bytes, `0x14400b3`,
CRC-32 `458213e4`). No RAM readings were available for comparison.

Five disjoint flash backups (32 MiB total) matched their saved hashes
and yielded the six baseline hashes below. The stock controller
application and bootloader files matched their hashes. The controller
itself was unverified.

The payload matched the firmware backup for 21,233,664 bytes. The last
179 bytes start at partition offset `0x1440000`, where the writable
overlay begins. The first bytes there differed. This cannot predict
sector changes or settings retention during recovery.

## TARGET — supervised read only

On Linux 4.14.81, `r12.bin` matched the payload SHA-256 after a
read-only remount and cache drop. The automatic recovery name was absent.
For the approved restart the owner held reset with the stick out,
then released reset and inserted the stick at the confirmed prompt.
One process held the serial port.

- `usb start` and `fatload usb 0:1 0x80000000 r12.bin` yielded 722 progress
  marks in 855 s including 25 s of silence. Neither measures bytes.
- The load reply and 32 separate `printenv filesize` queries lacked a
  complete length. A [rate mismatch](OPENWRT_25.12.6_DISPLAY_2026-12-11.md#command-line-entry-on-one-reset)
  was possible. The reader kept partial replies separate and sent
  `usb stop`. It requested no execution, flash write, motion or heating.

## TARGET — return to installed firmware

The owner powered off, removed the stick and restarted with reset
released. Home returned without alerts. A 49-byte packet repeated above
line rate, so the host used SSH with the pinned host key to confirm
Linux 4.14.81, board, factory hash, partition layout and USB absence.

All six SHA-256 values matched before, after and against baseline.
They covered bootloader, environment, factory data, kernel, user
partition and the first 324 firmware blocks of 64 KiB. The kernel
overlaps that prefix. The writable overlay was excluded. This restart
used the existing installation.
