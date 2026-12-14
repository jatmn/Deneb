# Step 3 — stock controller application programming in RAM

**SOURCE + HOST · 2026-12-13.** A simulated ATmega2560 accepted the
carried application. A second session lost the reply to a page write
and left one byte damaged. The ordinary refresh refused the changed
application. A separate recovery session restored it over the same
simulated bootloader. No physical controller was programmed.

## HOST — reproduction

From the repository root on Linux, run the following with a C compiler,
CMake and the print service host dependencies.

```sh
cmake -S printsvc -B build/avr -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/avr --parallel
ctest --test-dir build/avr --output-on-failure
bash image/check-image-policy-selftest.sh
bash image/check-ramboot-selftest.sh
```

All 22 host tests and both image self-tests passed. The
[protocol test](../../printsvc/tests/test_motion_firmware_verify.c)
binds the test build to a pseudo-terminal and a pipe. The image policy
test builds the production variant with fixed device paths. It rejects
unrelated descriptors and a valid HEX with two data bytes swapped, even
though that preserves the length and Intel HEX record checksum.

The earlier [application rehearsal](AVR_APPLICATION_REHEARSAL_2026-12-11.md)
supplies the initial simulated flash contents. The new cases use the
same flash across sessions.

| Case | Observed result |
| --- | --- |
| Status service owns the UART | Busy, no reset |
| Matching application | Active-high reset, 250000 baud, signature check, 281 page reads, 281 writes and 281 readbacks before leaving programming mode |
| Missing acknowledgement on page 140, counting from zero | Timeout with no retry or leave request |
| Ordinary refresh after that interruption | Mismatch at byte `0x08c00` before any write |
| Recovery with a wrong signature | Refused before writing |
| Recovery with the expected signature | Restarted at page zero and verified all 281 pages |
| Fault in the first padding byte during recovery | Mismatch at `0x11888` with no leave request |

The parsed application covers 71,816 consecutive bytes. Its SHA-256
is `76f7ae033620434e99989a02cf73962fa08104a31404522115e60c1131aa6e82`.
The final page includes 120 additional bytes set to `0xff`. The
pre-write comparison covers only the application. The post-write
comparison includes the padding. The simulated peer checked the
address and size of each write and the first untouched byte at
`0x11900`. The controller bootloader begins at `0x3e000`.

## TARGET — remaining work

**BLOCKED for writes.** The [read-only test](AVR_RAM_PROBE_2026-12-13.md)
established that the real controller answered a reset and 281 full-page
reads. It did not establish page erase behavior, application restoration
or the state of the padding. Rewriting identical bytes and reading them
back would not alone distinguish a successful erase and write from a
device ignoring the write.

The [stock USB recovery](STOCK_USB_RECOVERY_2026-12-13.md) restored
Linux services. It did not demonstrate repair of damaged AVR firmware.
The simulated recovery requires a responsive controller bootloader.
It cannot establish what happens after a power loss or a bootloader
timeout. Withholding a leave request cannot prevent autonomous restart.
The [ISP route](CONTROLLER_PROGRAMMING_ROUTE_2026-12-10.md) is unproven.

Apply the [write conditions](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline)
before any hardware write. Record actual reset and UART ownership,
programming, independent readback, application restart and fresh idle
reports separately. Interruption, recovery and any work on a bootloader
need their own risk review and authorization.
