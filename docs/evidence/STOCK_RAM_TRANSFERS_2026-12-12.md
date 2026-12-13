# Step 2 RAM transfers with the Deneb diagnostic

**TARGET · FAILED, 2026-12-12.** Two supervised attempts on one UltiMaker
2+ Connect stopped before the [diagnostic](STOCK_RAM_VERIFIER_2026-12-12.md)
could run. The only exact checksum returned by the bootloader covered
Deneb. Neither attempt measured the stock application's length, CRC-32
or SHA-256 in RAM. [Phase 0 item 3](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline)
remains open. USB recovery and return to stock remain **BLOCKED**.

## HOST — inputs and checks

The [manual full build](https://github.com/jatmn/Deneb/actions/runs/49067820491)
of `d6708c6` built the target from scratch with `stock_ram_verifier=1`.
The artifact digest, file checksums, diagnostic marker, RAM image framing
and appended device tree passed their checks.

| File on USB | Role | Bytes | Expected CRC-32 |
| --- | --- | ---: | --- |
| `v13.bin` | Deneb diagnostic, the only intended execution target | 10,548,481 | `b2974b41` |
| `r12.bin` | Stock application, data only | 21,233,843 | `458213e4` |

The [offline checks](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md) verified the
archive and its application payload. The five disjoint flash backups
totalled 32 MiB and matched their saved hashes. The stock controller
application file matched its pinned hash.

## TARGET — two stops before execution

Both files matched their SHA-256 digests on readback after the stick was
remounted read-only. The automatic recovery filename was absent. The
retry used the same stick and files. For each approved reboot, the owner
held reset with the stick out and inserted it only after the host
confirmed the bootloader prompt. One process held the serial port
through each attempt. Times below include the final quiet interval.

1. **USB stop reply incomplete.** The host timed two read commands in
   this attempt, 439 seconds for Deneb and 855 seconds for the stock
   application. The latter independently matched the duration of the
   [earlier read](STOCK_RAM_READ_2026-12-12.md). It measures elapsed
   time only. The fourth CRC query confirmed the full Deneb CRC.
   The USB stop reply included a recognizable prompt, but the
   acknowledgement lacked the literal U required by the original host
   check. The runner exited without starting Deneb.
2. **No recognizable prompt after the first read.** After 439 seconds
   and 572 recorded progress marks, the host could not establish that
   the Deneb read had completed. It sent no further command. The second
   load, CRC query and USB stop were never reached. Elapsed time and
   progress marks cannot establish the byte count.

## HOST — serial checks

The original rule required a recognizable prompt and at least two
letters from “stopping” followed by optional spaces and a literal U.
It rejected error, failure and unknown-command messages. A missing U
alone could reject a reply even when part of “USB” survived.

The revised rule tolerates that omission but checks both lines more
strictly. It requires two fields separated by line breaks. The first
must retain at least four letters of “stopping”, at least one letter
of “USB” and one or two periods, all in order. The second must retain
at least three characters of the bootloader name in the prompt. Both
must be subsequences of the expected strings. Extra text or a detected
adapter replay fails the check.

The revised rule accepted the incomplete reply as a partial match
**only in offline replay**. This cannot confirm USB shutdown or change
the failed result. The retry never reached this check. Its first read
still lacked a recognizable prompt when replayed with and without
masking the high bit.

### Private test record

The private host bundles contain the original check
(`ram13-private/a13.py`) and the revision (`ram14-private/a14.py`,
`stop_ack` and its simulated cases). For a bench-only replay, copy
`a14.py`, `attempt14`, `bench` and `check-report` from the latter into a
fresh sibling directory and run `./bench` there. This uses simulated
terminals and requires the private archive and payload for the final
offline comparisons. The public checkout alone cannot run this suite.

All 33 cases passed in a fresh directory. The `stop13` case exercises
the partial match. The `wrongstop`, `missingstop`, `noreturnprompt`,
`errorstop` and `badstop` cases require a stop before execution.

## TARGET — return and comparison scope

After each stop the owner powered off before removing the stick, then
restarted with reset released and reported a normal home screen without
alerts. Both times the first console reader detected a repeated packet
and stopped before transmitting. Resetting the host USB-to-serial
adapter restored communication. Installed Linux 4.14.81 answered on the
expected board with no USB storage present.

All six comparisons matched the saved baseline before and after each
attempt. They covered the bootloader, its environment, factory data,
kernel, user partition and the first 324 blocks of firmware (64 KiB
each). The firmware comparison excluded the writable overlay. Neither
attempt requested a flash write, motion or heating. Restarting the
installed system leaves recovery from a failed install untested.
