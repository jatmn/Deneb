# Step 3 — stock controller application programming in RAM

**SOURCE + HOST · 2026-12-13.** A simulated ATmega2560 accepted the
carried application. A second session lost the reply to a page write
and left one erased page. The ordinary refresh refused the changed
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
| Timeout on the first pre-write read | No write or leave request |
| Missing acknowledgement after erasing page 140, counting from zero | Timeout with no retry or leave request |
| Ordinary refresh after that interruption | Mismatch at byte `0x08c00` before any write |
| Recovery with a wrong signature | Refused before writing |
| Interrupted recovery | Half of page 80 programmed, page 140 still erased, no retry or leave request |
| New recovery with the expected signature | Restarted at page zero and verified all 281 pages |
| UART driver refuses to restore the saved speed after verification | Exit 15 and no success message |
| Signature changes between write and verification | Refused the second session without a leave request |
| Fault in the first padding byte during recovery | Mismatch at `0x11888` with no leave request. The subsequent ordinary refresh refused it before writing |

The parsed application covers 71,816 consecutive bytes. Its SHA-256
is `76f7ae033620434e99989a02cf73962fa08104a31404522115e60c1131aa6e82`.
The final page includes 120 additional bytes set to `0xff`. The
ordinary pre-write and both post-write comparisons include the padding.
The simulated peer checked the
address and size of each write and the first untouched byte at
`0x11900`. The controller bootloader begins at `0x3e000`.

## HOST — stock bootloader emulation

In an isolated host test, Debian simavr 1.6 ran the ATmega2560
[bootloader from the stock image](CONTROLLER_PROGRAMMING_ROUTE_2026-12-10.md#source-the-stock-firmware-image)
at `0x3e000` with a simulated 16 MHz clock and UART 2. The private
harness connected that UART to the test executable by pseudo-terminal,
translated reset edges into emulator resets and masked RAMPZ to two
address bits for the emulated 256 KiB flash. Without that workaround
the emulator crashed on an out-of-range address. The stock binary and
harness are outside the repository. This check is separate from CTest.

**FAILED** at `0fba1d8`. Both write modes received the final write
acknowledgement. The next full-page read returned a valid frame with
trailing status `0xff`. The tool rejected it. The emulator memory
already matched the application.

**PASSED in emulation** after starting a fresh session for verification.
The tool retained the serial locks, pulsed reset a second time without
sending a leave command, signed on and checked the signature again.
It still required both success bytes on every page read. Refresh began
with the stock application and recovery began with the entire 71,936-byte
span set to zero. Both runs finished with matching application bytes
and padding. The sentinel byte at `0x11900` and the 1,964 loaded bootloader
bytes matched their initial values. This does not establish that the
physical controller has the same bootloader or erase behavior.

### Private harness and commands

The passing runs used the host peer from `ab2c528`. The table identifies
the private harness revision and stock inputs by SHA-256. The first
failing run used the earlier peer and diagnostic tracing. The harness
does not ship in this repository, so these are records of the local
experiment. Only the CTest peer cases above run from a public checkout.

| Input | SHA-256 |
| --- | --- |
| Harness `test.c` for the passing runs | `efe48b79edc8bd4af9e45b7e090a75640039cd2fbed9809449ec3b244101f3ae` |
| Container launcher `run` | `3ba12f2eef059ff487b0c76b69ea9f4996c0ee9b26977326e7138420894d31d4` |
| Stock bootloader HEX | `6d55e8f32ac6c193eb4f51f23df1022ab4bc062f8a929c4d99b341a9d1f300b0` |
| Stock bootloader flat binary `loader` | `b3a3865d25bde5e0d0eb97143c824626583267d41b15cc84eeea3836473b56d5` |

The working directory was private. `boot` names the stock loader HEX
identified above, `image.hex` is a copy of the carried application and
`peer` is a copy of the Release `deneb-avr-program-test-peer`.
The `sys` directory contains the extracted Debian amd64
`libsimavr-dev` and `libsimavr2` packages (`1.6+dfsg-3+b3`) with their
runtime libraries. The following commands show the build and both
invocations with the launcher expanded.

```sh
objcopy -I ihex -O binary --gap-fill=0xff "$boot" loader
objcopy -I ihex -O binary image.hex app
cc -O2 -Isys/usr/include/simavr test.c -Lsys/usr/lib/x86_64-linux-gnu -lsimavr -lutil -o simulate
for mode in --recover-stock --program-stock; do
    timeout 85 docker run --rm --network none --pull=never --cap-drop ALL \
        --read-only --security-opt=no-new-privileges --user 1000:20 \
        --pids-limit 8 --memory 128m -v "$PWD":/sim:ro -w /sim \
        -e LD_LIBRARY_PATH=/sim/sys/usr/lib/x86_64-linux-gnu \
        debian:trixie-slim ./simulate "$mode"
done
```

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
