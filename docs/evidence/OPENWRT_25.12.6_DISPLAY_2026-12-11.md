# ILI9341 framebuffer for the Deneb RAM image

2026-12-11 · Step 1, piece 3 · **SOURCE + HOST + TARGET** (one printer).
Attempts 1 to 4 did not reach the display kernel. On attempt 5 the panel
showed the test frame with the expected geometry and colours.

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

## HOST — why the recovery menu timed out

**Keep USB storage disconnected until the bootloader command prompt is
confirmed.** On this printer, letting the reset-button menu time out
starts USB firmware recovery. A read-only stick would still allow the
bootloader to read a recovery image and write it to internal flash.

The [public Onion menu code](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/lib_mips/board.c#L2026-L2067)
defaults to normal boot. Offline disassembly of the saved bootloader
matching the `u-boot` SHA-256 below showed a different default. File
offset `0x2d24` initializes the selection to USB recovery. Input replaces
it at `0x2d70`. The branch at `0x2dd4` dispatches to the USB path, while
`0x2df4` handles the command line. With the built-in delay of 5, the loop
at `0x2d28`–`0x2dcc` polls 16 times per count with two 30 ms delays per
miss. That gives **4.8 s of nominal delay** after the menu, excluding
overhead. This is a calculation, not a measured interval from reboot.

On the first attempt the host created the sender's output file 5.76 s
after the last write to the menu capture, already longer than the nominal
delay. On replay, the second attempt's reader recognized the first capture
but missed the second. The revised reader recognized the first two but
missed the third. Matching a recorded banner alone does not establish
when the bootloader accepts input or confirm a command prompt.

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
  while reset was held, consistent with the timeout default above.

No flash write was requested. The six regions below matched
the pre-test hashes after each return to the installed system. As in
[piece 2](OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md#flash-partition-hash-comparison-before-vs-after),
the comparison excludes the installed system's writable JFFS2 overlay.

| Region | SHA-256 before | SHA-256 after each of attempts 1–5 |
| --- | --- | --- |
| u-boot | `3bad2f7da78de0258e8ad0ecab3992ab64f9c9b278eae2968a0153ef71a61110` | `3bad2f7da78de0258e8ad0ecab3992ab64f9c9b278eae2968a0153ef71a61110` |
| u-boot-env | `6f5091adda43640a089583cb54821a8a3b452273dcc7faebeccf3792333918f3` | `6f5091adda43640a089583cb54821a8a3b452273dcc7faebeccf3792333918f3` |
| factory | `a2f39ccd8bfd758deaba8d0b0c54dc0e8c8e747ee998f10447064ba84d7125b1` | `a2f39ccd8bfd758deaba8d0b0c54dc0e8c8e747ee998f10447064ba84d7125b1` |
| kernel | `91ef6ee4ca09c67f3559f37045252d088830bf2fbd69c58122eab34cce884d07` | `91ef6ee4ca09c67f3559f37045252d088830bf2fbd69c58122eab34cce884d07` |
| user | `acfece397f9b5df4244541186aa6741734b2156db299f5be3104d532f8547ec4` | `acfece397f9b5df4244541186aa6741734b2156db299f5be3104d532f8547ec4` |
| firmware through 0x1440000 (exclusive) | `ffe3caeef35bdf6fb65cd1363d57f7bca804baff52cac6af2dc060d498102c1c` | `ffe3caeef35bdf6fb65cd1363d57f7bca804baff52cac6af2dc060d498102c1c` |

### Command-line entry on one reset

On attempt 4 the USB stick stayed out through menu selection. The
following timings describe this run on one printer. The host reused
the entry code from the December 9 probe's local script.

- **Menu input and reception.** One process kept the port open across
  reboot at 115200 8N1. It masked bit 7 of received bytes and detected
  the early board banner without waiting for the garbled menu text.
  At that same rate it sent the ASCII digit `1` at 3 s and 4.5 s after
  detection, then carriage returns at 6 s and 7.5 s (nominal offsets).
- **Prompt confirmation.** After one banner, the last return produced a
  short line ending in `#` and a space. A separate blank-line check
  produced the same ending. Neither response contained a Linux shell
  prompt. The owner released reset and reconnected the stick after
  command-line entry was confirmed.
- **Command transmission.** For `usb start` and
  `fatload usb 0:1 0x80000000 p3.bin`, the host used the
  [piece 2 encoding](OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md#boot-method)
  to emulate the bootloader's approximately 119 kbaud timing. It sent
  each character as a pair of bytes at 230400 baud, 8N1 for bit 4 clear
  or 8N2 for bit 4 set, then switched to 115200 8N1 for the terminating
  carriage return and reception.

After `usb start` reported one storage device and the prompt, the host
sent three carriage returns as a prompt check. The 31-byte reply held
garbled restart and bus-scan text, not a bare prompt. The host typed
`fatload` 9 s later. Each step after command-line entry opened the
serial port and closed it again.

**HOST.** The 575 s load capture held 17,223,339 identical copies of one
27-byte block. That is 465,030,153 bytes, about 70 times what a 115200
baud line carries in 575 s. After reopening the serial port, a 1.25 s
passive read returned 37,535 more copies. The wire cannot carry that
many bytes, so the copies were made on the host side of it. The most
likely source is the host's PL2303-type USB serial adapter. The load
step kept the port open for the 575 s, and the repeats were already
running at its first read. With the installed system at its shell
prompt, printing at 115200 baud, the host tested four adapter states the
same day. Only the last one repeated:

| Adapter state while the printer printed | Bytes read |
| --- | --- |
| Port open, 115200 8N1 | 68, then none |
| Port closed, 115200 8N1 | Buffered bytes once, no repeats |
| Port open, 230400 8N1, 230400 8N2 or 57600 8N1 | 2,365, 2,365 and 416 garbled bytes, no repeats |
| Port closed, 230400 | 1,338,952 in 1.5 s: one packet repeated |

In the last state the adapter returned its most recent packet again
on every read, at about 890,000 bytes per second, across a close and
reopen. A new packet from the printer replaced the repeated one, and the
repeats ended after fresh output arrived. Bootloader output at about
119 kbaud is also garbled at a 115200 baud host, so output that arrived
between two steps of attempt 4 is the likely trigger. That rate pair was
not tested separately.

A new packet replaces the repeated one, so 575 s of unchanged copies
mean the printer sent nothing during the load. A working `fatload`
prints `*` progress marks. Two host captures from the December 9 probe,
not published, hold 436 and 499 marks for 10.9 MB loads that took 452 s
and 453 s. If the adapter made the copies, the block itself is one
packet that the printer sent before the load step. It is not load
output, and a search of the public bootloader's message strings did not
identify it.

**SOURCE.** The public Onion bootloader
[runs the previous command again](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/common/main.c#L476-L504)
on an empty line when that command is marked repeatable.
[`usb` is repeatable](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/common/cmd_usb.c#L633-L634),
and [`usb start`](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/common/cmd_usb.c#L467-L476)
stops and restarts the USB controller.
[`fatload` is not](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/common/cmd_fat.c#L141-L142).
The reply to the carriage returns matches this: the bootloader ran
`usb start` again at least once.

**TARGET.** The owner removed the stick with reset released, then
unplugged and reconnected the adapter. Four reads after that returned no
bytes, so the repeats had stopped, and the console still did not answer.
The loaded length and CRC were unverified, so the host never sent `go`.
The owner saw a blank display before the display kernel could run.

Not established: why the printer stopped answering. On the adapter
attribution above, the one packet that the adapter repeated is the last
thing the printer sent after the reply to the carriage returns. The
repeated `usb start` is the last identified event before the silence.
It is not shown to be the cause.

That packet resembles a garbled Linux 4.14.81 trace header
(`Comm: ksoftirqd/0 Not tainted 4.14.81 #0`). One reading of what the
printer sent, not verified: the bootloader faulted, and the MIPS
exception vector at `0x80000180` ran what the installed kernel had left
in RAM before the reboot.

With the stick out and reset released, the owner power-cycled the
printer normally. The serial console confirmed installed Linux
`4.14.81`, the board name and the factory hash. All six hashes taken
over serial before and after this attempt matched the table above,
including all 324 blocks of 65,536 bytes in the firmware comparison.

## TARGET — panel test on attempt 5

Attempt 5 used the same image, stick and
[piece 2 RAM load commands](OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md#boot-method)
with `p3.bin` and its length and CRC above. The host side changed in
four ways:

- One process kept the serial port open from the reboot until the
  display kernel's console answered.
- The host sent no empty line at the bootloader prompt after `usb start`.
  One carriage return before `usb start` confirmed the prompt. The line
  before it was the unknown command `1`, which the bootloader does not
  repeat.
- The host would have stopped before `go` if `fatload` had printed
  nothing within 15 s or the CRC replies had not matched.
- Serial bytes arriving faster than 23,040 per second, twice what the
  line carries, would have counted as adapter repetition. None occurred.
  During a load the line carries only the progress marks, 421 bytes in
  382 s here. The image itself moves over USB.

### Load and start

| Step | Result |
| --- | --- |
| Menu entry | Option 1 and the prompt on one reset, stick out, same timings as attempt 4 |
| `usb start` | 468 bytes of reply after the owner released reset and inserted the stick |
| `fatload usb 0:1 0x80000000 p3.bin` | 382 s, 421 `*` marks received |
| `crc32 0x80000000 0x8b0d51` | Six replies, all garbled. Accepted on three partial readings, see below |
| `usb stop`, `go 0x80000000` | Kernel messages followed. `uname -r` answered `6.12.112` 30 s after `go` |

**HOST.** No `crc32` reply arrived whole. Three held `71f6cf`, `21fcf`
and `271fc5f` after the arrow. Each is `271f6c5f` with digits missing
and none changed. The other three had no readable digits directly after
the arrow and ended in `2c5f`, `2c5f` and `265f`. The host's rule accepts
three such partial readings of five or more digits. That is weaker than
one exact reading.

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

A 4,804-byte test program, built on the host with the OpenWrt toolchain,
went to `/tmp` over the console. It is not in the repository or the
image. Its SHA-256 matched on the printer before it ran. It calls
`FBIOGET_VSCREENINFO` and `FBIOGET_FSCREENINFO`, refuses any other
format, maps `/dev/fb0` shared, writes one frame and calls `msync`.

- **Both ioctls:** `fb_ili9341 320x240 16bpp R11:5 G5:6 B0:5 stride=640 size=153600`.
- **Exit status:** 0 after `Frame submitted`.
- **Owner's photo of the panel, not published:** white outline on all
  four edges with the edge midpoint marks, a red square upper left,
  green upper right, blue lower left and white lower right, and vertical
  red, green, blue, white and black bars from left to right. The picture
  is upright and fills the screen. The backlight was lit. The owner
  noted that a faint ghost of the pattern in the photo is camera glare.

The outline on all four edges shows that the full 320x240 area is
addressed without offset or wrap. The colours show that the RGB565
channel order and the inversion setting are right.

### Return to the installed firmware

The owner removed the stick with reset released. The host sent `reboot`
to the display kernel and kept the port open, sending nothing, until the
installed system's console came up. It confirmed Linux `4.14.81`, the
board name and no USB storage. All six hashes matched the table above,
including all 324 blocks of the firmware comparison. The same six
matched immediately before the attempt.

### Not measured

The theoretical minimum for a full frame is **127.1 ms** at the SPI
ceiling (153,600 bytes × 8 bits ÷ 9,666,600 Hz), at most 7.87 full frames
per second. Commands, gaps between transfers and deferred I/O add latency.
This estimate covers a full redraw. Partial updates can send fewer rows.
Actual frame time has not been measured on the printer. `fps=20` is the
driver's deferred I/O setting, not a measured rate.

No claim here about touch, backlight control, the UI or flash installation.
