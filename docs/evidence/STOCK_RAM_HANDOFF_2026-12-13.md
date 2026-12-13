# Step 2 — stock application in the diagnostic RAM window

**TARGET · FAILED, 2026-12-13.** The Deneb diagnostic booted on one
UltiMaker 2+ Connect. It rejected the boot arguments before checking
the stock application in memory. There was no stock checksum to
compare. USB recovery and return to stock remain **BLOCKED**.

## HOST — inputs

The [manual full build](https://github.com/jatmn/Deneb/actions/runs/49067820491)
at `d6708c6` supplied the [Deneb diagnostic](STOCK_RAM_TRANSFERS_2026-12-12.md#host--inputs-and-checks).
The [offline checks](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#offline-checks)
verified the pinned archive and staged application. The five saved
flash regions totalled 32 MiB and matched their hashes. The carried
controller file also matched. The reader passed the [64 simulated
cases](STOCK_RAM_COUNTS_2026-12-13.md#host--regression-test), including
the previous idle prompt, before this run.

## TARGET — attempt 21

The installed system read both files on the read-only stick. Both
SHA-256 values matched and the automatic recovery filename was absent.
The owner approved a RAM boot with USB potentially still active.
The owner held reset with the stick out, released reset at the
confirmed bootloader prompt and then inserted the stick. One reader
held the port from reboot through the stop reply.

The [transfer sequence and limits](STOCK_RAM_COUNTS_2026-12-13.md#supervised-ram-test)
were unchanged. All complete length reports came from the calibrated
reader. Each load requested twelve reports of the same variable.

| File | RAM address | Reported bytes | Matching reports | Time including quiet |
| --- | --- | ---: | ---: | ---: |
| Diagnostic prefix | `0x80000000` | 4,096 | 10 | Short probe |
| Deneb diagnostic | `0x80000000` | 10,548,481 | 10 | 439 s |
| Stock application, data only | `0x84000000` | 21,233,843 | 11 | 855 s |

The first two Deneb CRC requests produced no complete field. The third
returned `b2974b41` over `0xa0f501` bytes at `0x80000000`, an exact
match. No partial results were combined. The host sent `usb stop` once.
The runner tried the calibrated and idle forms before exiting at the
prompt. It had recognized the shorter message with a line ending and
the longer message with an idle prompt separately. The actual reply
combined the shorter message with the idle prompt.

## HOST — checking the reply

Rechecking the saved bytes against the earlier synthetic calibration
found twelve matches for the shorter message, separator and prompt
body. The complete nine-symbol idle prompt matched the prompts after
both full loads and the successful CRC request. The capture also
confirmed the command order and no subsequent load. This establishes
[command return only](STOCK_RAM_COUNTS_2026-12-13.md#host--why-the-usb-check-stopped).
The physical USB state was unknown.

**HOST** Nine private simulations covered the continuation, including
unexpected input, lost echo, wrong kernel, missing or malformed
reports and checksum failures.

## TARGET — one authorized reconnect

The first process had closed the port. The owner confirmed that the
printer had remained powered on and untouched, and explicitly approved
one exception to continuous port ownership. The host checked the
saved replies before reconnecting.

The second process heard no unexpected input for three seconds. It
sent no blank line at the bootloader prompt, performed no further
load and did not repeat the USB commands. It used the original
[diagnostic entry](STOCK_RAM_VERIFIER_2026-12-12.md#source--proposed-handoff)
`go 0x80000000 deneb.stock=${filesize}` and kept the port through the
Linux console. Only Deneb executed.

Linux 6.12.112 answered on the expected board with the stick unmounted.
The kernel reported a missing or invalid handoff. The [original
guard](https://github.com/jatmn/Deneb/blob/d6708c6915c8d37fe627dda36333ca69a22274a1/image/stock-ram/deneb-stock.h)
rejected the argument count, command line or length before any stock
checksum read. The warning does not distinguish those causes.
Eleven complete length reports on serial cannot establish what Linux
received through its argument list.

The owner removed the stick, left reset released, reported no alerts
and approved the return reboot. Installed Linux 4.14.81 answered on
the expected board with USB storage absent. Each of the six SHA-256
values matched its baseline before and after. The comparison covered
the bootloader, environment, factory data, kernel, user partition and
first 324 firmware blocks of 64 KiB each. It excluded the writable
overlay. The test requested no flash write, motion or heating.

## Revised checks

**SOURCE + HOST** The [reply pattern](../../image/stock-ram/stop-reply.ere) now treats the
six calibrated message forms, four prompt forms and two endings
independently. The [host self-test](../../image/stock-ram/selftest.sh)
checks all 48 combinations, including combinations only tested in
simulation. It also rejects missing fields, altered required bytes,
an invalid separator and extra data. The pattern matched the isolated
replies from both attempts 20 and 21 offline.

**HOST** The private reader passed 65 simulated serial cases. Replaying
attempt 21 from the short read through the stop reply reached kernel
entry without a reconnect. The simulated kernel then supplied synthetic
checksums for the offline comparison. The public self-test uses only
synthetic symbols. The private captures stay outside the repository.

**SOURCE** The revised [diagnostic](../../image/stock-ram/deneb-stock.h) leaves
transfer counting to the host. It hashes the same fixed window after
the printer model, RAM size, kernel boundary, memory and reservation
checks. A mismatched SHA-256 produces a warning without printing a
fingerprint of unrelated memory. A match reports only CRC-32 and
SHA-256. The [host comparison](../../tools/check-stock-recovery.sh)
still needs the fresh bootloader length and both digests.

**HOST** The patched setup unit cross-compiled for MIPS32r2 using the pinned
ramips patches and Linux 6.12.112 SDK headers. The host harness
passed with address and undefined behavior sanitizers. A simulated
window holding the privately verified payload produced CRC-32
`458213e4` and the [pinned SHA-256](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#files-and-offsets).
This was a host buffer, separate from the printer test.

## PLANNED — hardware acceptance

Use a new [manual full diagnostic build](../../image/README.md#step-2-diagnostic-build)
and a separately authorized [supervised test](../../image/README.md#step-2-measurements).
Keep one process on serial. The reconnect exception applied only to
attempt 21. The stock transfer count and both checksums must match
in one run before the [RAM prerequisite](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline)
can pass. No flash write is authorized.
