# Step 2 — stock application verified in RAM

**TARGET · RAM read PASSED, recovery BLOCKED, 2026-12-13.**
On one UltiMaker 2+ Connect, the
bootloader read the entire stock application from USB into RAM. Deneb
measured it in place. The observed byte count, CRC-32 and SHA-256 all
matched the [pinned application](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#files-and-offsets).
This passes the RAM read check. USB recovery and return to stock after
an install remain **BLOCKED**.

## HOST — build and preparation

The [manual full build](https://github.com/jatmn/Deneb/actions/runs/49178071116)
at `c9edcb0fb2f095d5b1b3c74facae47b72c957cc6` built the stock RAM
verifier for OpenWrt 25.12.6. The build reused the host tools cache
and built the target from source. The follow-up in
[#212](https://github.com/jatmn/Deneb/pull/212) changed two self-tests.
The artifact digest, all four file hashes, diagnostic marker and
[RAM image and device tree checks](../../image/check-ramboot.sh) passed.
The diagnostic SHA-256 was
`75eb12cf53d95ac0313a286e4112d8054e74aee66cb95183ad3a7b690af5d59f`.

The saved flash files and carried controller application matched their
hashes. The [offline verifier](../../tools/check-stock-recovery.sh)
checked the archive and staged application. The private serial runner
passed 66 simulated cases, including replays of attempts 20 and 21
and the new image's size and CRC. The runner also recognized all 48
[calibrated reply combinations](STOCK_RAM_HANDOFF_2026-12-13.md#revised-checks)
offline. The public self-test uses synthetic replies.

## TARGET — attempt 22

Both files on the stick matched SHA-256 on read-only readback. The
stock application had a neutral filename. The automatic recovery
filename was absent. The owner approved a RAM boot with USB potentially
still active at kernel entry. With the stick out, the owner held reset
through reboot. The host used the [reset menu command-line entry](OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md#boot-method).
The owner released reset and inserted the stick after prompt confirmation.
One process held the serial port from reboot through the Linux console.

| Load | RAM address | Observed bytes | Complete matching size reports | Time including quiet |
| --- | --- | ---: | ---: | ---: |
| Diagnostic prefix | `0x80000000` | 4,096 | 9 | Short probe |
| Deneb diagnostic | `0x80000000` | 10,561,377 | 10 | 440 s |
| Stock application, data only | `0x84000000` | 21,233,843 | 7 | 855 s |

Each load requested twelve size reports. The calibrated decoder
recovered the counts above. The short probe tested reception. Each
full load changed the count, so the reader could reject a stale value
from the preceding read. The last load changed the reported length
from `a12761` to `14400b3`. No complete report conflicted.

The first nine Deneb CRC replies yielded no complete field. The tenth
returned `60bd6c04` for the full diagnostic, matching the build file.
No partial values were combined. The host sent the USB stop command
once. The [workaround](../../image/README.md#during-a-supervised-ram-boot)
recognized the message and idle prompt in the original reply. The
prompt matched two earlier replies in this session. This confirmed
command return only. Physical USB shutdown was unverified.

Only Deneb executed. Linux 6.12.112 answered on the expected board
and reported USB storage unmounted. The [diagnostic](../../image/stock-ram/deneb-stock.h)
checked the fixed window at physical address `0x04000000` without
requiring the boot arguments that [failed on attempt 21](STOCK_RAM_HANDOFF_2026-12-13.md).

## HOST + TARGET — comparison

The [offline comparison](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#offline-checks)
used the final bootloader count and the single complete kernel report
from this boot. The kernel only reports digests when SHA-256 matches
its pin. Its fixed window size supplied no transfer count.

| Measurement | Observed | Source |
| --- | --- | --- |
| Length in bytes | `0x14400b3` | Bootloader after the stock load |
| CRC-32 | `458213e4` | Deneb kernel |
| SHA-256 | `064f8343140225303648b448c7c69475af84079a28fafc712a305a9717e7a2bc` | Deneb kernel |

## TARGET — return and limits

Linux reported the stick unmounted. The owner removed it, left reset
released, reported no alerts and approved one reboot back. The runner
checked USB absence and reset release before rebooting. Installed
Linux 4.14.81 returned on the expected board with USB storage absent.

All six SHA-256 comparisons matched the saved baseline before and
after the test and matched each other. They covered the bootloader,
environment, factory data, kernel, user partition and the first 324
firmware blocks of 64 KiB each. The writable overlay was excluded.
The test requested no flash write, motion or heating.

**HOST** The firmware comparison covered 21,233,664 bytes
(`324 × 65,536`). The RAM check included all 21,233,843 bytes.
The final 179 bytes of the stock file start at firmware partition
offset `0x1440000`, where the [backed-up writable overlay begins](STOCK_RAM_READ_2026-12-12.md#host--files-and-backups).
Rechecking the backup confirmed that the first 324 blocks match the
file and the following 179-byte range differs. These comparisons
cannot establish which sectors recovery would change or whether
settings would survive.

## Remaining work

This supplies the full-file RAM read and checksum evidence for
[Phase 0 item 3](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline)
on this printer. The existing installation started again without a
restore. Step 2 still needs a supervised USB recovery, verification of
the restored system and an owner procedure. The [remaining conditions](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#remaining-supervised-gates)
and separate owner approval apply before any write.
