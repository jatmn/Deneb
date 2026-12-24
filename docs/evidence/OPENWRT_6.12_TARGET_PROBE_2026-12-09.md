# OpenWrt 25.12.6 / Linux 6.12 Target Probe

Date: 2026-12-09
Evidence boundary: **TARGET**, one UltiMaker 2+ Connect, serial console plus
SSH. Every Linux 6.12 result below comes from a kernel loaded into RAM by the
stock bootloader. No axis moved and no heater was enabled.

None of the flash content that was compared changed. After the last test the
`u-boot`, `u-boot-env`, `factory`, and `user` partitions and the first
0x1440000 bytes of `firmware` (kernel plus read-only root filesystem) hashed
identical to a dump taken before testing. That comparison covers all three
boot attempts below. Attempts 2 and 3, the ones in which Linux 6.12 ran, used
test device trees that marked the whole `firmware` partition read-only, and
the kernel reported it and its sub-partitions without the writeable flag.
Attempt 1 used the unmodified upstream image, whose device tree does not set
that mark; the bootloader returned to its monitor and reset, and whether that
kernel ran at all is not established. The rest of `firmware` is the JFFS2
overlay of the installed firmware. That firmware ran before each test and again after it,
and it rewrites its overlay whenever it runs, so the overlay was not part of
the comparison and this record makes no claim about it.

This file is dated evidence for the owned-image work in
[PLATFORM_MODERNIZATION_ROADMAP.md](../PLATFORM_MODERNIZATION_ROADMAP.md). It is
not the plan. Raw console logs, flash dumps, and device-tree sources stay with
the tester because they contain unit identifiers and stock firmware content.

## Inputs

| Input | Identity |
| --- | --- |
| Printer firmware before and after | Stock image `UM2C_00100503` (OpenWrt 18.06 snapshot, Linux 4.14.81) with a Deneb `.deneb` overlay |
| Stock image file | [`UM2C_00100503.img`](https://software.ultimaker.com/releases/firmware/214588/stable/UM2C_00100503/UM2C_00100503.img) from UltiMaker's download server, SHA-256 `774632587fc8b434f78efdde01f040483d1eb4616ddb38bcf3f216e322c939c7` |
| Bootloader | Onion Omega2 U-Boot 1.1.3, build 4.3.0.3; flash copy is byte-identical to `uboot.bin` in the stock image; source read from `OnionIoT/omega2-bootloader` |
| Upstream kernel under test | OpenWrt `v25.12.6`, `ramips/mt76x8`, `onion_omega2p` initramfs image, Linux 6.12.112, SHA-256 `64a1184ffb1b6ad7f9979d9ed91f768c91854ca24ff223ca8d0ce50ad6d4daad` |
| Upstream sysupgrade image (verify-only check) | SHA-256 `dfd8df0d176b002a0e760e2cf8e4a3d8d9e202f356646b6febeba5eb8bec0b98` |
| Upstream kernel modules | `targets/ramips/mt76x8/kmods/6.12.112-1-a846a534ded0ac8aee22713ce7931f3e/` |
| Booted file, first tree | 10,937,289 bytes, CRC-32 `a5370764`, SHA-256 `062aa639f24cd65b085983471b3411a7df0565e9a60558521de843a71fa0b04b` |
| Booted file, second tree | 10,936,752 bytes, CRC-32 `4e673529`, SHA-256 `490fe47cedff2658e01fe131c6b07e4a4c5049ce322dcd02f70eacee9ec3c6f1` |

Each booted file is the LZMA payload of the upstream initramfs uImage
decompressed (10,936,697 bytes), with its last 9,593 bytes, the appended
upstream device tree starting at offset 0xa6bc00, replaced by a test device
tree (see [Device tree used](#device-tree-used)). The kernel code and embedded
initramfs are unmodified. The first tree was used for every result except the
display and PWM tests, which used the second. The test device-tree sources are
not committed, so the two hashes identify what ran but do not by themselves
reproduce it.

## Stock platform facts confirmed on the unit

- SoC MT7688 (MIPS 24KEc), 128 MB RAM, 32 MB Macronix `mx25l25635e` SPI NOR.
- Flash map: `u-boot` 0x30000, `u-boot-env` 0x10000, `factory` 0x10000,
  `firmware` 0x1f30000, `user` 0x80000. `user` holds an empty JFFS2 and is not
  mounted by stock or Deneb. The U-Boot environment is invalid, so the
  bootloader runs on built-in defaults.
- Kernel and root filesystem in flash are byte-identical to the stock image.
- Display: ILI9341 on SPI0 chip-select 1, data/command GPIO 3, reset GPIO 15.
  Stock drives it through a vendor-patched `fbtft` at 9,666,600 Hz in SPI
  mode 3, 240x320 rotated 90 degrees, BGR.
- Touch: FocalTech FT5422 (chip id 0x5422) on I2C address 0x38, interrupt on
  GPIO 16.
- Touchscreen backlight: GPIO 19 (PWM1), active high. The bootloader drives it
  high before any kernel runs.
- Reset button: GPIO 38, active high.
- Motion controller link: `ttyS1` at 250000 baud.
- Stock `sysupgrade -T` (verify only) accepts the upstream `v25.12.6`
  `onion_omega2p` sysupgrade image.
- With the proprietary MediaTek Wi-Fi driver the access-point interface `ra0`
  exists even when the access point is disabled and hidden, because the client
  interface `apcli0` depends on it. No DHCP or DNS server runs on the Deneb
  install.

## Bootloader behaviour

- The recovery menu appears only when GPIO 38 (the reset button) reads high
  while the bootloader starts. The source reads no environment variable or flag
  that selects it, so it cannot be entered from software.
- Menu option 1 gives a command line; option 2 loads a FAT file named
  `omega2.bin` from USB storage and writes it to flash; option 0 is web
  recovery. Options 0 and 2 were not exercised.
- Per the bootloader source, option 2 writes the file for its own length at
  `CFG_KERN_ADDR`: flash offset 0x50000, the start of `firmware` and the same
  address the bootloader boots from. It does not write the `u-boot`,
  `u-boot-env`, or `factory` regions. This is a source reading, not a test.
  A later record read and emulated [the printer's own
  build](BOOTLOADER_USB_RECOVERY_2026-12-23.md), which differs: its menu
  writes from USB after 4.8 s.
- The same source contains other menu entries that write the bootloader itself
  (from serial or TFTP). Which of them this build offers was not determined;
  they must never be used for recovery.
- The bootloader UART runs at about 119 kbaud (divisor 21 on a 40 MHz clock),
  not 115200. Output read at 115200 is partly garbled and typed letters are
  not received reliably; digits and punctuation are. Commands were typed by
  emulating the bit timing from a 230400-baud host port.
- `tftpboot` fails from the command line because Ethernet is initialised only
  for web recovery.
- USB works from the command line: `usb start`, `fatls`, `fatload`. Loading is
  slow, about 24 kB/s (452 s for 10.9 MB).
- Flash boot stages the compressed kernel at 0x80c00000, so a flash-booted
  kernel must decompress to less than 12 MB. The upstream non-initramfs kernel
  decompresses to 7.0 MB.

## RAM boot method

| Attempt | Method | Result |
| --- | --- | --- |
| 1 | `fatload` the upstream LZMA initramfs uImage to 0x82000000, `bootm` | Image CRC correct; bootloader printed "Starting kernel" then "Control returned to monitor - resetting" and booted stock from flash. Cause not established. |
| 2 | Decompressed kernel with replacement device tree as one raw file, `fatload` to 0x80000000, `crc32`, `usb stop`, `go 0x80000000` | **Linux 6.12.112 booted.** Worked both times it was used. |
| 3 | As 2, then a second `fatload` of a device tree over the appended one | The kernel started during the second load without `go`, using the first device tree. Use one combined file. |

All three `reboot` commands issued from the RAM-booted system returned to the
stock bootloader, and without the button held it started the installed
firmware normally.

## Results under Linux 6.12

Works with the unmodified upstream kernel and published modules:

- CPU and RAM (about 94 MB free in the upstream initramfs userspace).
- Flash detection and partition parsing, including the stock image inside
  `firmware`. Marking `firmware` read-only in the device tree made it and its
  sub-partitions non-writeable.
- Factory data: the Wi-Fi MAC read through the upstream `nvmem` layout matches
  the stock value.
- Wi-Fi with the open `mt7603` driver: firmware loads, 2.4 GHz channels are
  listed, and a station-mode scan returned 18 networks. No access-point
  interface is needed.
- SD card (`mtk-msdc`, both partitions listed) and USB host with
  `usb-storage` and `vfat` (read and write to a FAT stick).
- UART0, UART1, and UART2 with a base baud of 2,500,000, so 250000 baud is an
  exact divisor. The motion-controller link itself was not exercised.
- I2C bus (`i2c-mt7621`), and the mainline `edt-ft5x06` driver identifies the
  touch controller.
- The display panel in **SPI mode 0** at 9,666,600 Hz, driven from a shell
  through `spidev` and GPIO sysfs: reset, `SLPOUT`, `COLMOD 0x55`,
  `MADCTL 0xE8`, `INVON`, `DISPON`, then a full 320x240 16-bit frame. Observed
  on the panel: correct geometry and, with inversion on, correct colours.
  Without `INVON` the colours are inverted.
- Backlight on and off through GPIO 19.

Does not work, or needs work in an owned build:

| Area | Finding |
| --- | --- |
| Display driver | The upstream `ramips/mt76x8` module feed contains no DRM, `fbtft`, framebuffer, or backlight modules. A display driver has to come from a source build. |
| SPI mode 3 | Mainline `spi-mt7621` rejects it ("unsupported mode bits 3"). Not needed: the panel works in mode 0. |
| Touch interrupt | With `interrupts = <16 ...>` on the GPIO controller node the driver's interrupt attaches to bank 2 pin 16, not GPIO 16. While the screen was touched GPIO 16 pulsed low, but the driver received no interrupts and produced no input events. |
| Backlight PWM | `kmod-pwm-mediatek-ramips` fails to probe with error -22. The failed probe leaves pin 19 switched to its PWM function, which turns the backlight off until the pin is returned to GPIO. |
| Reset button | Upstream defines GPIO 38 as an OpenWrt reset key; a long press would erase the overlay. The test trees removed the key. |
| GPIO numbering | GPIO sysfs numbers are offset by 512 (stock: 0). |
| Network defaults | The upstream image is a router: static LAN address plus DHCP server. The test trees disabled Ethernet so those defaults never reached the test LAN. |
| Flash reset | Upstream uses `broken-flash-reset` for this 32 MB flash: after a watchdog reset the bootloader may not read flash until a power cycle. |
| `linux,spidev` | Does not bind automatically on 6.12; it was bound with `driver_override`. |

## Device tree used

The upstream `onion,omega2p` tree with these changes:

- `keys` (reset button) node removed.
- `firmware` partition marked `read-only`.
- `ethernet` and `esw` disabled.
- Touch controller added at I2C 0x38 (`edt,edt-ft5406`, interrupt GPIO 16,
  falling edge, 320x240).
- SPI0 chip-select 1 kept as `spidev` at 9,666,600 Hz for the display test.
- For the PWM test only: `pwm1` removed from the GPIO pin hog and the PWM node
  enabled on `pwm1`.

The upstream tree already assigns the `i2s`, `spis`, `wdt`, `pwm0`, `pwm1`,
and `gpio` pin groups to GPIO, enables I2C, and enables SPI chip-select 1.

## Not tested

- Installing any image to flash, and booting 6.12 from flash.
- Restoring stock firmware through the bootloader menu or any other route,
  including bootloader menu option 2 with any image.
- Ethernet under 6.12.
- The motion-controller link, AVR reset, and programming GPIOs under 6.12.
- Deneb services or UI on 6.12, and any kernel display or touch driver
  delivering frames or events to an application.
- Heating, motion, and printing.
- A second printer. Whether `user` is empty on other units is unknown.
