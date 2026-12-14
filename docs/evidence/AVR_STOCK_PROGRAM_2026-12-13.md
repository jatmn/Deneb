# Step 3 — stock controller application programming in RAM

**TARGET · PARTIAL · 2026-12-13.** A read-only backup on one printer
showed that the last application page ends in 120 zero bytes. The
restricted programmer now uses that layout. Hardware writes remain
blocked.

**HOST.** A simulated ATmega2560 accepted the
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
same flash across sessions. After testing the unrestricted writer,
the peer replaces its erased-value tail with the observed stock zeros
for the matching refresh.

| Case | Observed result |
| --- | --- |
| Status service owns the UART | Busy, no reset |
| Unrestricted writer’s `0xff` padding | Stock refresh refused at `0x11888` before writing |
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
The restricted profile fills the final 120 bytes with zeros. The
ordinary pre-write and both post-write comparisons include the padding.
The simulated peer checked the
address and size of each write and the first untouched byte at
`0x11900`. The controller bootloader begins at `0x3e000`.

## HOST — initial stock bootloader emulation with erased-value padding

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

The initial passing runs used the host peer from `ab2c528`. The table identifies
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

## TARGET — full controller flash backup

**PASSED for readback on one printer.** Attempt 25 used the
[manual full build](https://github.com/jatmn/Deneb/actions/runs/49206509228)
at `ab2c528` with `avr_program=1`. The image was 10,556,729 bytes,
SHA-256 `7b82bd2ac261a3cd29636e42e3c0be001bd8e66b889ba75d17e88f71d5676aa9`.
**Do not use that build for writes.** Its programmer assumed erased
padding. Only its offline `--inspect` operation ran.

The installed system reported stock 1.5.3, a mounted writable overlay,
the stock print service and no Deneb controller receipt. The owner
approved a RAM boot with possible USB activity at kernel entry.
The [serial workaround](../../image/README.md#unreliable-usb-serial-adapters)
gave four matching file lengths, an exact CRC-32 and a calibrated USB
stop reply with an idle prompt. That confirmed command return only.
Linux 6.12.112 came up with the stick unmounted.

After the owner removed the stick and approved one controller reset,
a temporary read-only build in RAM captured 1,024 full 256-byte pages.
It used the `DENEB_AVR_PROBE_ONLY` source at `c3187a8` with the sparse
comparison replaced by a full flash read followed by comparison of
the HEX bytes. It saved the buffer to RAM only after a successful
session. This private helper is separate from the packaged tools.
Its source SHA-256 was
`9efd4ac1c522dbf06939806c3ee55fa449a3886cd39cedd1ca70cd040da1d098`.
The first transfer hit a shell line limit before stopping status.
Shorter lines succeeded and the executable digest matched.

Seven live readings showed both targets off. The supervisor confirmed
USB absence and reset release, stopped the status service and checked
that no process held the UART. The reader had a 120-second limit.
The invocation in its temporary directory was

```sh
image=/usr/share/deneb/motion-controller/stock/cygnus-marlin.hex
./read --probe 0<>/dev/ttyS1 3<"$image" 4>/sys/class/gpio/deneb-avr-reset/value
```

GPIO 17 read low before and after the session. The tool requested one
20 ms high pulse, matched the ATmega2560 signature and exited zero.
The status service restarted and returned seven fresh readings with
both targets off. The RAM image lacked base64, so the host copied the
same buffer in 16 chunks using hexdump. The private 262,144-byte file
matched the SHA-256 computed in RAM. The helper and capture were removed
from RAM. No controller write, heating or movement was requested.

| Flash range (inclusive) | Host comparison of the backup |
| --- | --- |
| `0x00000–0x11887` | All 71,816 carried application bytes matched |
| `0x11888–0x118ff` | 120 zero bytes outside the application HEX |
| `0x11900–0x3dfff` | All `0xff` |
| `0x3e000–0x3e7ab` | All 1,964 stock bootloader bytes matched |
| `0x3e7ac–0x3e7ff` | 84 zero bytes |
| `0x3e800–0x3ffff` | All `0xff` |

This backup covers controller flash only. It excludes EEPROM, fuses
and lock bits. The [earlier probe](AVR_RAM_PROBE_2026-12-13.md)
compared only bytes specified by the application HEX.

### Return to stock

**TARGET · PASSED for the six Linux flash comparisons.** With the
stick out and reset released, the owner approved one return reboot.
The installed 4.14.81 system answered and reported no USB storage.
Before and after the RAM boot, SHA-256 matched the baseline for
`u-boot`, `u-boot-env`, `factory`, `kernel`, `user` and the first
324 blocks of 65,536 bytes of `firmware` (offsets below `0x1440000`).
The comparison excluded the rest of that partition, including the
writable overlay. It did not test controller recovery.

## HOST — replay with the measured layout

In the same isolated emulator, the old `ab2c528` peer refused a refresh
at `0x11888` before writing. The peer built from `bd8c5e8` passed both
modes. For refresh the harness initialized simulated flash from the
private backup. For recovery it then inverted every bit in the first
71,936 bytes. Each run used two simulated resets and ended with all
262,144 bytes identical to the original backup.

The replay used the commands above with `exact.c` in place of `test.c`
and a read-only copy of the backup as `original.bin`. The private
harness SHA-256 was
`e072a3a52cbab0c363d772ba62bd9bd0aec1b542a00e7d7e29a7203f62c27b00`.
The public protocol test covers the padding change without a backup.

## TARGET — remaining work

**BLOCKED for writes.** Rewriting identical bytes and reading them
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
