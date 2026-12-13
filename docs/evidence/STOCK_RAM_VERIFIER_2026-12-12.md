# Step 2 — early RAM verification

**SOURCE + HOST, 2026-12-12.** The [previous transfer](STOCK_RAM_READ_2026-12-12.md)
remains **FAILED**. The diagnostic has not run on the printer. The
bootloader handoff, verified RAM read, recovery and return to stock all
remain unproven.

## Why measure in Deneb

**TARGET — serial calibration only.** On the installed Linux console,
a temporary helper sent a known pattern at the bootloader's nominal
119,048 baud. The adapter reported a custom speed of 119,402 but
returned just one distinct byte for the pattern. At a host setting
of 115,200, none of six framing choices yielded a complete delimited
length or CRC in 32 synthetic reply pairs each. At the normal Linux
settings all 20 control lines arrived intact before and after testing.
The helper restored the console settings and the temporary files were
removed. These tests used no recovery payload on the printer.

## SOURCE — proposed handoff

The [manual full build](../../image/README.md#step-2-diagnostic-build)
adds one early check. Regular images omit it. The design relies on the
bootloader [recording the FAT read count](https://github.com/OnionIoT/omega2-bootloader/blob/master/common/cmd_fat.c),
[expanding variables](https://github.com/OnionIoT/omega2-bootloader/blob/master/common/main.c)
and [passing arguments](https://github.com/OnionIoT/omega2-bootloader/blob/master/common/cmd_boot.c)
to the entry point. The [Ralink startup code](https://github.com/gregkh/linux/blob/v6.12.112/arch/mips/ralink/prom.c)
joins the arguments in `arcs_cmdline` with a leading space. The kernel
continues to use the device tree for its normal command line.

The intended layout on the 128 MiB test printer is fixed.

| Object | Bootloader address | Purpose |
| --- | --- | --- |
| Deneb diagnostic | `0x80000000` | First load and only execution target |
| Stock application | `0x84000000` | Second and final load, data only, physical range `[0x04000000, 0x054400b3)` |

The diagnostic expects two arguments, the Deneb entry address and
`deneb.stock=${filesize}` expanded by the bootloader. The test must use
the variable from this transfer. A literal expected length, a stale
value, or a subsequent file load invalidates the result. The kernel
cannot distinguish a manually supplied value from the same expanded
text. A trusted host must check the command and transfer sequence.

After memory discovery and device-tree reservations, before normal
allocation, the [check](../../image/stock-ram/deneb-stock.h) requires the
printer model, a RAM end of at least 128 MiB, a kernel ending before
or at the window, and the whole window present and unreserved. Only
seven hex digits matching the pinned length permit a read. It calculates
the IEEE CRC-32 and SHA-256 over the same bytes in one pass through
the uncached MIPS alias. A 256-byte stack buffer holds each chunk.
The diagnostic links the kernel SHA-256 library directly so the check
can run before module loading. It emits one line to the kernel log. It never executes the
payload or writes to the buffer. Linux may reuse the RAM afterwards.

## HOST — results

- The patch applied to Linux 6.12.112 with the pinned ramips setup
  patches. The modified setup unit cross-compiled for MIPS32r2 against
  the OpenWrt SDK headers.
- `bash image/stock-ram/selftest.sh` exercised the same verifier with
  simulated kernel inputs. Invalid arguments and memory maps caused
  zero checksum reads. A synthetic 21,233,843-byte zero buffer produced
  CRC-32 `f2b0b375` and the digest from an independent `sha256sum`.
  Changes at the first, middle and last bytes changed both results.
- `bash tools/check-stock-recovery-selftest.sh` rejected missing, short,
  extra and altered digest values even with matching length and CRC-32.
- A separate host harness used the private, verified application file.
  With a simulated handoff it reported length `14400b3`, CRC-32
  `458213e4` and the pinned application SHA-256. The [offline checker](../../tools/check-stock-recovery.sh)
  accepted those values with the pinned archive and staged copy. No
  stock bytes, console captures or device identifiers are included.

## PLANNED — supervised acceptance

Keep all [preflight conditions](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#remaining-supervised-gates).
Use a new neutral filename for Deneb and keep the automatic recovery
filename absent. Verify both files after read-only remount. Compare
the six baseline regions before and after. Obtain separate owner
approval for each reboot. Keep the drive out through prompt confirmation
and one process on serial throughout.

Require successful loads into the distinct windows, a fresh stock
transfer, USB stopped and a separate integrity check of Deneb in RAM
after both loads before any handoff. Stop on an ambiguous command,
destination, transfer or Deneb check. Only Deneb may run. Require one
complete diagnostic observation from this boot over the Linux console.
Use the [offline checker](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#offline-checks)
to compare all three fields. CRC-32 detects transfer errors. The SHA-256
of the RAM bytes must independently match the pinned digest of the inner
application, even if the staged file already passed. The result assumes
a trusted diagnostic and console. Missing, partial, duplicate or conflicting reports
cannot pass. A match would cover only the RAM read. No flash operation
is part of this test or authorized by its result.
