# Step 2 — stock application in the diagnostic RAM window

**TARGET · FAILED, 2026-12-13.** Deneb booted on one UltiMaker 2+
Connect but rejected the arguments before reading stock memory.
No stock checksum was available. Recovery and return to stock were
**BLOCKED**.

## HOST — inputs

The [diagnostic](STOCK_RAM_TRANSFERS_2026-12-12.md#host--inputs-and-checks)
(`d6708c6`), [archive and staged application](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#offline-checks),
five flash backups (32 MiB) and controller file passed verification.
The reader passed [64 simulated cases](STOCK_RAM_COUNTS_2026-12-13.md#host--regression-test)
including the previous idle prompt.

## TARGET — attempt 21

Both files matched SHA-256 on read-only USB. The automatic recovery
name was absent. The owner approved a RAM boot with USB potentially
active, held reset with the stick out and released it before insertion
at the confirmed prompt. One reader held serial through USB stop.

The [loads, addresses and limits](STOCK_RAM_COUNTS_2026-12-13.md#supervised-ram-test)
were unchanged. The calibrated reader recovered complete matching
counts from 10/12 probe, 10/12 Deneb and 11/12 stock reports.
Full loads took 439 and 855 s including quiet.

Two Deneb CRC replies were incomplete. The third alone matched
`b2974b41` over `0xa0f501` bytes at `0x80000000`. The single `usb stop`
reply combined a short message with an idle prompt. The reader knew
only short with line ending or long with idle and exited.

## HOST — checking the reply

The short message, separator and prompt body matched twelve calibration
samples. The nine-symbol idle prompt matched both full loads and the
successful CRC request. The capture confirmed command order and no
further load. This established [command return only](STOCK_RAM_COUNTS_2026-12-13.md#host--why-the-usb-check-stopped).
Nine private simulations covered continuation, unexpected input, lost
echo, wrong kernel, missing or malformed reports and checksum failures.

## TARGET — one authorized reconnect

The owner confirmed continuous power and no intervention, and approved
a one-time exception to continuous port ownership. After checking saved
replies and three seconds without unexpected input, the second process
used the [original entry](STOCK_RAM_VERIFIER_2026-12-12.md#source--proposed-handoff)
`go 0x80000000 deneb.stock=${filesize}`. It sent no blank line, repeated
no load or USB command and held the port through Linux. Only Deneb ran.

Linux 6.12.112 answered on the expected board, stick unmounted. The
[guard](https://github.com/jatmn/Deneb/blob/d6708c6915c8d37fe627dda36333ca69a22274a1/image/stock-ram/deneb-stock.h)
warning could mean argument count, command line or length failure.
The 11 serial counts cannot establish the kernel's arguments.

The owner removed the stick, left reset released, reported no alerts
and approved return. Linux 4.14.81 returned on the expected board,
USB absent. [Six hashes](STOCK_RAM_READ_2026-12-12.md#target--return-to-installed-firmware)
matched baseline before and after, excluding the overlay. No flash
write, motion or heating was requested.

## Revised checks

**SOURCE + HOST** The [reply pattern](../../image/stock-ram/stop-reply.ere)
matched isolated replies from attempts 20 and 21. The [self-test](../../image/stock-ram/selftest.sh)
covered all 48 synthetic combinations (six messages × four prompts ×
two endings), missing fields, altered bytes, bad separator and extra
data. The private reader passed 65 simulations including replay from
probe through stop without reconnect, then synthetic kernel checksums.

**SOURCE** The [revision](../../image/stock-ram/deneb-stock.h) kept the
model, RAM, kernel boundary and reservation guards. The host supplies
the fresh count to the [comparison](../../tools/check-stock-recovery.sh).
The kernel reports CRC-32 and SHA-256 only on a SHA-256 match.
A mismatch warns without fingerprinting unrelated memory.

**HOST** The setup unit cross-compiled for MIPS32r2 with pinned ramips
patches and Linux 6.12.112 SDK headers. The harness passed address and
undefined behavior sanitizers. A private payload in a host buffer
yielded `458213e4` and the [pinned SHA-256](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#files-and-offsets).

## PLANNED — hardware acceptance

The [new build](../../image/README.md#step-2-diagnostic-build) required
a separately approved [single-session test](../../image/README.md#step-2-measurements)
with all three values matching. This RAM check was a prerequisite for
[Phase 0 item 3](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline).
The reconnect exception ended here. No write was authorized.
