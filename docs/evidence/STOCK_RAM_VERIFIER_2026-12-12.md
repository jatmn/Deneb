# Step 2 — early RAM verification

**SOURCE + HOST, 2026-12-12.** The original diagnostic had no printer
run yet. The [previous transfer](STOCK_RAM_READ_2026-12-12.md) had
**FAILED**. [Attempt 21](STOCK_RAM_HANDOFF_2026-12-13.md) later exposed the
handoff limitation.

## Why measure in Deneb

**TARGET — serial calibration only.** A temporary Linux helper sent
known patterns at 119,048 baud without a recovery payload. The adapter
reported 119,402 baud but returned one distinct byte. At 115,200,
six framing choices each missed all complete delimited lengths and
CRCs in 32 synthetic pairs. All 20 control lines survived at normal
Linux settings before and after testing. The helper restored settings
and temporary files were removed.

## SOURCE — proposed handoff

Only the [manual diagnostic build](../../image/README.md#step-2-diagnostic-build)
added this check. The design relied on the reference bootloader
[recording the FAT count](https://github.com/OnionIoT/omega2-bootloader/blob/master/common/cmd_fat.c),
[expanding variables](https://github.com/OnionIoT/omega2-bootloader/blob/master/common/main.c)
and [passing arguments](https://github.com/OnionIoT/omega2-bootloader/blob/master/common/cmd_boot.c).
[Ralink startup](https://github.com/gregkh/linux/blob/v6.12.112/arch/mips/ralink/prom.c)
joins arguments in `arcs_cmdline` with a leading space. The normal
kernel command line comes from the device tree.

| 128 MiB printer | Bootloader address | Use |
| --- | --- | --- |
| Deneb | `0x80000000` | First load, only execution target |
| Stock | `0x84000000` | Last load, data only, physical `[0x04000000, 0x054400b3)` |

The [original check](https://github.com/jatmn/Deneb/blob/d6708c6915c8d37fe627dda36333ca69a22274a1/image/stock-ram/deneb-stock.h) expected
two arguments, the entry address and expanded `deneb.stock=${filesize}`.
Only seven hex digits matching the pin allowed a read. The host had
to exclude a literal, stale count or intervening load. The kernel
could not identify the value's origin.

After device-tree reservations and before allocation, guards required
the printer model, RAM end ≥128 MiB, kernel end at or below the window
and all bytes present and unreserved. One pass through the uncached
MIPS alias used a 256-byte stack buffer for IEEE CRC-32 and directly
linked kernel SHA-256. The diagnostic logged one line without executing
or changing stock bytes. Linux could reuse the memory afterwards.

## HOST — results

- Linux 6.12.112 with pinned ramips setup patches accepted the patch.
  The setup unit cross-compiled for MIPS32r2 with OpenWrt SDK headers.
- `bash image/stock-ram/selftest.sh` observed zero reads on invalid
  arguments or maps. A 21,233,843-byte zero buffer yielded `f2b0b375`
  and matched independent `sha256sum`. First, middle and last byte
  changes each changed both checksums.
- `bash tools/check-stock-recovery-selftest.sh` rejected missing,
  short, extra or altered digests despite correct length and CRC.
- A private simulated handoff yielded `14400b3`, `458213e4` and the
  pinned application SHA-256. The [offline checker](../../tools/check-stock-recovery.sh)
  accepted them with the pinned archive and staged copy.

## PLANNED — supervised acceptance

The [preflight gates](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#remaining-supervised-gates)
required separate reboot approvals, read-only file verification,
neutral names, the stick out through prompt confirmation, continuous
serial ownership and six baseline comparisons. The proposed test
required unambiguous loads, USB stop and Deneb integrity after both
loads before entry. Only one complete report from that boot could
supply all three [offline checks](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#offline-checks).
Missing, partial, duplicate or conflicting reports fail. The SHA-256 of
the bytes in RAM must match the pinned application digest independently
of the staged file. Stop if any command, destination, transfer or integrity
check is ambiguous. Only Deneb may run. A match covers the RAM read alone,
assumes a trusted diagnostic and console and authorizes no flash operation.
