# Step 2 RAM transfers with the Deneb diagnostic

**TARGET · FAILED, 2026-12-12.** Attempts 13 and 14 on one UltiMaker
2+ Connect stopped before [Deneb](STOCK_RAM_VERIFIER_2026-12-12.md)
ran. Neither measured the stock length or digests in RAM.
[Phase 0 item 3](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline)
was open. Recovery and return to stock were **BLOCKED**.

## HOST — inputs and checks

The [manual full build](https://github.com/jatmn/Deneb/actions/runs/49067820491)
built `d6708c6` from scratch with `stock_ram_verifier=1`. Artifact
digest, file checksums, diagnostic marker, RAM framing and device tree
passed. The [archive and payload](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md),
five disjoint flash backups (32 MiB) and controller application file
matched their pins or saved hashes.

| USB file | Role | Bytes | CRC-32 |
| --- | --- | ---: | --- |
| `v13.bin` | Deneb diagnostic, only execution target | 10,548,481 | `b2974b41` |
| `r12.bin` | Stock data only | 21,233,843 | `458213e4` |

## TARGET — two stops before execution

Both SHA-256 values matched after read-only remount. The same stick
and files served both runs, with no automatic recovery name. At each
approved reboot the owner held reset with the stick out and inserted
it only at the confirmed prompt. One process held serial per attempt.
Times include final quiet. Neither time nor progress establishes length.

| Attempt | Observation | Stop |
| --- | --- | --- |
| 13 | Deneb 439 s, stock 855 s as in the [earlier read](STOCK_RAM_READ_2026-12-12.md). Fourth CRC query matched Deneb. | USB stop prompt recognizable, required U missing from message. |
| 14 | Deneb 439 s, 572 progress marks. | No recognizable prompt. No second load, CRC or USB stop command. |

## HOST — serial checks

The original USB stop check required a prompt and two or more letters
from “stopping”, optional spaces and a literal U. It rejected errors,
failures and unknown commands. Its replacement required two ordered
subsequences separated by line breaks.

- Message with at least four letters of “stopping”, one or more of
  “USB” and one or two periods.
- Prompt with at least three characters of the bootloader name.
  Extra text or detected replay failed the check.

Only offline replay accepted attempt 13 as a partial match. USB
shutdown remained unverified. Attempt 14 still lacked a prompt with
or without high-bit masking.

### Private test record

Original `ram13-private/a13.py`, revision `ram14-private/a14.py`
(`stop_ack`). Running `./bench` with `a14.py`, `attempt14`, `bench` and
`check-report` in a fresh sibling directory required simulated terminals
and private stock files. All 33 cases passed. `stop13` tested the partial
match. `wrongstop`, `missingstop`, `noreturnprompt`, `errorstop` and
`badstop` stopped before execution.

## TARGET — return and comparison scope

After each stop the owner powered off, removed the stick and restarted
with reset released. Home returned without alerts. On each return the
first reader caught packet replay before transmitting. Resetting the
host adapter restored Linux 4.14.81 contact on the expected board,
USB absent.
All [six hashes](STOCK_RAM_READ_2026-12-12.md#target--return-to-installed-firmware)
matched baseline before and after both runs, excluding the overlay.
Neither run requested flash writes, motion or heating.
