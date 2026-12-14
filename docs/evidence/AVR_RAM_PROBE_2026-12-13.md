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

## Attempt 24 — controller identified, readback failed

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

## Remaining work

The installed application still needs a complete comparison.
The [earlier simulated programming rehearsal](AVR_APPLICATION_REHEARSAL_2026-12-11.md)
covers the carried application. No controller write is part of this test.
