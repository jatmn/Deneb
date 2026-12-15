# ILI9341 framebuffer for the Deneb RAM image

2026-12-11 · Step 1, piece 3 · **SOURCE + HOST + TARGET** on one printer.
Attempts 1–4 failed before the display kernel ran. Attempt 5 showed a
correct full-screen frame. No intact RAM CRC reply was recorded.

## SOURCE — driver and panel

The [probe](OPENWRT_6.12_TARGET_PROBE_2026-12-09.md) confirmed SPI mode 0
and inversion with a userspace writer. The image built the unmodified
[Linux 6.12.112 staging driver](https://github.com/gregkh/linux/tree/v6.12.112/drivers/staging/fbtft)
into the kernel (`FB`, `FB_DEVICE`, `FB_TFT`, `FB_TFT_ILI9341`), with
deferred I/O and the backlight class but no LED GPIO. This avoided the
`kmod-fb` console and font dependencies and `kmod-fb-tft`'s bit-banged SPI. The
[tiny DRM driver](https://github.com/gregkh/linux/blob/v6.12.112/drivers/gpu/drm/tiny/ili9341.c)
targets an Adafruit panel, omits INVON and needs fbdev emulation. Generic
DRM MIPI DBI needs separate initialization firmware. Neither was timed.

- SPI0 CS1 used an 8-bit bus at up to 9,666,600 Hz, CPOL and CPHA clear,
  D/C on GPIO 3. NOR flash remained on CS0 at 40 MHz.
- `fbtft_init_display_from_property` reset GPIO 15 active low, exited
  sleep, waited 120 ms and set COLMOD `0x55`, inversion `0x21` (absent
  from the default init) and display on. Before transfer,
  `fb_ili9341.c:set_var` set MADCTL `0xe8` for 90° rotation and BGR.

## SOURCE — framebuffer contract

[`fb_driver.c`](../../ui/src/drivers/fb_driver.c) checks the visible size
and depth and maps the reported memory shared. The predicted values from
`fbtft_framebuffer_alloc` were confirmed by the standalone helper below.

| Interface | Expected value | UI use |
| --- | --- | --- |
| `FBIOGET_VSCREENINFO` | 320 × 240, 16 bits per pixel | Matches `fb_draw_buffer.h` after swapping the native 240 × 320 axes |
| Red, green, blue offset and length | 11/5, 5/6, 0/5 | RGB565, so the UI does no red/blue swap. BGR applies to the panel only |
| `FBIOGET_FSCREENINFO` | 640 bytes per line, 153,600 bytes total | One shared mapping, with deferred I/O for changed pages |

A 4,096-byte buffer converts pixels to big-endian wire order. It saves
12 KiB over four 4 KiB pages, excluding code, rounding and bookkeeping.

## HOST — checks

The [full build](https://github.com/jatmn/Deneb/actions/runs/48873592165)
passed in 2,188 s with `incremental=false`, `host_tools_source=built`
and `target_build_source=built`.

| Input or measurement | Result |
| --- | --- |
| Deneb commit | `c89dd6ef472db5ee4fdf14d4e18a63aae4ecbb3e`, clean image inputs |
| OpenWrt | `v25.12.6` at `64900e756efa667774214f9c6b17c113222e01f7` |
| File | `openwrt-ramips-mt76x8-ultimaker_um2-connect-initramfs-ramboot.bin` |
| Length | 9,112,913 bytes (`0x8b0d51`), including a 9,969-byte DTB |
| SHA-256 | `c754ef7707385e537c7922149c9f6e3cb7874b05dc24b45deeca30c14ad31df4` |
| CRC-32 | `271f6c5f` |

The image grew by 57,777 bytes over piece 2 (9,055,136 bytes), about
2.4 s at the measured USB rate. The Actions digest, `SHA256SUMS` and
byte comparison of the appended and locally compiled DTB passed.
The RAM audit checked whole driver and OF compatible strings outside
the DTB. It rejected missing or longer names, a missing panel, wrong
SPI mode, pins or rotation, and disabled inversion. The external MIPS
helper passed host checks for five colours, corners and edges.

## HOST — why the recovery menu timed out

**Keep USB storage disconnected until the bootloader command prompt is
confirmed.** On this printer the reset-button menu defaults to USB
recovery. Even a read-only stick can supply an image for a flash write.

The [public Onion code](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/lib_mips/board.c#L2026-L2067)
defaults to normal boot. Disassembly of the saved `u-boot` matching the
hash below showed USB recovery at offset `0x2d24`, input at `0x2d70`,
USB dispatch at `0x2dd4` and command line at `0x2df4`. The polling loop
(`0x2d28`–`0x2dcc`) gives **4.8 s nominal delay** after the menu
(5 × 16 polls × two 30 ms waits), excluding overhead. On attempt 1 the
sender's output file appeared 5.76 s after the last menu capture write.
On replay, the attempt 2 reader recognized only capture 1 of the first
two. Its revision recognized only captures 1–2 of the first three.
A banner alone could not confirm prompt entry.

## TARGET — bootloader observations

Installed Linux 4.14.81 verified `p3.bin` on FAT USB after read-only
remount and cache drop. With reset held, attempt 1 sent only `1` and
reached a failed recovery lookup (no `omega2.bin`). On attempts 2–3 the
stick was out, garbled 115200-baud text prevented menu detection and no
input was sent. Both showed USB lookups. All three returned to Linux.

No flash write was requested. The six hashes matched before testing
and after each return, including all 324 × 65,536-byte firmware blocks.
As in [piece 2](OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md#flash-partition-hash-comparison-before-vs-after),
this excludes the writable JFFS2 overlay.

| Region | SHA-256 before and after each of attempts 1–5 |
| --- | --- |
| u-boot | `3bad2f7da78de0258e8ad0ecab3992ab64f9c9b278eae2968a0153ef71a61110` |
| u-boot-env | `6f5091adda43640a089583cb54821a8a3b452273dcc7faebeccf3792333918f3` |
| factory | `a2f39ccd8bfd758deaba8d0b0c54dc0e8c8e747ee998f10447064ba84d7125b1` |
| kernel | `91ef6ee4ca09c67f3559f37045252d088830bf2fbd69c58122eab34cce884d07` |
| user | `acfece397f9b5df4244541186aa6741734b2156db299f5be3104d532f8547ec4` |
| firmware through 0x1440000 (exclusive) | `ffe3caeef35bdf6fb65cd1363d57f7bca804baff52cac6af2dc060d498102c1c` |

### Command-line entry on one reset

On attempt 4 the stick stayed out. One process held serial at 115200
8N1 across reboot, masked bit 7 and detected the early board banner.
It sent `1` at nominal offsets 3 and 4.5 s, then carriage returns at
6 and 7.5 s. The last reply and an independent blank-line check ended
in `#` and a space, with no Linux prompt. The owner released reset
and inserted the stick.

After entry each step reopened the port. The [piece 2 encoding](OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md#boot-method)
approximated 119 kbaud with byte pairs at 230400 baud (8N1 for bit 4
clear, 8N2 for set), returning to 115200 8N1 for carriage return and
reception. `usb start` reported one device and a prompt. Three extra
carriage returns elicited 31 garbled bytes of restart and bus-scan
text. The host sent `fatload usb 0:1 0x80000000 p3.bin` 9 s later.

**HOST — serial replay.** The port stayed open for 575 s. From the
first read it returned 17,223,339 copies of one 27-byte packet
(465,030,153 bytes, about 70 times wire capacity). Reopening yielded
37,535 more copies in 1.25 s. Tests with Linux printing at 115200 baud
implicated the PL2303-type adapter.

| Adapter state while the printer printed | Bytes read |
| --- | --- |
| Port open, 115200 8N1 | 68, then none |
| Port closed, 115200 8N1 | Buffered bytes once, no repeats |
| Port open, 230400 8N1, 230400 8N2 or 57600 8N1 | 2,365, 2,365 and 416 garbled bytes, no repeats |
| Port closed, 230400 | 1,338,952 in 1.5 s: one packet repeated |

The last state replayed about 890,000 bytes/s across reopening until
fresh output replaced the packet. The suspected 119/115.2 kbaud mismatch
between steps was untested. No fresh load progress was identifiable.
Two private December 9 captures of 10.9 MB loads showed 436 and 499
marks in 452 and 453 s respectively.

**SOURCE.** Public Onion code [repeats eligible commands on empty lines](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/common/main.c#L476-L504).
[`usb` qualifies](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/common/cmd_usb.c#L633-L634)
and [`usb start` restarts the controller](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/common/cmd_usb.c#L467-L476).
[`fatload` does not repeat](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/common/cmd_fat.c#L141-L142).
The restart reply supports at least one repeated `usb start`. The
reason for the subsequent silence remains unknown. The packet resembled
a garbled Linux trace header (`Comm: ksoftirqd/0 Not tainted 4.14.81 #0`).
A bootloader fault reaching stale kernel code via the MIPS exception
vector at `0x80000180` was an unverified hypothesis.

**TARGET.** With reset released the owner removed the stick and
reconnected the adapter. Four reads returned nothing. Length and CRC
remained unverified, so no `go` was sent. The panel stayed blank.
A normal power cycle restored Linux 4.14.81 with matching board name
and all six hashes.

## TARGET — panel test on attempt 5

The same image and stick used the [piece 2 RAM load](OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md#boot-method).
One process held serial through the kernel reply. The only blank-line
prompt check followed an unknown `1` command, before `usb start`.
Stop conditions included 15 s of initial load silence, failed CRC review
or replay above 23,040 bytes/s (twice wire capacity). No replay occurred.

### Load and start

| Step | Result |
| --- | --- |
| Menu entry | Option 1 and the prompt on one reset, stick out, same timings as attempt 4 |
| `usb start` | 468 bytes of reply after the owner released reset and inserted the stick |
| `fatload usb 0:1 0x80000000 p3.bin` | 382 s, 421 `*` marks received |
| `crc32 0x80000000 0x8b0d51` | Six replies, all garbled. Accepted on three partial readings, see below |
| `usb stop`, `go 0x80000000` | Kernel messages followed. `uname -r` answered `6.12.112` 30 s after `go` |

**RAM copy unverified.** The historical rule accepted three partial
readings of at least five digits. `71f6cf`, `21fcf` and `271fc5f`
were subsequences of `271f6c5f`. Three other replies had no digits
immediately after the arrow and ended in `2c5f`, `2c5f` and `265f`.

### Display kernel

| Check on Linux `6.12.112` | Result |
| --- | --- |
| `/proc/fb` | `0 fb_ili9341` |
| Driver properties | `buswidth = 8`, `rotate = 90`, `txbuflen = 4096` |
| Registration, 4.28 s after kernel start | `fb_ili9341 frame buffer, 320x240, 150 KiB video memory, 4 KiB buffer memory, fps=20, spi0.1 at 9 MHz` |
| `/dev/fb0` | Character device 29:0 |
| sysfs | `virtual_size` `320,240`, `bits_per_pixel` `16`, `stride` `640`, `rotate` `90` |
| Memory before the frame was drawn | `MemTotal` 123,496 kB, `MemFree` 102,288 kB, `MemAvailable` 78,148 kB |
| Flash partitions | `flags` `0x800` on all eight, none mounted |
| `/proc/device-tree/keys` | Absent |
| GPIO 3 (`dc`) | Output, high |
| GPIO 15 (`reset`) | Output, active low, released |
| GPIO 19 (backlight) | Not requested by any driver. No backlight device |

### Frame

A 4,804-byte OpenWrt toolchain helper ran from `/tmp` after SHA-256
verification. It stayed outside the image and repository. Both ioctls
reported `fb_ili9341 320x240 16bpp R11:5 G5:6 B0:5 stride=640 size=153600`.
The helper checked the format, wrote one `MAP_SHARED` frame, called
`msync(MS_ASYNC)`, printed `Frame submitted` and exited 0.

The owner's private photo showed a lit, upright panel with a white
outline and midpoint marks on all four edges, red/green upper corners,
blue/white lower corners and red, green, blue, white and black vertical
bars from left to right. This confirmed full coverage without offset
or wrap, channel order and inversion. The owner attributed faint
ghosting in the photo to glare.

### Return to the installed firmware

With USB removed and reset released, the console returned after reboot
to Linux 4.14.81 with the expected board name and no USB storage.
All six hashes matched immediately before and after the test.

### Not measured

A full frame takes at least **127.1 ms** (153,600 × 8 ÷ 9,666,600 Hz),
at most 7.87 frames/s before commands, gaps and deferred I/O. Partial
updates can send fewer rows. `fps=20` sets deferred I/O. Actual timing,
touch, backlight control, the UI and flash installation were untested.
