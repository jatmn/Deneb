# Backlight and reset button on the Deneb RAM image

2026-12-11 · Step 1, piece 5 · **SOURCE + HOST + TARGET** on one printer.
The owner saw one off/on cycle and heard no buzzer. Linux read both
button levels without rebooting. The two-press timing test **FAILED**
because the capture began during a press and recorded only its release.

## SOURCE — fixed GPIO directions

The [probe](OPENWRT_6.12_TARGET_PROBE_2026-12-09.md) found active-high
GPIO 19 for the backlight and GPIO 38 for reset. PWM left the panel
dark. The [printer tree](../../image/dts/mt7628an_ultimaker_um2-connect.dts)
kept the [Onion tree's](https://github.com/openwrt/openwrt/blob/64900e756efa667774214f9c6b17c113222e01f7/target/linux/ramips/dts/mt7628an_onion_omega2.dtsi)
GPIO mux for `pwm0`, `pwm1` and `wdt`
([pins 18, 19 and 38](https://github.com/gregkh/linux/blob/v6.12.112/drivers/pinctrl/mediatek/pinctrl-mt76x8.c)).
PWM stayed disabled. No consumer requested [buzzer pin 18](CONTROLLER_PROGRAMMING_ROUTE_2026-12-10.md#the-buzzer).

The piece 4 kernel already contained `gpio-export`. OpenWrt's
`CONFIG_GPIO_SYSFS` and [named export patch](https://github.com/openwrt/openwrt/blob/64900e756efa667774214f9c6b17c113222e01f7/target/linux/generic/hack-6.12/800-GPIO-add-named-gpio-exports.patch)
provided stable names under `/sys/class/gpio/`.

| Name | Pin | Direction and meaning |
| --- | --- | --- |
| `deneb-backlight` | 19 | `gpio-export,output = <1>` starts high, matching the bootloader. A value of 0 turns the light off and 1 turns it on. |
| `deneb-reset` | 38 | Omitting the output property selects input. Read 0 for released and 1 for pressed. Setting the property to zero would drive the line low. |

Both directions were fixed. [Linux](https://github.com/gregkh/linux/blob/v6.12.112/drivers/gpio/gpiolib-sysfs.c)
returns `EPERM` on input writes. GPIO 38 had no `/keys` node, key code,
interrupt consumer or timer. The [device profile](../../image/patches/003-ultimaker-um2-connect-device.patch)
excluded `kmod-gpio-button-hotplug`. The [seed](../../image/config.seed)
used [base-files switches](https://github.com/openwrt/openwrt/blob/64900e756efa667774214f9c6b17c113222e01f7/package/base-files/Makefile#L268-L277)
to omit reset, reboot and failsafe handlers. The bootloader still reads
the button before Linux starts.

## HOST — image checks

The patches applied with zero fuzz. The DTB grew from 9,969 to 10,209
bytes, adding only the export node and its two children. The
[RAM audit](../../image/check-ramboot.sh) checked the kernel marker,
mux, consumers, names, polarity, direction and initial value. Only touch
could claim the GPIO interrupt parent. Interrupt maps and extended
specifiers were disallowed.

All eleven altered trees compiled with `dtc` and failed the audit with
the piece 4 kernel prefix. They drove reset low, omitted the initial
output, used a bare output flag, routed the light to pin 18, added
another pin 18 consumer, allowed direction changes with a zero cell,
enabled PWM, restored the Onion key, disabled exports or claimed an
interrupt on pin 19 or 18. The full image passed the added interrupt
checks. [Image policy](../../image/check-image-policy.sh) rejected the
three handlers, both button hotplug packages and the MT7628 PWM module.
A failed GPIO request can skip an export, so availability required a
target check.

The external C sampler read `deneb-reset/value` every 20 ms, seeking to
the start each time. It used monotonic timestamps, a four-minute limit
and ten seconds after release of both presses. Simulated 0.4 s and 8 s
file pulses measured 402 ms and 8,015 ms.

## HOST — manual full image

The [full build](https://github.com/jatmn/Deneb/actions/runs/48934812949)
passed in 571 s (`incremental=false`, `host_tools_source=host-cache`,
`target_build_source=built`).

| Item | Result |
| --- | --- |
| Deneb | `0b35e3dfbda620ac15f101916ddc0229f11a9dbf`, clean image inputs |
| OpenWrt | `v25.12.6` at `64900e756efa667774214f9c6b17c113222e01f7` |
| Image | `openwrt-ramips-mt76x8-ultimaker_um2-connect-initramfs-ramboot.bin` |
| Length | 9,195,585 bytes (`0x8c5041`) |
| SHA-256 | `ef9022ca00b928a2c25b0e54c71496d8c3c8d59f4525717ee6ccc16fec40e23c` |
| CRC-32 | `d00b6d1f` |

The Actions digest, all four `SHA256SUMS` entries and local DTB comparison
passed. All three handler exclusions were set. Compared with
[piece 4](OPENWRT_25.12.6_TOUCH_2026-12-11.md), the package list dropped
only `kmod-gpio-button-hotplug`. The image shrank by 4,688 bytes.

## HOST + TARGET — preparation

Eight host simulations passed, including stops for an unresponsive
prompt, silent load and bad CRC. Installed Linux 4.14.81 verified printer
identity, `p4.bin` and a free filename before staging `p5.bin`. Readback
after read-only remount and cache drop matched the image SHA-256.

## TARGET — RAM boot

One process held serial from reboot to the Linux console. The owner
kept USB out, held reset until the command prompt was confirmed, then
released reset and inserted the stick. As in [piece 3](OPENWRT_25.12.6_DISPLAY_2026-12-11.md#target--panel-test-on-attempt-5),
the host sent no empty line after `usb start`.

| Command | Observation |
| --- | --- |
| `usb start` | 468 bytes of reply |
| `fatload usb 0:1 0x80000000 p5.bin` | 386 seconds including the quiet interval, 464 progress marks. The garbled length reply did not give a matching byte count. |
| `crc32 0x80000000 0x8c5041` | Three consistent partial readings in four replies, no contradictory reading and no intact CRC |
| `usb stop`, then `go 0x80000000` | Linux `6.12.112` answered on serial 30 seconds after the jump |

**RAM copy unverified.** Using the verified file length, the historical
check accepted `d006d`, `d00bd1f` and `d0b61f` as subsequences of
`d00b6d1f`. The shorter `d0b6` did not count.

## TARGET — controls

Both exports had `active_low=0` and no `direction` attribute.

| Debugfs GPIO | Bank / offset | Observation |
| --- | --- | --- |
| 531 | 0 / 19 | `deneb-backlight` output high |
| 550 | 1 / 6 | `deneb-reset` input low |
| 530 | 0 / 18 | No listed consumer |

There was no PWM class, `/proc/device-tree/keys`, button hotplug module,
reset, reboot or failsafe handler, or Dropbear process. Only `event0`
appeared. All eight MTD flags were `0x800` and none was mounted.

A white frame filled the 320 × 240, 16-bit `/dev/fb0`. The 4,792-byte
sampler in tmpfs matched the host SHA-256
(`eb3289fa0dd0688b3667c1fb4b6a06520dbb0f492d269477b1749c48b9228dc5`).
With USB removed and owner approval, the backlight read 1 → 0 → 1
with three seconds off. Debugfs confirmed output high afterward.
The test wrote neither GPIO 18 nor GPIO 38.

### Button observations and timing limit

The owner reported a brief tap and a hold aiming for eight seconds.
The sampler started high, read low after 3,514 ms and stayed low for
the rest of four minutes, including a request to repeat. It returned
3 on timeout. The observed high interval is a lower bound. The missing
onset and other edges prevent measuring either the short press
(50 ms to under 3 s) or long press (at least 6.5 s). The cause is unknown.

The boot ID stayed constant and uptime advanced from 37.35 to 409.51 s.
No button action was observed during this test. Other durations were
covered only by the source checks.

## TARGET — return and flash comparison

With USB out and GPIO 38 low, the authorized reboot returned to Linux
4.14.81 with no USB storage. All six [baseline hashes](OPENWRT_25.12.6_DISPLAY_2026-12-11.md#target--bootloader-observations)
matched before and after, excluding the writable overlay. No internal
flash write, heating, motion or network change was requested.
