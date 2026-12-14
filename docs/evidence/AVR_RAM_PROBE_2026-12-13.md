# Step 3 — controller readback from the RAM image

**SOURCE + HOST · 2026-12-13.** The [separate profile](../../image/README.md#step-3-controller-readback)
uses the existing STK500v2 verifier. Its build excludes flash programming
and receipt handling. The [stock GPIO and serial configuration](CONTROLLER_PROGRAMMING_ROUTE_2026-12-10.md#pins)
supplies the intended pin, polarity and baud rate. The controller reset
line is separate from the reset button on GPIO 38.

## Host checks

```sh
bash image/check-image-policy-selftest.sh
bash image/check-ramboot-selftest.sh
cmake -S printsvc -B build/avr -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/avr
ctest --test-dir build/avr -R firmware-verify --output-on-failure
```

The image checks accepted the diagnostic fixture and rejected a wrong
pin, inverted polarity, asserted initial reset and the extra GPIO in
a normal image. The policy test rejected mixing the diagnostic with
a target cache or either other profile. It also rejected the probe
binary in the normal image and the inspection binary in the probe image.

The host test ran the restricted binary on a Linux pseudo-terminal.
With the status service's serial lock held, the probe returned busy
without writing the simulated reset line. With the lock available,
the peer observed high then low, the settling interval and 250000 baud.
It dropped the first sign-on and returned a stale sequence on the second.
The probe then signed on, matched the three signature bytes, read the two
populated ranges of a synthetic application and left the session.
The original serial speeds were restored. A socket peer was refused.
The Release test keeps assertions enabled and checks a 15–100 ms window
for the nominal 20 ms pulse to allow for host scheduling delay. All
probe sessions that acquire the port check the settling interval and
both serial speeds before controller entry. When the simulated peer dropped
or corrupted the entry reply, the next command left the session without
reading the signature or application. The probe retained the original
error. Closing the output pipe before the signature report also allowed
the session to finish and the serial speeds to be restored.

## Initial manual full build

**HOST** The [manual image run](https://github.com/jatmn/Deneb/actions/runs/49191502298)
at `b42391f02486a1f52225720e45facf8b7c40f6e8` used the host toolchain
cache and rebuilt the target. The archive digest and all four inner
checksums matched. The 10,554,681-byte RAM image has SHA-256
`2661802c5376d604540dbeba2f0a43c31e19c2e810c7de7e8156009a8c52ec61`
and CRC-32 `c6d07a38`. Its appended device tree passed the probe audit.
The embedded filesystem contained the readback verifier and the same
carried HEX as the checkout. Only the status service and touchscreen
had Deneb startup links. This build predates the changes to job control
and session cleanup and stayed on the host.

## Attempt 24 — initial readback failed

**TARGET · PARTIAL · 2026-12-13.** One 2+ Connect running stock 1.5.3
booted the [full probe build](https://github.com/jatmn/Deneb/actions/runs/49193813426)
at `823f64ffcd9c5c7bd9c8e8d16f36c4f0e3121c85`. The only changes through
`8101bd5` were to the host test and this record. The build metadata
reported a fresh target and `avr_probe=1`. The archive checksum, all
four inner checksums, the compiled device tree and startup service
checks passed. The RAM image was 10,555,289 bytes with CRC-32
`bfd102c4` and SHA-256
`0b25bec1c73bd35595e6c369cdd87dfb62b1c427aae97f67e75719c03541596f`.
The digest matched in temporary storage and on the read-only USB stick.

One process held the console from the approved reboot into Linux.
The [serial workaround](../../image/README.md#unreliable-usb-serial-adapters)
recovered 12 matching length reports for the 4 KiB read, seven for
the full image and the exact CRC on the first query. The USB stop
message and idle prompt matched a calibrated combination. This established
command return only. The owner had approved kernel entry with USB
potentially still active. Linux confirmed the stick was unmounted.

The status service owned the controller port. The reset export reported
`active_low=0` and `value=0`. Offline inspection counted 71,816 application
bytes across 281 pages. After the owner removed the stick and approved
one controller reset, seven readings showed advancing acknowledgements
and zero heater targets. The supervisor stopped the service and checked
that no process held the port before running `--probe`.

The probe requested one 20 ms reset pulse. The physical pulse width
was not measured. The three signature bytes matched the ATmega2560.
The verifier then reported an invalid STK500v2 reply (exit 9). It did
not identify the command or page, so neither a firmware match nor a
byte mismatch was established. GPIO 17 read low again. After the
service restarted, seven fresh readings showed advancing acknowledgements,
27.9 °C at the nozzle, 25.1 °C at the bed and both targets off.

### Locating the failed command

**TARGET.** With separate permission for one more reset on the same
RAM boot, a temporary read-only build reported the failing command,
sequence, page and status. The supervisor checked the executable digest
in temporary memory, repeated the idle and port checks and removed the
helper after the run.

The signature and the first 280 pages passed. The final page starts
at byte `0x11800`. The read of 136 bytes there (command `0x14`, sequence
55) returned a 139-byte response body with a valid frame checksum but
trailing status `0x20`. The verifier rejected it. The attempt to leave
the session reused sequence 55 and timed out. GPIO 17 read low and
seven live readings resumed after the monitor restarted. This error
was on the controller UART, after the USB transfer and Linux boot.

**HOST.** The revised verifier reads full, aligned 256-byte pages,
skips empty pages and compares only the addresses supplied in the HEX.
It still rejects a bad trailing status and advances the sequence after
a complete, checksum-valid error reply. The simulated peer checks the
full request, including the last application page below the boot area.
A separate case returns `0x20` on the final read and requires both a
protocol error and a fresh sequence for the exit command. All 22
Release host tests passed.

### Full-page readback passed on the same boot

**TARGET · PASSED for readback on one printer.** The owner separately
approved one reset for this comparison. The RAM image remained unchanged.
The supervisor transferred the revised verifier to temporary memory,
checked its SHA-256 and ran it there. The executable built from
`printsvc/src/motion_firmware_verify.c` with `DENEB_AVR_PROBE_ONLY`
using the OpenWrt MIPS 24Kc musl toolchain. The source SHA-256 was
`b669c81f52cfcde012d6087fe3ac25e7d3ded9e54ae0f036b1081804a68972b7`
and the executable SHA-256 was
`a68fa79bafff77b12012af356dbf19b9a373d4064b4e3f91c3d75ed66a33afa3`.

After the same idle, reset and serial ownership checks, the verifier
matched the signature and all 71,816 bytes specified in the HEX, then
left the session successfully (exit 0). The last page supplied 136
bytes to compare. Its other 120 bytes were read but excluded from the
comparison. GPIO 17 read low, the monitor restarted and seven fresh
readings showed increasing acknowledgements and both heater targets
off. The supervisor removed the temporary helper. No controller
firmware was written, and no heating or motion was requested.

### Return to stock

**TARGET · PASSED for the six compared regions.** With the stick out
and reset released, the owner approved one reboot. The installed
4.14.81 kernel on the Omega2+ answered and reported no USB storage.
Before and after the RAM test, SHA-256 matched the baseline for
`u-boot`, `u-boot-env`, `factory`, `kernel`, `user` and the first
324 blocks of 65,536 bytes of `firmware` (offsets below `0x1440000`).
The rest of that partition was outside this comparison. These are
storage checks on the Linux board, separate from controller readback.

## Scope of the UART result

The target runs above predate the UART cleanup change at `ab2c528`.
The read-only profile can now return exit 15 instead of success if
the saved UART settings or flags cannot be restored. The
[host test](AVR_STOCK_PROGRAM_2026-12-13.md) injects a restore failure
in the programmer build, which uses the same cleanup path. The
printer test did not exercise this change.

## Remaining work

The [earlier simulated programming rehearsal](AVR_APPLICATION_REHEARSAL_2026-12-11.md)
covers the carried application. Actual programming, interruption and
recovery remain untested. The full-page result covers the temporary
executable. The original image still contains the short-read verifier.
