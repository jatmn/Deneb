# FT5422 touch input for the Deneb RAM image

2026-12-11 · Step 1, piece 4 · **SOURCE + HOST**. Printer test pending.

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

## Printer test required

Use the [manual full build](https://github.com/jatmn/Deneb/actions/runs/48929625344)
and the [piece 3 RAM procedure](OPENWRT_25.12.6_DISPLAY_2026-12-11.md#target--panel-test-on-attempt-5).
Keep the stick out through prompt confirmation and remove it before
returning to the installed firmware. Compare all six flash hashes before
and after. Check the IRQ count, the device behind `/dev/input/event0`,
press and release reports, and mapped positions at the centre and four
corners of a test frame. The UI itself belongs to piece 6.
