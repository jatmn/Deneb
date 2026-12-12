# Deneb status screen and controller link on one printer

2026-12-12 · **TARGET** · UltiMaker 2+ Connect, attempt 8. This was a
supervised, cold, idle RAM boot of the combined image. The
[package checks](OPENWRT_25.12.6_PACKAGES_2026-12-11.md) describe the
status-only build and its limits. This test covers step 1 piece 6,
startup display and read-only card enumeration.

## Build and boot

The [manual full build](https://github.com/jatmn/Deneb/actions/runs/49018351795)
used commit `00b4aa194ac00751f0e743cf1445a1ec5a590141` and OpenWrt
25.12.6. It reused the host toolchain and rebuilt the target. The artifact
digest, all four checksums and the RAM image and device tree audit passed.
In [build job 150773752928, step 11](https://github.com/jatmn/Deneb/actions/runs/49018351795/job/150773752928),
the [RAM-boot audit at the tested commit](https://github.com/jatmn/Deneb/blob/00b4aa194ac00751f0e743cf1445a1ec5a590141/image/check-ramboot.sh#L164-L169)
reported a 10,522,497-byte image and verified that its final 10,209
bytes matched the compiled device tree. Subtracting that suffix gives
10,522,497 − 10,209 = **10,512,288 bytes** for the raw kernel including
initramfs. The SHA-256 of the complete image was
`c4dd4131eb2e47807045977cf6769ba4674be2d128ae7604809bdbf588a52e3d`.

After a change of network address, staging stopped before writing to
USB. Two serial checks confirmed the address and matched the original
SSH host key and factory hash. Staging added only `p198.bin` to the test
stick. After a read-only remount and cache drop, the readback SHA-256
matched the image.

The owner removed the stick and held reset for the authorized reboot,
then released reset and inserted the stick at the confirmed command
prompt. One process held serial through the RAM boot. The host's monotonic
timer recorded 437 seconds for the USB load including the wait for output
to settle (private attempt 8 record `a8-live.status`, line 26).

The expected CRC32 over `0xa08f81` bytes was `7d04d6ba`. There was
**no exact serial reply**. The automatic check deferred to manual review.
Three separate readings (`704dba`, `d4d6a`, `704da`) were consistent
with missing digits. One other reply ended in `7046baA` followed by
garbled bytes. The parser folded the trailing uppercase letter to
lowercase and flagged a contradiction. The operator discarded that
mixed-case reply and accepted the three partial readings. This gives
weaker evidence for the RAM copy than an exact match. After USB stopped,
the RAM kernel answered on serial 33 seconds after the jump.

## Linux startup timing

These are kernel timestamps from the private attempt 8 serial capture
(`a8-live.raw`, lines counted from 1 by LF). The events are paraphrased.
The capture stays outside the repository.

| Capture line | Seconds from kernel start | Event |
| ---: | ---: | --- |
| 383 | 4.327134 | Linux reported the ILI9341 framebuffer as `fb0` |
| 393 | 10.238262 | Linux launched `/init` |
| 438 | 18.656796 | `procd` entered its init phase |

The interval between the framebuffer report and the init phase was
18.656796 − 4.327134 = 14.329662 seconds. This excludes USB loading.
Neither timestamp measures the first visible pixel.

## Display and controller

- Linux 6.12.112 started `deneb-ui` with `/dev/fb0` (320 × 240, 16 bits
  per pixel) and `/dev/input/event0` open. The owner observed a long black
  interval, then about one second of splash before the main screen.
  Individual progress frames and the time from panel initialization to
  first paint remain unmeasured. The black interval included the USB load.
- The owner saw a red dot after tapping. GPIO 16's FT5422 interrupt
  count increased from 0 to 12. This verifies feedback only. It does not
  repeat the [position test](OPENWRT_25.12.6_TOUCH_2026-12-11.md).
- `deneb-printsvc --status-only` held `/dev/ttyS1`, configured for
  250,000 baud. A temporary, checksum-verified subscriber in RAM read
  seven consecutive status publications on loopback. All reported a
  27.2 °C nozzle, 24.5 °C bed, both targets at zero, no active job and
  no fault. The acknowledgement count rose from 188 to 200. The owner
  described the displayed temperatures as accurate. No independent
  numeric transcription or sensor calibration was made.

## Resource and storage checks

The initial snapshot showed 73,500 KiB available out of 123,412 KiB.
Resident memory was 3,220 KiB for the monitor and 3,804 KiB for the UI.
The same two process IDs remained after USB removal. Dropbear, lighttpd,
Deneb Web, API, mDNS and Digital Factory, dnsmasq, hostapd and odhcpd
were absent from the process check.

`deneb-storage-status` without options returned
`storage=no-writable-volume partitions=2 data_partition=0` and exited 1,
as expected for an unmounted partitioned card. No card provisioning,
enrollment, writable storage, interactive setup or reset was tested.
All eight MTD flags were `0x800` and no MTD device was mounted.

## Return and flash comparison

The owner removed the unmounted stick and authorized the return reboot.
The RAM system confirmed USB storage was absent and reset was released.
Installed Linux 4.14.81 came back with no USB storage. Before and after
the RAM boot, all six SHA-256 hashes matched the
[baseline](OPENWRT_25.12.6_DISPLAY_2026-12-11.md#target--bootloader-observations).
The checks cover U-Boot, its environment, factory, kernel, user and the
first 324 blocks of 65,536 bytes of firmware. They exclude the installed
system's writable overlay.

No internal flash write, controller programming, heating, motion, manual
GPIO change or network configuration change was requested. The RAM test
passed for the status screen and controller link. It does not establish
installation, recovery or print-control behavior.
