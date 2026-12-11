# Deneb OpenWrt 25.12.6 Printer Device Tree RAM-Boot Proof (Step 1, Piece 2)

Date: 2026-12-11
Evidence boundary: **TARGET**, one UltiMaker 2+ Connect, direct serial console
plus local SSH on the installed firmware before and after the run. The image
under test was built from source in GitHub Actions and loaded into RAM by the
unmodified stock bootloader. No flash write occurred, no axis moved, and no
heater was enabled.

This file is dated evidence for Step 1, piece 2 ("Printer device tree") of
[PLATFORM_MODERNIZATION_ROADMAP.md](../PLATFORM_MODERNIZATION_ROADMAP.md#step-1-in-detail).
Raw serial logs and local check captures remain outside Git.

## Inputs

| Input | Identity |
| --- | --- |
| Deneb commit | `8e12c9efdd24430839e8deda5444b21378169901` (`image/printer-device-tree`, PR #183) |
| CI workflow run | Manual full build (`incremental=false`, `host_tools_source=built`, `target_build_source=built`), GitHub Actions run `48828496029` |
| OpenWrt pin | `v25.12.6` (`64900e756efa667774214f9c6b17c113222e01f7`), `packages` feed `093d551675b1119a06ef224d419905e8d6b2af1a` |
| Committed device tree | `image/dts/mt7628an_ultimaker_um2-connect.dts` (compiled DTB: `9,696` bytes) |
| Tested RAM-boot artifact | `openwrt-ramips-mt76x8-ultimaker_um2-connect-initramfs-ramboot.bin` |
| Artifact size | `9,055,136` bytes (`0x8a2ba0`), raw decompressed Linux `6.12.112` kernel with LZMA initramfs and appended printer DTB |
| Artifact SHA-256 | `9b55ba732dfabc3749927582296342f7513e93983749692b5ca82bce6b1afaf6` |
| Artifact CRC-32 | `26c7b72d` |
| Installed firmware before and after | Stock OpenWrt 18.06 snapshot (`Linux 4.14.81`) with an early Deneb overlay |

## Boot Method

1. Staged the CI artifact on the FAT32 USB drive attached to the printer as
   `p2.bin`, synced, remounted read-only, dropped page caches, and re-verified
   its SHA-256 (`9b55ba732dfabc3749927582296342f7513e93983749692b5ca82bce6b1afaf6`).
2. Captured before-test SHA-256 hashes of the flash partitions on the installed
   firmware.
3. With the owner holding the reset button (GPIO 38) across reboot, entered the
   stock U-Boot recovery menu on the serial console and selected menu option `1`
   (command line).
4. Typed commands at U-Boot's ~119 kbaud UART (divisor 21 on 40 MHz) using
   230400-baud bit-timing emulation (`8N1` for bit 4 = `0`, `8N2` for bit 4 =
   `1`):
   - `usb start` — detected OHCI root hub and USB mass-storage device.
   - `fatload usb 0:1 0x80000000 p2.bin` — loaded the full file into RAM.
   - `crc32 0x80000000 0x8a2ba0` — matched expected CRC-32 `26c7b72d`.
   - `usb stop`
   - `go 0x80000000`
5. Switched to 115200 8N1 for Linux `6.12.112`, verified console and hardware
   state, then issued `reboot` (without holding the reset button). The printer
   returned cleanly to its installed firmware.
6. Re-hashed the flash partitions on the installed firmware after reboot.

## Results Under Deneb Linux 6.12.112

- **Boot and serial console:** Booted cleanly to the OpenWrt `25.12.6` /
  `BusyBox v1.37.0` shell (`root@deneb:~#`), reporting
  `Linux deneb 6.12.112 #0 Sat Oct 17 21:45:38 2026 mips GNU/Linux`.
- **Memory:** `102,444 KiB` free (`78,336 KiB` available) of `123,552 KiB`
  total RAM, `3,820 KiB` initmem freed.
- **Board identity (from `/proc/device-tree/`):**
  - `model`: `UltiMaker 2+ Connect`
  - `compatible`: `ultimaker,um2-connect`, `onion,omega2p`, `onion,omega2`,
    `mediatek,mt7628an-soc`
- **Device-tree safety and hardware invariants confirmed live:**
  - `/proc/device-tree/keys`: absent (no OpenWrt GPIO 38 reset key).
  - `/proc/device-tree/palmbus@10000000/spi@b00/spidev@1`: absent.
  - `/proc/device-tree/ethernet@10100000/status`: `disabled`.
  - `/proc/device-tree/esw@10110000/status`: `disabled`.
  - `/proc/device-tree/palmbus@10000000/i2c@900/touchscreen@38/compatible`:
    `edt,edt-ft5406`.
- **Flash partitions and read-only enforcement (`/proc/mtd` & `/sys/class/mtd/mtd*/flags`):**
  All eight MTD entries matched the stock flash layout (`u-boot` `0x30000`,
  `u-boot-env` `0x10000`, `factory` `0x10000`, `firmware` `0x1f30000`, `kernel`
  `0x18df66`, `rootfs` `0x1da209a`, `rootfs_data` `0xaf0000`, `user` `0x80000`),
  and every partition `mtd0` through `mtd7` reported `flags=0x800`
  (`MTD_BIT_WRITEABLE` only; no `MTD_WRITEABLE` `0x400` bit).
- **Network & policy checks:**
  - `/sys/class/net` listed `lo` only (no `eth0`, no AP interface).
  - No `/etc/rc.d/S*dropbear*` boot symlink; `ps` showed no `dropbear`,
    `dnsmasq`, `odhcpd`, `hostapd`, or `python` process.
- **Other buses observed during boot:** `ttyS0`, `ttyS1`, and `ttyS2` at
  `base_baud = 2500000`; `ehci-platform` + `ohci-platform` USB host; `mtk-msdc`
  microSD card (`mmcblk0: p1 p2`); `mt76_wmac` Wi-Fi firmware loaded.
- **Expected non-fatal boot messages:** `spi-nor` logged the upstream
  `broken-flash-reset` warning (tracked in roadmap Phase 3 item 3, before step
  4); `swconfig` logged `Failed to connect to the switch` because `esw` is
  disabled in the device tree.
- **Clean recovery to installed firmware:** `reboot` returned directly to the
  stock bootloader and started the installed `Linux 4.14.81` firmware normally.

## Flash Partition Hash Comparison (Before vs. After)

All compared flash regions hashed byte-for-byte identical before and after the
RAM-boot run (`firmware[0..0x1440000]` also matched while hashed inside Linux
`6.12.112`):

| Partition / region | Size | SHA-256 before | SHA-256 after | Match |
| --- | --- | --- | --- | --- |
| `mtd0` (`u-boot`) | `0x30000` | `3bad2f7da78de0258e8ad0ecab3992ab64f9c9b278eae2968a0153ef71a61110` | `3bad2f7da78de0258e8ad0ecab3992ab64f9c9b278eae2968a0153ef71a61110` | Identical |
| `mtd1` (`u-boot-env`) | `0x10000` | `6f5091adda43640a089583cb54821a8a3b452273dcc7faebeccf3792333918f3` | `6f5091adda43640a089583cb54821a8a3b452273dcc7faebeccf3792333918f3` | Identical |
| `mtd2` (`factory`) | `0x10000` | `a2f39ccd8bfd758deaba8d0b0c54dc0e8c8e747ee998f10447064ba84d7125b1` | `a2f39ccd8bfd758deaba8d0b0c54dc0e8c8e747ee998f10447064ba84d7125b1` | Identical |
| `mtd4` (`kernel`) | `0x18df66` | `91ef6ee4ca09c67f3559f37045252d088830bf2fbd69c58122eab34cce884d07` | `91ef6ee4ca09c67f3559f37045252d088830bf2fbd69c58122eab34cce884d07` | Identical |
| `mtd3` (`firmware`, first `0x1440000` bytes: kernel + squashfs) | `0x1440000` | `ffe3caeef35bdf6fb65cd1363d57f7bca804baff52cac6af2dc060d498102c1c` | `ffe3caeef35bdf6fb65cd1363d57f7bca804baff52cac6af2dc060d498102c1c` | Identical |
| `mtd7` (`user`) | `0x80000` | `acfece397f9b5df4244541186aa6741734b2156db299f5be3104d532f8547ec4` | `acfece397f9b5df4244541186aa6741734b2156db299f5be3104d532f8547ec4` | Identical |

The remainder of `mtd3` (`0x1440000`..`0x1f30000`, `mtd6` `rootfs_data`) is the
writable JFFS2 overlay of the installed firmware, which that firmware updates
whenever it runs before and after a test; under Linux `6.12.112`, `mtd6` was
reported non-writeable (`flags=0x800`) and never mounted.

## Out of Scope / Not Tested

- Display driver (piece 3), touch interrupt routing fix (piece 4), backlight
  and reset-button ownership beyond removing `/keys` (piece 5), and Deneb
  packages / controller link (piece 6).
- Flash installation, sysupgrade, bootloader USB recovery write (step 2),
  heating, motion, and printing.
