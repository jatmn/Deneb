# Step 2 — damaged serial reply after the stock load

**TARGET · FAILED, 2026-12-13.** Attempt 19 on one UltiMaker 2+ Connect
stopped before any RAM checksum request. Neither file was verified in
RAM. The [fallback](../../image/README.md#unreliable-usb-serial-adapters)
below has **HOST** evidence only.

## HOST — inputs

The [attempt 13 build and files](STOCK_RAM_TRANSFERS_2026-12-12.md#host--inputs-and-checks)
(`d6708c6`) passed artifact, metadata, marker, device tree and hash
checks. The [archive and payload](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#offline-checks),
backups and controller file passed. All 41 simulated cases passed but
covered damage only to the first load reply.

## TARGET — attempt 19

Both files matched SHA-256 on read-only USB. The automatic recovery
name was absent. The owner approved one reboot including the
[USB stop wait](INTERACTIVE_RAM_2026-12-13.md#host--restored-usb-sequence),
held reset with the stick out and released it before insertion at the
confirmed prompt. One process held serial.

| Load | Address | Expected bytes | Time including quiet | Marks |
| --- | --- | ---: | ---: | ---: |
| Deneb `v13.bin` | `0x80000000` | 10,548,481 | 439 s | 571 |
| Stock data `r12.bin` | `0x84000000` | 21,233,843 | 855 s | 722 |

The stock load matched attempt 13 in duration and marks but lacked
both prompt and partial length. The runner stopped before Deneb CRC,
USB stop or kernel entry. Neither time nor marks verifies RAM.

The [return sequence](STOCK_RAM_TRANSFERS_2026-12-12.md#target--return-and-comparison-scope)
again restored Home without alerts. Replay stopped the first reader
before transmission. Resetting the adapter restored Linux 4.14.81
contact on the expected board, USB absent. Six hashes matched baseline
before and after, excluding the overlay. No flash write, motion or
heating was requested. USB recovery and return to stock remained **BLOCKED**.

## HOST — replaying the transfer

Private `ram20-private` ran `./bench` on pseudo-terminals. All 45 cases
passed. Four additions used private captures with synthetic later CRC
and kernel replies.

| Cases | Result |
| --- | --- |
| `both13`, `both19` | Both saved load streams reached simulated integrity checks. |
| `cut19`, `failed19` | Truncation after progress marks or an appended error stopped the run before CRC. |

For a damaged prompt, simulation required ≥500 diagnostic or ≥650 stock
marks. It inspected up to 80 final bytes after the last run of at
least two marks. At least eight bytes had to remain after trimming
marks, spaces and line endings.

The `fresh_load` estimates were 410/830 s. Subtracting 25 s quiet
from [attempt 13](STOCK_RAM_TRANSFERS_2026-12-12.md#target--two-stops-before-execution)
and this attempt gives about 414/830 s. Simulation shortened waits and
skipped the hardware minimum of 85% of each estimate including quiet.
It did not validate timing, the 15 s initial output check, USB shutdown
or the RAM read. The [public verifier tests](STOCK_RAM_VERIFIER_2026-12-12.md#host--results)
are separate. No further reboot or write was authorized.
