# Backlight and reset button on the Deneb RAM image

2026-12-11 · Step 1, piece 5

## SOURCE — fixed GPIO directions

The [board probe](OPENWRT_6.12_TARGET_PROBE_2026-12-09.md) found an
active-high backlight on GPIO 19 and an active-high reset button on
GPIO 38. The PWM probe left the backlight dark. The adjacent GPIO 18
drives [the buzzer](CONTROLLER_PROGRAMMING_ROUTE_2026-12-10.md#the-buzzer).

The [Onion base tree](https://github.com/openwrt/openwrt/blob/64900e756efa667774214f9c6b17c113222e01f7/target/linux/ramips/dts/mt7628an_onion_omega2.dtsi)
selects GPIO for the default `pwm0`, `pwm1` and `wdt` groups
([pins 18, 19 and 38](https://github.com/gregkh/linux/blob/v6.12.112/drivers/pinctrl/mediatek/pinctrl-mt76x8.c)).
The [printer tree](../../image/dts/mt7628an_ultimaker_um2-connect.dts)
keeps that mux and leaves PWM disabled. No consumer requests GPIO 18.

The piece 4 kernel already contained the `gpio-export` marker before
the appended tree. OpenWrt enables `CONFIG_GPIO_SYSFS` and carries a
[named export patch](https://github.com/openwrt/openwrt/blob/64900e756efa667774214f9c6b17c113222e01f7/target/linux/generic/hack-6.12/800-GPIO-add-named-gpio-exports.patch).
The driver requests each line and supplies a stable name under
`/sys/class/gpio/`, independent of the Linux GPIO chip base.

| Name | Pin | Direction and meaning |
| --- | --- | --- |
| `deneb-backlight` | 19 | `gpio-export,output = <1>` starts high, matching the bootloader. A value of 0 turns the light off and 1 turns it on. |
| `deneb-reset` | 38 | Omitting the output property selects input. Read 0 for released and 1 for pressed. Setting the property to zero would drive the line low. |

Neither export permits direction changes. Linux
[checks the direction on value writes](https://github.com/gregkh/linux/blob/v6.12.112/drivers/gpio/gpiolib-sysfs.c)
and returns `EPERM` for inputs. The test only reads GPIO 38. Recheck this
OpenWrt extension and the legacy sysfs interface when upgrading
the kernel.

The printer tree still deletes the Onion `/keys` node. GPIO 38 has no
key code, interrupt consumer or press timer. Piece 4 still shipped
`kmod-gpio-button-hotplug`. The [device profile](../../image/patches/003-ultimaker-um2-connect-device.patch)
now excludes it. The [seed](../../image/config.seed) uses the
[base-files switches](https://github.com/openwrt/openwrt/blob/64900e756efa667774214f9c6b17c113222e01f7/package/base-files/Makefile#L268-L277)
to omit the reset, reboot and failsafe handlers. This removes the Linux
action path for every press duration. The bootloader still checks this
button before Linux starts.

## HOST — image checks

The patches applied with zero fuzz to OpenWrt `v25.12.6`. The compiled
printer tree grew from 9,969 to 10,209 bytes. The only change in the
decompiled tree was the new export node and its two children.

The [RAM-boot audit](../../image/check-ramboot.sh) checks the kernel
marker, default mux selection, disabled PWM, GPIO consumers, names,
polarity, direction and initial output. Its negative fixtures include
routing the backlight to GPIO 18, adding a buzzer consumer, enabling
PWM and setting an output value on GPIO 38. The
[image policy](../../image/check-image-policy.sh) rejects the three
handler paths, both button hotplug packages and the MT7628 PWM module.
The export driver can skip a failed request, so these checks alone
cannot demonstrate that either line is available on the printer.

The host also compiled nine variants of the printer tree with the real
device-tree compiler. Each failed the audit with the piece 4 kernel
prefix. They drove the button low, omitted the initial output, used a
bare output flag, routed the light to GPIO 18, added another consumer
on GPIO 18, supplied a direction-change flag with a zero cell, enabled
PWM, restored the Onion reset key or disabled the export node.

The temporary C sampler opens only `deneb-reset/value` read-only. It
seeks to the start before each read, waits 20 ms between samples and
timestamps transitions with the monotonic clock. It stops ten seconds
after release following both a short and a long press, with a four-minute
limit. A host build reading a test file instead of sysfs measured 402 ms
and 8,015 ms for simulated 0.4 s and 8 s pulses. The helper stays outside
the image and repository.

## HOST — manual full image

The [manual full build](https://github.com/jatmn/Deneb/actions/runs/48934812949)
passed in 571 seconds of build script time. It reused host tools and
built the target from source (`incremental=false`, `host_tools_source=host-cache`,
`target_build_source=built`).

| Item | Result |
| --- | --- |
| Deneb | `0b35e3dfbda620ac15f101916ddc0229f11a9dbf`, clean image inputs |
| OpenWrt | `v25.12.6` at `64900e756efa667774214f9c6b17c113222e01f7` |
| Image | `openwrt-ramips-mt76x8-ultimaker_um2-connect-initramfs-ramboot.bin` |
| Length | 9,195,585 bytes (`0x8c5041`) |
| SHA-256 | `ef9022ca00b928a2c25b0e54c71496d8c3c8d59f4525717ee6ccc16fec40e23c` |
| CRC-32 | `d00b6d1f` |

The archive matched the Actions digest and all four files matched
`SHA256SUMS`. The appended tree matched the local build byte for byte.
All three handler exclusions were set in the resolved configuration.
The only change to the list of package names since
[piece 4](OPENWRT_25.12.6_TOUCH_2026-12-11.md) was the removal of
`kmod-gpio-button-hotplug`. The image shrank by 4,688 bytes.

## TARGET — preparation

All eight host simulations passed with the new filename, length and
CRC, including stops for an unresponsive prompt, silent load and bad
CRC. On installed Linux 4.14.81 the host checked the printer identity,
the previous `p4.bin` hash and a free filename. It staged `p5.bin` on
the USB stick and remounted the stick read-only. A readback after
dropping caches matched the image SHA-256 above. The six flash region
hashes matched the [baseline](OPENWRT_25.12.6_DISPLAY_2026-12-11.md#target--bootloader-observations)
before reboot. RAM boot and physical checks are pending.
