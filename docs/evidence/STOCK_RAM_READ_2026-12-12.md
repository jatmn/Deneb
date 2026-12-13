# Stock application read from USB into RAM

**TARGET · FAILED, 2026-12-12.** On one UltiMaker 2+ Connect, the
bootloader reported USB transfer progress. The serial capture yielded
no complete byte count. The test stopped before the RAM checksum.
[Phase 0 item 3](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline)
remains open. USB recovery and return to stock remain **BLOCKED**.

## HOST — files and backups

The [offline checks](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md) passed
again for the pinned archive and its application payload. The expected
length is 21,233,843 bytes (`0x14400b3`) and the expected CRC-32 is
`458213e4`. The checker self-test passed. No measured RAM values were
available for its four-argument check.

The five disjoint printer flash backups totalled 32 MiB and matched
their saved hashes. The six comparison hashes derived from those files
matched the baseline. The stock controller application and bootloader
files were checked against their saved hashes. Those files do not
establish what is currently on the controller.

The payload matched the backed-up firmware partition up to, but
excluding, offset `0x1440000`. Its remaining 179 bytes start where the
backup contains the writable overlay. The first bytes there differ.
This comparison cannot predict which sectors a recovery would change
or whether settings would survive.

## TARGET — supervised read only

The installed system was running Linux 4.14.81. The USB stick held the
application as `r12.bin`, with no automatic recovery filename. After
remounting the stick read-only and dropping the file cache, the full
readback matched the pinned payload SHA-256.

The owner removed the stick and held reset for the approved restart.
One process kept the serial port open. After the bootloader prompt was
confirmed, the owner released reset and inserted the stick. The host
sent `usb start` and `fatload usb 0:1 0x80000000 r12.bin`. In 855 seconds,
including the final 25 seconds of silence, the reader counted 722
progress marks. They do not establish how many bytes reached RAM.

Neither the load reply nor any of 32 separate `printenv filesize`
queries contained the complete expected length. The
[serial rate mismatch](OPENWRT_25.12.6_DISPLAY_2026-12-11.md#command-line-entry-on-one-reset)
is a possible cause. The reader did not combine partial replies. It
sent `usb stop` and exited without requesting a CRC, executing the file
or issuing a flash write. No motion or heating was requested.

## TARGET — return to installed firmware

The owner switched off, removed the stick and powered up with reset
released. The normal home screen returned without an alert. The serial
adapter repeated a 49-byte packet at an impossible line rate, so the
post-test comparison used the installed SSH service with the previously
pinned host key. Linux 4.14.81, board identity, factory hash, partition
layout and absence of USB storage were checked again.

All six SHA-256 comparisons matched both the pre-test readings and the
saved baseline. They covered the bootloader, its environment, factory
data, kernel, user partition and first 324 blocks of 65,536 bytes in
the firmware partition. The kernel overlaps that last range. The
writable overlay was excluded. This was a normal start of the existing
installation. No recovery or reinstall took place.

Before repeating the transfer, establish reliable reception of complete
bootloader replies. A pass requires both a full observed length and a
full matching CRC-32. The stick digest and partial serial replies cannot
substitute for either measurement.
