# ILI9341 framebuffer for the Deneb RAM image

2026-12-11 · Step 1, piece 3 · **SOURCE + HOST**. **TARGET** covers bootloader
attempts only. The panel test is pending.

## SOURCE — driver and panel

The [target probe](OPENWRT_6.12_TARGET_PROBE_2026-12-09.md) showed that SPI
mode 0 and inversion work with a userspace writer. This image uses the
unmodified [Linux 6.12.112 fbtft driver](https://github.com/gregkh/linux/tree/v6.12.112/drivers/staging/fbtft)
from the existing OpenWrt pin. Its staging status means we need to recheck
the binding and initialization on kernel upgrades.

- Build `FB`, `FB_DEVICE`, `FB_TFT` and `FB_TFT_ILI9341` into the kernel.
  The driver selects deferred I/O and the backlight class. No LED GPIO
  is assigned to it. OpenWrt's `kmod-fb` also requests virtual terminals,
  console and fonts, and its `kmod-fb-tft` depends on bit-banged SPI. The
  printer has a hardware SPI controller and needs no text console on the LCD.
- The [tiny DRM ILI9341 driver](https://github.com/gregkh/linux/blob/v6.12.112/drivers/gpu/drm/tiny/ili9341.c)
  matches an Adafruit panel and its fixed init omits INVON. It would need
  changes and fbdev emulation. The generic DRM MIPI DBI panel would also
  need a separate initialization firmware file. Neither was built or timed.
- `fbtft_init_display_from_property` resets GPIO 15 active low, leaves sleep,
  waits 120 ms, sets COLMOD to `0x55`, enables inversion (`0x21`) and turns
  the display on. The default driver init omits inversion. Before the first
  transfer, `fb_ili9341.c:set_var` combines 90° rotation and BGR to write
  MADCTL `0xe8`. D/C is GPIO 3. SPI0 CS1 uses an 8-bit bus with a 9,666,600 Hz
  ceiling and neither CPOL nor CPHA. The 40 MHz NOR flash stays on CS0.

## SOURCE — framebuffer contract

[`fb_driver.c`](../../ui/src/drivers/fb_driver.c) opens `/dev/fb0`, checks
the visible size and depth, uses the fixed stride and maps the reported
memory shared. These are predictions from `fbtft_framebuffer_alloc`.

| Interface | Expected value | UI use |
| --- | --- | --- |
| `FBIOGET_VSCREENINFO` | 320 × 240, 16 bits per pixel | Matches `fb_draw_buffer.h` after swapping the native 240 × 320 axes |
| Red, green, blue offset and length | 11/5, 5/6, 0/5 | RGB565, so the UI does no red/blue swap. BGR applies to the panel only |
| `FBIOGET_FSCREENINFO` | 640 bytes per line, 153,600 bytes total | One shared mapping, with deferred I/O for changed pages |

The 4,096-byte SPI transfer buffer replaces the driver's default four pages.
On 4 KiB pages this saves 12 KiB. The driver converts each 16-bit pixel to
big-endian wire order in that buffer. These allocations exclude kernel
code, page rounding and bookkeeping.

## HOST — checks

The [manual full workflow](https://github.com/jatmn/Deneb/actions/runs/48873592165)
passed with `incremental=false`, `host_tools_source=built` and
`target_build_source=built`. Build time was 2,188 seconds.

| Input or measurement | Result |
| --- | --- |
| Deneb commit | `c89dd6ef472db5ee4fdf14d4e18a63aae4ecbb3e`, clean image inputs |
| OpenWrt | `v25.12.6` at `64900e756efa667774214f9c6b17c113222e01f7` |
| File | `openwrt-ramips-mt76x8-ultimaker_um2-connect-initramfs-ramboot.bin` |
| Length | 9,112,913 bytes (`0x8b0d51`), including a 9,969-byte DTB |
| SHA-256 | `c754ef7707385e537c7922149c9f6e3cb7874b05dc24b45deeca30c14ad31df4` |
| CRC-32 | `271f6c5f` |

The whole file grew by 57,777 bytes over the 9,055,136-byte piece 2
artifact, about 2.4 seconds at the measured USB load rate. The downloaded
archive matched the Actions digest and each file matched `SHA256SUMS`.
The appended DTB matched the locally compiled tree byte for byte.

The printer DTS compiled against the pinned OpenWrt includes and Linux
headers. The RAM-boot audit checks the driver name and OF compatible as
whole strings in the kernel separately from the appended DTB. Negative
fixtures include missing or longer names, a missing panel, incorrect SPI
mode, pins or rotation, and disabled inversion.
The standalone test pattern passed host checks for
the five colours, corner placement and outer edges. Its MIPS helper is
external to the image and uses the same two ioctls, `MAP_SHARED` and
`msync(MS_ASYNC)` as the UI.

## TARGET — bootloader observations

On 2026-12-11 the installed Linux 4.14.81 system read back the expected
SHA-256 for `p3.bin` from the FAT USB stick after a read-only remount and
cache drop. The first three attempts to enter the command line returned
to the installed system before the display kernel could run.

- With reset held, the bootloader displayed the recovery menu. The serial
  sender transmitted only `1` for the command line. The console instead
  showed a failed USB firmware lookup. The USB stick had no `omega2.bin`.
- With the stick removed, two attempts to detect the command-line menu
  text at 115200 baud failed because the text was garbled. No menu input
  was sent on either attempt. The console again indicated USB lookups
  while reset was held. The cause is unknown.

For further tests keep USB storage disconnected until the command prompt
is confirmed. No flash write was requested. The six regions below matched
the pre-test hashes after each return to the installed system. As in
[piece 2](OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md#flash-partition-hash-comparison-before-vs-after),
the comparison excludes the installed system's writable JFFS2 overlay.

| Region | SHA-256 before | SHA-256 after each attempt |
| --- | --- | --- |
| u-boot | `3bad2f7da78de0258e8ad0ecab3992ab64f9c9b278eae2968a0153ef71a61110` | `3bad2f7da78de0258e8ad0ecab3992ab64f9c9b278eae2968a0153ef71a61110` |
| u-boot-env | `6f5091adda43640a089583cb54821a8a3b452273dcc7faebeccf3792333918f3` | `6f5091adda43640a089583cb54821a8a3b452273dcc7faebeccf3792333918f3` |
| factory | `a2f39ccd8bfd758deaba8d0b0c54dc0e8c8e747ee998f10447064ba84d7125b1` | `a2f39ccd8bfd758deaba8d0b0c54dc0e8c8e747ee998f10447064ba84d7125b1` |
| kernel | `91ef6ee4ca09c67f3559f37045252d088830bf2fbd69c58122eab34cce884d07` | `91ef6ee4ca09c67f3559f37045252d088830bf2fbd69c58122eab34cce884d07` |
| user | `acfece397f9b5df4244541186aa6741734b2156db299f5be3104d532f8547ec4` | `acfece397f9b5df4244541186aa6741734b2156db299f5be3104d532f8547ec4` |
| firmware through 0x1440000 (exclusive) | `ffe3caeef35bdf6fb65cd1363d57f7bca804baff52cac6af2dc060d498102c1c` | `ffe3caeef35bdf6fb65cd1363d57f7bca804baff52cac6af2dc060d498102c1c` |

## Panel test — pending

The theoretical minimum for a full frame is **127.1 ms** at the SPI
ceiling (153,600 bytes × 8 bits ÷ 9,666,600 Hz), at most 7.87 full frames
per second. Commands, gaps between transfers and deferred I/O add latency.
This estimate covers a full redraw. Partial updates can send fewer rows.
Actual frame time has not been measured on the printer.

With the stick reconnected at the command prompt, use the
[piece 2 RAM load commands](OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md#boot-method)
with `p3.bin` and its length and CRC above. Compare the same six regions before and
after returning to the installed firmware, excluding its writable overlay.
Record boot messages, RAM and both ioctls. The expected frame has a white
outline and edge midpoints, red and green upper corners, blue and white
lower corners and vertical red, green, blue, white and black bars from left
to right. The owner must verify the physical orientation and colours.
No claim here about touch, backlight control, the UI or flash installation.
