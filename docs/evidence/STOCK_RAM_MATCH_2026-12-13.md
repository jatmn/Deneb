# Step 2 — stock application verified in RAM

**TARGET · RAM read PASSED, recovery BLOCKED, 2026-12-13.** On one
UltiMaker 2+ Connect the bootloader count and both Deneb digests
matched the [pinned stock application](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#files-and-offsets)
in one boot. Only the RAM read prerequisite passed. This run did not
exercise a restore. [Phase 0 item 3](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline)
remains open.

## HOST — build and preparation

The [manual full build](https://github.com/jatmn/Deneb/actions/runs/49178071116)
at `c9edcb0fb2f095d5b1b3c74facae47b72c957cc6` built the OpenWrt
25.12.6 target from source with cached host tools. [#212](https://github.com/jatmn/Deneb/pull/212)
later changed two self-tests. Artifact digest, four file hashes,
diagnostic marker and [RAM framing and device tree](../../image/check-ramboot.sh)
passed. Diagnostic SHA-256 was
`75eb12cf53d95ac0313a286e4112d8054e74aee66cb95183ad3a7b690af5d59f`.

Flash backups, controller application and [archive and staged payload](../../tools/check-stock-recovery.sh)
passed verification. The private runner passed 66 simulations including
attempts 20 and 21 and the new diagnostic size and CRC. It recognized
all [48 calibrated combinations](STOCK_RAM_HANDOFF_2026-12-13.md#revised-checks)
offline. Public fixtures were synthetic.

## TARGET — attempt 22

Both SHA-256 values matched on read-only USB. Stock had a neutral name
and the automatic recovery name was absent. The owner approved booting
with USB potentially active, held reset with the stick out and released
it before insertion at the confirmed [bootloader command prompt](OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md#boot-method).
One process held serial through Linux.

| Load | Address | Observed bytes | Complete matches / 12 | Time including quiet |
| --- | --- | ---: | ---: | ---: |
| Reception probe | `0x80000000` | 4,096 | 9 | Short probe |
| Deneb | `0x80000000` | 10,561,377 | 10 | 440 s |
| Stock data only | `0x84000000` | 21,233,843 | 7 | 855 s |

Each full load changed the decoded count, ending with `a12761` to
`14400b3`. No complete field conflicted. Nine incomplete Deneb CRC
replies were discarded. The tenth matched `60bd6c04` over the full
diagnostic. The [reader](../../image/README.md#during-a-supervised-ram-boot)
recognized the single USB stop message and idle prompt, matching two
earlier prompts. Physical USB shutdown was unverified.

Only Deneb ran. Linux 6.12.112 answered on the expected board with
storage unmounted. The [diagnostic](../../image/stock-ram/deneb-stock.h)
read physical `0x04000000` without the [failed argument handoff](STOCK_RAM_HANDOFF_2026-12-13.md).

## HOST + TARGET — comparison

The [offline check](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#offline-checks)
paired the final count with one complete kernel report. The kernel
reports only on a SHA-256 match. Its fixed window cannot measure
transfer length.

| Measurement | Observed | Source |
| --- | --- | --- |
| Length in bytes | `0x14400b3` | Bootloader after stock load |
| CRC-32 | `458213e4` | Deneb kernel |
| SHA-256 | `064f8343140225303648b448c7c69475af84079a28fafc712a305a9717e7a2bc` | Deneb kernel |

## TARGET — return and limits

The owner removed the unmounted stick, left reset released, reported
no alerts and approved one return reboot. The runner checked USB
absence and reset release. Linux 4.14.81 returned on the expected board,
USB absent. All [six hashes](STOCK_RAM_READ_2026-12-12.md#target--return-to-installed-firmware)
matched each other and baseline before and after. No flash write,
motion or heating was requested.

**HOST** Rechecking the [backup](STOCK_RAM_READ_2026-12-12.md#host--files-and-backups)
confirmed that the first 21,233,664 firmware bytes (`324 × 65,536`)
matched stock. The next 179-byte range differed at firmware partition
offset `0x1440000`, where the writable overlay begins.
Only the RAM check included them. Sector changes and settings retention
could not be predicted.

## Remaining work

The existing installation restarted without a restore. USB recovery
and return to stock after installation were **BLOCKED**. A supervised restore,
functional verification and an owner procedure still required separate
evidence. The [write conditions](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#remaining-supervised-gates)
and owner approval remained mandatory.
