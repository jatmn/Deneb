# Step 2 — stock USB recovery on one UltiMaker 2+ Connect

**TARGET · 2026-12-13.** After automatic USB recovery on one printer
that previously booted the legacy Deneb overlay, Linux reported
UltiMaker 1.5.3. It rebuilt the writable overlay and started the stock
menu process, print service and coordinator. Assume settings can be lost.
The owner saw the stock setup screen. Touch input, controller
communication, temperatures and printing remain unverified.
A full image match remains unproven.

This exercised the first write in [Phase 0 item 4](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline).
The new Deneb image has never been installed on this printer.
Recovery after a failed install and return from that image remain
**BLOCKED**. No later write was authorized.

## HOST — inputs

The [stock preflight](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#files-and-offsets)
identifies the official UM2C_00100503 download and the separate
application inside it. The [offline verifier](../../tools/check-stock-recovery.sh)
checked both files. The USB file was the same 21,233,843-byte
application that [passed the RAM check](STOCK_RAM_MATCH_2026-12-13.md).
The archive, scripts and bootloader from the download were never
submitted to recovery.

The five private flash backups totalled 32 MiB and matched their
saved hashes. The carried controller application and the separate
[stock controller bootloader file](CONTROLLER_PROGRAMMING_ROUTE_2026-12-10.md#source-the-stock-firmware-image)
matched their recorded hashes. These files do not establish the
contents of the controller on the printer. The host issued no
controller programming, motion or heating commands.

## TARGET — supervised recovery

1. The owner started the printer with reset released and USB storage
   disconnected, then inserted the stick at the idle screen with no
   alerts. Serial confirmed the installed board, Linux 4.14.81,
   partition layout, six baseline hashes and one read-only FAT volume.
   The reader detected and suppressed an adapter replay. The complete
   application hash matched under a neutral filename. The recovery
   filename was absent.
2. The owner explicitly authorized one stock application recovery,
   including the reboot and risk of losing settings. The owner held
   reset with the stick connected. The host checked the board, factory
   hash and application digest again. It renamed the file to
   `omega2.bin` on USB, restored the read-only mount and checked the
   digest under the new name before requesting one reboot.
3. The serial reader saw the previous Linux prompt in the same input
   as the new bootloader banner and withheld the selector byte.
   **No menu key was sent.** The printer proceeded into USB recovery
   on its own. This exercised the automatic path, not manual selection
   of a menu number. The owner was signalled to release reset and
   leave power and USB connected.
4. The reader observed sustained transfer progress for about 14
   minutes, a different progress pattern and a second boot banner.
   Linux reached its console about 17 minutes after the requested
   reboot. The reader sent nothing during the bootloader operation.
   Serial damage prevented a reliable write result or byte count
   from the bootloader. The time and progress marks alone do not
   prove a successful write.
5. The passive listener missed the exact Linux version string. After
   the second banner, Linux init, console activation prompt and over
   45 seconds of kernel uptime, the host stopped only the listener
   and opened the running Linux console. There was no second recovery
   attempt. The host returned the file to its neutral name, restored
   the read-only mount, checked the SHA-256 and confirmed the automatic
   recovery name was absent.

## TARGET — what changed

The running system reported Linux 4.14.81 on the expected board and
firmware version 1.5.3. The two Cygnus build identifiers and bundled
controller application matched the corresponding files in the stock
root filesystem by SHA-256. The first process check missed the stock
services during startup. A later check found the stock menu, print
service and coordinator running. The print service held the controller
UART. Deneb's UI and print service were absent from the process list.
An open UART alone cannot prove controller communication or
establish whether the controller reported normal temperatures.

The owner separately confirmed that the stock setup screen appeared
with no alerts or unexpected activity. This confirms what the panel
displayed at startup. The test did not exercise setup or printing.

The bootloader, environment, factory data, kernel, user partition and
first 324 firmware blocks of 64 KiB each matched the saved SHA-256
values before and after. The kernel is inside that firmware range.
The [earlier comparison](STOCK_RAM_READ_2026-12-12.md#host--files-and-backups)
already showed that the stock file and those first 21,233,664 firmware
bytes were identical. Those matches protect against unexpected changes
but cannot distinguish this recovery from an ordinary reboot.

The final 179 file bytes overlap the start of the writable overlay
at firmware offset `0x1440000`.
Linux initially used a temporary overlay. JFFS2 found the end marker
at offset zero, reported clearing blocks after it and mounted the
writable overlay. After startup, the 179-byte sample matched the old
backup at that offset and differed from the recovery file's trailer.
The reason for the difference is unknown. This small sample does not
establish that old settings survived.
The overlay rebuild and transition from legacy Deneb to stock services
are the evidence of recovery. There was no readback of the full
application between the write and Linux starting.

## Owner precautions

The [USB warning](../../website/content/docs/quick-start.md#recovery-and-the-way-back)
applies even if the drive was mounted read-only in Linux. Keep
recovery media disconnected during normal startup and during entry
to the reset menu for a RAM test. A menu timeout can write the file
before a person can respond. Never interrupt power or remove the drive
while a write may be in progress. A silent panel or a damaged serial
reply is not evidence that it is safe to interrupt recovery.
