# Step 2 — damaged serial reply after the stock load

**TARGET · FAILED, 2026-12-13.** On one UltiMaker 2+ Connect, attempt
19 stopped before the first RAM checksum request. No checksum mismatch
was observed. Neither file was verified in RAM. The [serial workaround](../../image/README.md#unreliable-usb-serial-adapters)
for this particular stop has only been tested on the host.

## HOST — inputs

The [manual full build](https://github.com/jatmn/Deneb/actions/runs/49067820491)
at `d6708c6` supplied the same [Deneb diagnostic](STOCK_RAM_TRANSFERS_2026-12-12.md#host--inputs-and-checks)
as attempts 13 and 14. The artifact digest, internal hashes, build
metadata, diagnostic marker and device tree matched. The [offline
checks](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#offline-checks) passed
for the archive and its extracted application. The saved backups and
controller file matched their hashes. All 41 simulated cases passed
before the attempt. They included a damaged first-load reply but
missed the second-load failure below.

## TARGET — attempt 19

The installed system read both files from the read-only stick. Both
SHA-256 values matched and the automatic recovery filename was absent.
The owner authorized one reboot, including the [quiet wait after USB
stop](INTERACTIVE_RAM_2026-12-13.md#host--restored-usb-sequence) if
needed. The owner held reset with the stick out, then released reset
and inserted the stick at the confirmed bootloader prompt. One process
held serial throughout the attempt.

| Load in order | RAM destination | Expected bytes | Elapsed including quiet | Progress marks |
| --- | --- | ---: | ---: | ---: |
| Deneb diagnostic, `v13.bin` | `0x80000000` | 10,548,481 | 439 s | 571 |
| Stock application, `r12.bin`, data only | `0x84000000` | 21,233,843 | 855 s | 722 |

The second load had the same duration and progress count as attempt
13. Its final serial response lacked both a recognizable prompt and
the partial length field the runner expected. That check ended the
session **before** the Deneb CRC request, USB shutdown or kernel entry.
The previous workaround for a damaged USB shutdown reply never ran.
The elapsed time and progress marks cannot establish the contents of
either RAM buffer.

The owner powered off before removing the stick and restarted with
reset released. The normal Home screen returned without alerts.
The first reader detected a repeated packet and stopped before
transmitting. Resetting the host serial adapter restored communication.
Linux 4.14.81 answered on the expected board with no USB storage present.

All six SHA-256 comparisons matched the baseline before and after.
They cover the bootloader, its environment, factory data, kernel,
user partition and the first 324 blocks of firmware (64 KiB each).
They exclude the writable overlay. The test requested no flash write,
motion or heating. USB recovery and return to stock remain **BLOCKED**.

## HOST — replaying the transfer

The revised private runner passed 45 simulated cases using
pseudo-terminals. The four additions exercised the following decisions.

| Input to the simulated serial port | Result |
| --- | --- |
| Both saved load streams from attempt 13 | Continued to simulated integrity checks |
| Both saved load streams from attempt 19 | Continued despite the damaged final reply |
| Attempt 19 with the second response cut off after the progress marks | Stopped before the CRC request |
| Attempt 19 with an explicit failure appended to the second response | Stopped before the CRC request |

In simulation, the fallback for a damaged prompt required at least
500 progress marks for this diagnostic or 650 for this stock payload.
It examined up to the last 80 bytes after the last run of two or more
progress marks. It required at least eight bytes after trimming
surrounding marks, spaces and line endings. This let the simulator
advance to the next load or checksum request. The thresholds do not
verify a transfer.

The private runner's `fresh_load` calls use 410 and 830 seconds as
estimates for these two files. They were already present in the
attempt 13 runner. For comparison, subtracting the 25-second quiet
interval from the 439 and 855 seconds measured in
[attempt 13](STOCK_RAM_TRANSFERS_2026-12-12.md#target--two-stops-before-execution)
and again above gives about 414 and 830 seconds of loading.
The revised runner's untested hardware path checks for initial output
within 15 seconds and compares total time including quiet against 85%
of each estimate. The simulation shortened the waits and skipped that
minimum. It did not validate the timing rule, USB shutdown or the RAM
read. These settings are not instructions for a live boot.

The private bench runs with `./bench` in the prepared host bundle
(`ram20-private`). It uses no serial device. The new cases are
`both13`, `both19`, `cut19` and `failed19`. The transfer streams came
from private captures. The later CRC and kernel replies were synthetic.
The public checkout does not contain the runner, captures or stock file.
The public [verifier tests](STOCK_RAM_VERIFIER_2026-12-12.md#host--results)
exercise the diagnostic and offline comparison separately.

A real pass still requires a separate integrity check of Deneb after
both loads, execution of Deneb alone and a complete matching stock
length, CRC-32 and SHA-256 from that boot. No further reboot or write
was authorized.
