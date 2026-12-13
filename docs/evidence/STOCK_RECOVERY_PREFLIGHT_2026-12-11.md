# Step 2 — recovery file identification and supervised test plan

2026-12-11 · **HOST**. Both USB recovery and the return to UltiMaker
firmware remain **BLOCKED** on the hardware test. These checks alone
do not authorize an install or prove a recovery route.

## Files and offsets

The [printer probe](OPENWRT_6.12_TARGET_PROBE_2026-12-09.md) pins the
[stock download](https://software.ultimaker.com/releases/firmware/214588/stable/UM2C_00100503/UM2C_00100503.img).
The verified download is a gzip tar archive. It contains a script, a
bootloader binary, metadata and a separate application image. Passing the
outer archive directly to the raw USB loader would put gzip data where
the bootloader expects a kernel. Never run the script or use the embedded
bootloader for this test.

| Object | Bytes | SHA-256 |
| --- | ---: | --- |
| UM2C_00100503.img | 21,263,973 | `774632587fc8b434f78efdde01f040483d1eb4616ddb38bcf3f216e322c939c7` |
| Embedded ./omega2.bin | 21,233,843 | `064f8343140225303648b448c7c69475af84079a28fafc712a305a9717e7a2bc` |

The embedded file starts with a MIPS uImage. SquashFS begins at
`0x18df66` and the file ends in an OpenWrt metadata trailer. Its length
is `0x14400b3` and its CRC-32 is `458213e4`. At the observed firmware
offset of `0x50000` the exclusive end would be `0x14900b3`, below
the user partition at `0x1f80000`. This arithmetic does not establish
which sectors the bootloader actually modifies or whether old overlay
data is retained.

## Offline checks

Keep the download, payload, backups and logs outside the checkout. On a
Linux host with GNU tools the [checker](../../tools/check-stock-recovery.sh)
copies a bounded snapshot, verifies the outer digest before parsing, and
reads only the named member into private temporary storage. It never
opens a serial port or prepares a USB drive. Optional arguments compare
a separately staged regular file and the measurements observed in RAM.
As of the [early RAM verifier](STOCK_RAM_VERIFIER_2026-12-12.md), the
RAM comparison requires the complete SHA-256 as well as length and CRC.

```sh
bash tools/check-stock-recovery.sh "$archive"
bash tools/check-stock-recovery.sh "$archive" "$staged_payload"
bash tools/check-stock-recovery.sh "$archive" "$staged_payload" "$observed_length_hex" "$observed_crc_hex" "$observed_sha256_hex"
```

The original three paths passed offline with the verified file and **simulated**
RAM arguments. The checker compresses the payload with gzip and reads
the IEEE CRC-32 from the resulting trailer. The self-test checks a
generated archive and its staged copy, then rejects wrong lengths and
hashes, symlinks, an incorrect archive of the right size, partial
checksums and extra digits. A matching supplied CRC cannot attest to
how it was obtained.

The original four-argument run (since superseded) printed the following
with a local copy of the embedded payload and the simulated values.

```text
PASS: archive and embedded omega2.bin (21233843 bytes, length 0x14400b3, CRC-32 458213e4)
PASS: staged file matches embedded recovery payload
PASS: supplied RAM length and CRC match
File checks only. No hardware action is authorized.
```

The symlink fixture uses a three-byte link to a three-byte file. Removing
the symlink rejection in a private test copy made the self-test fail.

## Remaining supervised gates

1. Apply [Phase 0 item 4](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline).
   Verify private backups and both restore hashes, working serial, known
   hardware identity and the owner's separate approval. A missing backup,
   unavailable serial console, alert or uncertain target stops the test.
2. First prove a **RAM-only** read of this exact inner file. Use a neutral
   filename on a stick without a recovery filename. Keep it disconnected
   through the reset menu, which can start recovery on timeout. Use the
   [single-process RAM procedure](OPENWRT_25.12.6_CONTROLS_2026-12-11.md#target--ram-boot)
   only through the load and checksum stages. Do not jump into this file.
   Verify the complete byte count and checksum independently before
   considering a write. Ambiguous serial output leaves the gate open.
3. Stop there unless the owner separately approves the first write. The
   recovery exception is for the stock application payload only. Neither
   bootloader may be changed. Record the real transfer, restart, firmware
   version, panel, controller status and protected-region comparisons
   privately. Check whether retained overlay data changes the result.
4. A normal restart after a RAM test does not demonstrate recovery from
   a failed install. That return needs its own evidence. Keep the install
   and update paths unavailable until these results and the owner-facing
   procedure have been reviewed.
