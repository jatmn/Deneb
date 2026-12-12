# Step 3 — native controller firmware rehearsal

2026-12-11 · **SOURCE + HOST**. Physical programming and recovery remain
**BLOCKED**. No device was connected and no controller was reset.

The [OpenWrt package](../../image/packages/deneb-avr/Makefile) installs
the native verifier separately from the status monitor. It has no init
script. The original SDK build produced a 16,408-byte stripped MIPS
executable that included a write mode.

On 2026-12-12 the RAM package switched to `DENEB_AVR_INSPECT_ONLY`.
It accepts only `--inspect` and compiles out the controller transport,
GPIO reset, receipt handling and programmer. A local OpenWrt MIPS musl
cross-build with `-Os -s` produced a 5,704-byte executable. The full
programmer remains in the host rehearsal. A future hardware rehearsal
requires a separately reviewed build and the supervised checks below.

## Image policy

The [image build on ea45696](https://github.com/jatmn/Deneb/actions/runs/48943524714)
failed after compilation. The verifier scan also rejected the SDK package
on its own. OpenWrt records the installed executable in both the APK database
and `/lib/apk/packages/deneb-avr.list`. The SDK and a [successful stacked
image](https://github.com/jatmn/Deneb/actions/runs/48943455714) contained
the same 39-byte inventory, the absolute path followed by one newline.

The revised scan accepted the SDK package. The inventory exception checks
the exact file name, non-executable mode and byte content. The policy
self-test rejects extra content, an executable list and the same path in
another package list. It still rejects literal references in startup hooks,
helpers and direct links. This static check cannot detect all dynamically
constructed commands.

The RAM policy also requires the inspection-only usage text and rejects
controller options in the binary. The host self-test builds both variants,
inspects the carried HEX, checks the restricted command line, and rejects
both the full programmer and an inspection binary with a write option
appended. These are host checks only.

## Reproduce without hardware

```sh
cmake -S printsvc -B build/avr -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build/avr
build/avr/deneb-motion-firmware-verify --inspect 3<motion-controller/stock/cygnus-marlin.hex
ctest --test-dir build/avr --output-on-failure
```

The new inspection mode validates the HEX on descriptor 3 and exits
before opening the peer. It cannot be combined with programming, session,
baud, receipt or GPIO options. The parser found 71,816 data bytes in 281
pages. The exclusive end of the padded span is `0x11900`. The first
protected byte is `0x3e000`.

The simulated STK500v2 peer received the actual carried HEX as page
transactions and supplied every page for readback. GNU objcopy with
Intel HEX input, binary output and 0xff gap fill independently produced
71,816 bytes with SHA-256
`76f7ae033620434e99989a02cf73962fa08104a31404522115e60c1131aa6e82`.
The peer checked this digest before readback, the last 120 padding bytes
and the untouched byte after the last page. The synthetic full-span
case still covers all 992 application pages and sequence wrap.
Negative tests cover malformed input, addresses in the bootloader,
wrong identity, interruption, receipt failure and readback mismatch.

A Release build exposed that the main host suite performed setup in
assertions and crashed with assertions disabled. Enabling them for that
test executable fixed the run. All 14 tests passed.

## Required supervised checks

First close [stock recovery](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md).
Check backups and hashes, known power and controller state, UART exclusion
and actual reset ownership and polarity. The inherited GPIO interface of
the old system is absent on the RAM image. Do not guess a GPIO number or
pulse a line to identify it. The application and bootloader may use
different baud rates. Confirm the bootloader session and signature
without programming before any separately authorized application write.

Record the reset and lock lifecycle, full readback, controlled interruption
and recovery, application restart and status. Preserve the bootloader.
Software ISP and bootloader replacement remain outside this rehearsal
and require a separate risk review. A simulated peer cannot establish
erase behavior, power-loss recovery or the ability to return to printing.
