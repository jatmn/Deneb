# FT5422 touch input for the Deneb RAM image

2026-12-11 · Step 1, piece 4 · **SOURCE + HOST + TARGET** on one printer.
GPIO 16 delivered all 20 presses and releases at five screen locations.
**FAILED** on first-contact precision. Five taps exceeded 15 pixels on
at least one axis.

## What piece 3 contained

The checksummed [display build](OPENWRT_25.12.6_DISPLAY_2026-12-11.md)
omitted `kmod-i2c-mt7628`, `kmod-i2c-core`, `kmod-input-core`,
`kmod-input-evdev` and `kmod-input-touchscreen-edt-ft5x06`. Its kernel
disabled I2C and INPUT. The 9,102,944 bytes before the DTB lacked all four markers
below. [Patch 005](../../image/patches/005-mt76x8-touch.patch) built in
`I2C`, `I2C_MT7621`, `INPUT`, `INPUT_EVDEV`, `INPUT_TOUCHSCREEN` and
`TOUCHSCREEN_EDT_FT5X06`, which selects `REGMAP_I2C`. This required no
new package, polling loop, raw I2C device or touch reset/wake GPIO.

## Why GPIO 16 reached bank 2

The [probe](OPENWRT_6.12_TARGET_PROBE_2026-12-09.md) saw falling pulses
without events. The Linux 6.12.112 [GPIO driver](https://github.com/gregkh/linux/blob/v6.12.112/drivers/gpio/gpio-mt7621.c)
registers banks 0–2 in order, each with a 32-line
[IRQ domain](https://github.com/gregkh/linux/blob/v6.12.112/drivers/gpio/gpiolib.c#L1765-L1783)
on one firmware node. A direct two-cell interrupt uses a bank-local pin.
[IRQ lookup](https://github.com/gregkh/linux/blob/v6.12.112/kernel/irq/irqdomain.c#L896-L919)
prefers wired domains, then the newest matching domain. With all three
set to ANY, pin 16 selected bank 2.

Only on `ultimaker,um2-connect`, the patch marked bank 0
`DOMAIN_BUS_WIRED`. The FT5422 was the sole direct GPIO interrupt
consumer (pin 16, falling edge). Descriptor lookups retained
`mediatek_gpio_xlate`. This result covers that kernel and bank only.

## Expected coordinates

The [EDT driver](https://github.com/gregkh/linux/blob/v6.12.112/drivers/input/touchscreen/edt-ft5x06.c)
emulates ABS_X, ABS_Y and BTN_TOUCH from multitouch slots. The tree
sets X 0–239 and Y 0–319 without scaling, inversion or swapping.
[Deneb](../../ui/src/drivers/touch_driver.c) uses the
[LVGL swap before calibration](https://github.com/lvgl/lvgl/blob/776f4c4983aeaffa9cca2895845f7b3f59ad42da/src/drivers/evdev/lv_evdev.c#L119-L146).
On the 320 × 240 display, raw `(x, y)` maps to
`(clamp(y, 0, 319), clamp(x + 5, 0, 239))`.

## HOST checks

- Both patch layers applied with zero fuzz. The 9,969-byte DTB with
  the piece 3 kernel failed the RAM audit for missing `i2c-mt7621`,
  `edt_ft5x06`, `edt,edt-ft5406` and `evdev`. Longer names, wrong IRQ,
  disabled I2C or touch, wrong sizes and extra transforms also failed.
- A harness ran the pinned `irq_find_matching_fwspec` and both
  `irq_create_fwspec_mapping` lookups with three simulated domains,
  stubbed registration and token updates. Pin 16 selected bank 2 before
  the patch, bank 0 for the printer and bank 2 for Onion alone.
  An unrelated node matched none.
- An external C helper drew 18-pixel-radius crosshairs on `/dev/fb0`,
  read `/dev/input/event0` at the first SYN_REPORT with BTN_TOUCH down
  and advanced on release. All five synthetic centres mapped exactly.
  Reversing raw coordinates failed four targets.

## HOST — manual full image

The [full build](https://github.com/jatmn/Deneb/actions/runs/48929625344)
passed in 568 s (`host_tools_source=host-cache`, `incremental=false`,
`target_build_source=built`).

| Item | Result |
| --- | --- |
| Deneb | `5e4c3bab6b77d29d514dbefbb13cba7d9a5f298a`, clean image inputs |
| OpenWrt | `v25.12.6` at `64900e756efa667774214f9c6b17c113222e01f7` |
| Image | `openwrt-ramips-mt76x8-ultimaker_um2-connect-initramfs-ramboot.bin` |
| Length | 9,200,273 bytes (`0x8c6291`) |
| SHA-256 | `4defa7c44c74402074d0cfdf520ed03b2210e71840233cceb6c5774a5fbbd5c0` |
| CRC-32 | `a4eebf63` |

The Actions digest, all four `SHA256SUMS` entries and local DTB comparison
passed. Piece 3's resolved configuration matched. Only the kernel version
fingerprint changed in the manifest. Growth was 87,360 bytes (about 3.6 s
at 24 kB/s).

## TARGET — RAM boot

Installed Linux 4.14.81 verified `p3.bin` before staging `p4.bin`. The
no-overwrite setting blocked the first cache drop. A separate readback
after read-only remount and cache drop matched the image SHA-256.
The [single-process RAM test](OPENWRT_25.12.6_DISPLAY_2026-12-11.md#target--panel-test-on-attempt-5)
kept USB out until reset was released at the confirmed command prompt
and sent no blank lines after `usb start`.

| Command | Result |
| --- | --- |
| `usb start` | 444 bytes of reply |
| `fatload usb 0:1 0x80000000 p4.bin` | 386 seconds including the quiet interval, 466 progress marks. The length reply was incomplete |
| `crc32 0x80000000 0x8c6291` | Ten garbled replies. No exact match. Accepted by visual review as detailed below |
| `usb stop`, then `go 0x80000000` | Linux `6.12.112` answered `uname -r` 29 seconds after the jump |

**RAM copy unverified.** Automatic review stopped on two partial matches
(`4ebf3`, `4eeb63`) and a contradiction (`4ef6c`). Manual review accepted
the matches plus `eef63` and `4ebf6` separated from the delimiter by
garbled text or a line break. Those four fragments and the shorter
`aeef` are subsequences of `a4eebf63`. The conflicting `c` is unexplained.

## TARGET — event delivery and positions

- MT7621 ran at 100 kHz. EDT bound to `0-0038` with dummy VCC and IOVCC.
  Linux registered `generic ft5x06 (66)` as input0 with only `event0`
  (13:64) and the expected raw ranges. The reset key was absent.
  All eight MTD devices reported `0x800` and none was mounted.
- The external 6,088-byte helper ran from tmpfs after SHA-256 verification
  (`d38c229c2ee4eb05a8234ed59581281e72ab34d7cb758c31e8c4f126024f6fe6`).
  Debugfs showed GPIO 528 (bank 0, offset 16) and IRQ 40
  `mt7621-gpio 16 edt-ft5406`. The first 180 s reader timed out at zero
  interrupts with a stationary crosshair. The next reader started at
  140. Four runs on that boot ended at 269, 401, 520 and 646.

Each cell shows raw first contact → display position. **Bold** marks a
miss beyond 15 pixels per axis.

| Target | Run 1 | Run 2 | Run 3 | Run 4 |
| --- | --- | --- | --- | --- |
| Upper left (25,25) | (6,8) → **(8,11)** | (34,24) → (24,39) | (38,35) → **(35,43)** | (35,33) → (33,40) |
| Upper right (294,25) | (17,301) → (301,22) | (27,295) → (295,32) | (33,307) → (307,38) | (21,314) → **(314,26)** |
| Centre (160,120) | (115,159) → (159,120) | (122,157) → (157,127) | (126,158) → (158,131) | (122,161) → (161,127) |
| Lower left (25,214) | (209,35) → (35,214) | (200,18) → (18,205) | (208,25) → (25,213) | (212,26) → (26,217) |
| Lower right (294,214) | (208,303) → (303,213) | (201,313) → **(313,206)** | (219,298) → (298,224) | (225,300) → **(300,230)** |

All four runs returned 7 with 1, 1, 1 and 2 misses respectively. Maximum
absolute error was 20 pixels horizontally and 18 vertically. Per-axis
medians at each target were within 14.5 pixels. Run 2's last tap moved
to (289,222) before release, after the scored sample. The test supported
the existing axis mapping but could not separate fingertip placement
from sensor error. The UI was absent and usability was untested.

## TARGET — return and flash comparison

After USB removal and reset release, reboot returned to Linux 4.14.81
without USB storage. All six [baseline hashes](OPENWRT_25.12.6_DISPLAY_2026-12-11.md#target--bootloader-observations)
matched before and after, excluding the writable overlay. No flash write,
motion, heating, manual pin or network change was requested.
