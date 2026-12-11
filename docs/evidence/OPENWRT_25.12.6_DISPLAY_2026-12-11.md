# ILI9341 framebuffer for the Deneb RAM image

2026-12-11 · Step 1, piece 3 · **SOURCE + HOST**. The panel test is pending.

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

The printer DTS compiled against the pinned OpenWrt includes and Linux
headers. The RAM-boot audit checks the driver name and OF compatible in
the kernel separately from the appended DTB. Negative fixtures include
a missing driver, a missing panel, wrong SPI mode, pins, rotation and
disabled inversion. The standalone test pattern passed host checks for
the five colours, corner placement and outer edges. Its MIPS helper is
external to the image and uses the same two ioctls, `MAP_SHARED` and
`msync(MS_ASYNC)` as the UI.

## TARGET — pending

Use the [piece 2 procedure](OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md#boot-method)
with the manual full build. Compare the same six flash regions before and
after returning to the installed firmware, excluding its writable overlay.
Record boot messages, RAM and both ioctls. The expected frame has a white
outline and edge midpoints, red and green upper corners, blue and white
lower corners and vertical red, green, blue, white and black bars from left
to right. The owner must verify the physical orientation and colours.
No claim here about touch, backlight control, the UI or flash installation.
