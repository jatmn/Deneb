# FT5422 touch input for the Deneb RAM image

2026-12-11 · Step 1, piece 4 · **SOURCE + HOST + TARGET** (one printer).
GPIO 16 delivered touch events at all five screen locations. The stricter
per-tap precision check **FAILED** on five of twenty first contacts.

## What piece 3 contained

The [display build](OPENWRT_25.12.6_DISPLAY_2026-12-11.md) passed its
`SHA256SUMS` check. Its resolved OpenWrt configuration deselects
`kmod-i2c-mt7628`, `kmod-i2c-core`, `kmod-input-core`, `kmod-input-evdev`
and `kmod-input-touchscreen-edt-ft5x06`. None appears in its manifest.
The pinned generic kernel configuration disables I2C and INPUT and the
mt76x8 target did not enable them. The first 9,102,944 bytes of the image
exclude the device tree and contain none of the four touch markers below.

[Patch 005](../../image/patches/005-mt76x8-touch.patch) builds I2C,
I2C_MT7621, INPUT, INPUT_EVDEV, INPUT_TOUCHSCREEN and TOUCHSCREEN_EDT_FT5X06
into the kernel. The EDT driver selects REGMAP_I2C. This uses the existing
Linux sources without a userspace polling loop, raw I2C device or new
package. There is no touch reset or wake GPIO in the tree.

## Why GPIO 16 reached bank 2

The [December 9 probe](OPENWRT_6.12_TARGET_PROBE_2026-12-09.md) saw
falling pulses on GPIO 16 and no events. In Linux 6.12.112,
[the GPIO driver](https://github.com/gregkh/linux/blob/v6.12.112/drivers/gpio/gpio-mt7621.c)
registers banks 0, 1 and 2 in order. Each gets a separate 32-line
[GPIO IRQ domain](https://github.com/gregkh/linux/blob/v6.12.112/drivers/gpio/gpiolib.c#L1765-L1783)
with the same firmware node. A GPIO descriptor lookup uses
`mediatek_gpio_xlate` to select the bank. A direct device-tree interrupt
uses the generic two-cell IRQ translation, which takes a bank-local pin.

[IRQ lookup](https://github.com/gregkh/linux/blob/v6.12.112/kernel/irq/irqdomain.c#L896-L919)
tries a wired domain first, then any matching domain. The list puts new
domains first. All three default to ANY, so bank 2 wins with pin 16.
Changing the pin number alone cannot select bank 0.

The patch marks only bank 0 as `DOMAIN_BUS_WIRED` on
`ultimaker,um2-connect`. The FT5422 is the sole direct GPIO interrupt
consumer. Its specifier stays GPIO 16, falling edge. Descriptor-based
GPIO lookups still use the individual banks. This is specific to this
board and kernel. Revisit it before adding a direct interrupt in another
bank or changing the kernel pin.

## Expected coordinates

The [EDT driver](https://github.com/gregkh/linux/blob/v6.12.112/drivers/input/touchscreen/edt-ft5x06.c)
reports multitouch slots and emulates a pointer with ABS_X, ABS_Y and
BTN_TOUCH. The tree advertises raw X 0–239 and Y 0–319. The Linux
touchscreen size properties set axis limits without scaling the samples.
There is no inversion or swap in the tree.
[Deneb](../../ui/src/drivers/touch_driver.c) asks
[LVGL](https://github.com/lvgl/lvgl/blob/776f4c4983aeaffa9cca2895845f7b3f59ad42da/src/drivers/evdev/lv_evdev.c#L119-L146)
to swap before calibration. On a 320 × 240 display that maps a raw
`(x, y)` to `(clamp(y, 0, 319), clamp(x + 5, 0, 239))`.

## HOST checks

Both patch layers applied with zero fuzz to the pinned OpenWrt and Linux
sources. The printer tree compiled to 9,969 bytes. The RAM-boot audit
rejected the piece 3 kernel with this new tree for all four missing
markers (`i2c-mt7621`, `edt_ft5x06`, `edt,edt-ft5406`, `evdev`).
The self-test also rejected longer marker names, the wrong interrupt,
disabled I2C or touch, incorrect sizes and extra axis transforms.
These checks cannot establish the active bank or the physical orientation.

A host harness ran the pinned `irq_find_matching_fwspec` and the two
lookups from `irq_create_fwspec_mapping` with three simulated simple
domains sharing one node, in reverse registration order. Pin 16 selected
bank 2 before the patch, bank 0 with the printer compatible, and bank 2
with only the Onion compatible. An unrelated firmware node matched none.
The harness stubbed domain registration and token updates.

The standalone C helper opens `/dev/input/event0` read-only and draws
one crosshair at a time on `/dev/fb0`. It samples ABS_X and ABS_Y at the
first SYN_REPORT with BTN_TOUCH down, applies the mapping above, and
advances on release. The test allows 15 pixels per axis for a fingertip
on an 18-pixel-radius target. Synthetic taps at all five centres mapped
exactly. Exchanging the two raw coordinates failed four targets. The
helper stays outside the image and repository.

## HOST — manual full image

The [manual full build](https://github.com/jatmn/Deneb/actions/runs/48929625344)
passed in 568 seconds of build script time. It reused host tools
(`host_tools_source=host-cache`) and built the kernel and packages from
source (`incremental=false`, `target_build_source=built`).

| Item | Result |
| --- | --- |
| Deneb | `5e4c3bab6b77d29d514dbefbb13cba7d9a5f298a`, clean image inputs |
| OpenWrt | `v25.12.6` at `64900e756efa667774214f9c6b17c113222e01f7` |
| Image | `openwrt-ramips-mt76x8-ultimaker_um2-connect-initramfs-ramboot.bin` |
| Length | 9,200,273 bytes (`0x8c6291`) |
| SHA-256 | `4defa7c44c74402074d0cfdf520ed03b2210e71840233cceb6c5774a5fbbd5c0` |
| CRC-32 | `a4eebf63` |

The archive matched the Actions digest and all four files matched
`SHA256SUMS`. The appended DTB matched the locally compiled tree byte
for byte. The resolved OpenWrt configuration matched piece 3 and only
the kernel version fingerprint changed in the package manifest. The
image grew by 87,360 bytes, about 3.6 seconds at 24 kB/s.

## TARGET — RAM boot

The installed 4.14.81 system mounted the stick read-only with the previous
`p3.bin` present. After checking the printer identity, that file’s hash
and a free filename, the host staged `p4.bin` on the stick. The staging
shell’s no-overwrite setting also blocked its cache-drop command after
the read-only remount. A separate readback after dropping caches matched
the SHA-256 above. The owner removed the stick before reboot.

The host used the [piece 3 RAM procedure](OPENWRT_25.12.6_DISPLAY_2026-12-11.md#target--panel-test-on-attempt-5)
with one process holding serial from the authorized reboot to the Linux
console. The owner held reset with the stick out, released it after
option 1 reached the command prompt, then inserted the stick. There
were no blank lines after `usb start`.

| Command | Result |
| --- | --- |
| `usb start` | 444 bytes of reply |
| `fatload usb 0:1 0x80000000 p4.bin` | 386 seconds including the quiet interval, 466 progress marks. The length reply was incomplete |
| `crc32 0x80000000 0x8c6291` | Ten garbled replies. No exact match. Accepted by visual review as detailed below |
| `usb stop`, then `go 0x80000000` | Linux `6.12.112` answered `uname -r` 29 seconds after the jump |

The automatic check stopped for review. It found two consistent partial
readings (`4ebf3`, `4eeb63`) and one contradictory one (`4ef6c`).
Two further fragments, `eef63` and `4ebf6`, were separated from the
expected delimiter by garbled text or a line break. All four consistent
fragments are subsequences of `a4eebf63`, as is the shorter `aeef`.
The manual decision relied on those fragments. The conflicting trailing
`c` remains unexplained. This is weaker evidence than an intact RAM CRC.

## TARGET — event delivery and positions

- The MT7621 adapter reported 100 kHz. The EDT driver bound to
  `0-0038` with dummy VCC and IOVCC regulators. Linux registered
  `generic ft5x06 (66)` as input0. The sole handler was `event0`
  (character device 13:64), with ABS_X 0–239 and ABS_Y 0–319.
- Debugfs showed GPIO 528, bank 0 offset 16, as an IRQ input.
  IRQ 40 was `mt7621-gpio 16 edt-ft5406`. The first 180-second reader
  timed out with the counter still at zero. The owner reported a stationary
  crosshair. The count was 140 by the next reader. The following four
  runs on the same boot ended at 269, 401, 520 and 646.
- All eight MTD devices reported flags `0x800`. None was mounted.
  The reset key was absent. The 6,088-byte helper ran from tmpfs after
  its SHA-256 matched the host copy
  (`d38c229c2ee4eb05a8234ed59581281e72ab34d7cb758c31e8c4f126024f6fe6`).

Each cell gives the first raw pair and the corresponding display position.
A bold position missed the 15-pixel tolerance on at least one axis.

| Target | Run 1 | Run 2 | Run 3 | Run 4 |
| --- | --- | --- | --- | --- |
| Upper left (25,25) | (6,8) → **(8,11)** | (34,24) → (24,39) | (38,35) → **(35,43)** | (35,33) → (33,40) |
| Upper right (294,25) | (17,301) → (301,22) | (27,295) → (295,32) | (33,307) → (307,38) | (21,314) → **(314,26)** |
| Centre (160,120) | (115,159) → (159,120) | (122,157) → (157,127) | (126,158) → (158,131) | (122,161) → (161,127) |
| Lower left (25,214) | (209,35) → (35,214) | (200,18) → (18,205) | (208,25) → (25,213) | (212,26) → (26,217) |
| Lower right (294,214) | (208,303) → (303,213) | (201,313) → **(313,206)** | (219,298) → (298,224) | (225,300) → **(300,230)** |

All 20 presses and releases reached the expected part of the panel with
the UI’s existing swap and calibration. No additional swap or inversion
is indicated. The median position per axis at each target was within
14.5 pixels of its centre. This is a summary of the measurements.

**FAILED — individual first-contact tolerance.** The helper returned 7
on each completed run. The runs had 1, 1, 1 and 2 misses respectively.
The largest absolute errors were 20 pixels horizontally and 18 vertically.
In run 2 the last contact moved to (289,222) before release. The first
position still counts. The test cannot separate fingertip placement from
sensor error. It does not establish pixel accuracy or UI usability.
The Deneb UI was not running.

## TARGET — return and flash comparison

The owner removed the stick and confirmed reset was released before
`reboot`. The console returned to installed Linux 4.14.81 with no USB
storage. The six SHA-256 readings taken immediately before the attempt
and after the return matched each other and the
[piece 3 baseline](OPENWRT_25.12.6_DISPLAY_2026-12-11.md#target--bootloader-observations)
for U-Boot, its environment, factory, kernel, user and the first 324
blocks of 65,536 bytes of firmware (through 0x1440000 exclusive).
The installed system’s writable overlay is outside that comparison.
No flash write, motion, heating, manual pin change or network
configuration change was requested.
