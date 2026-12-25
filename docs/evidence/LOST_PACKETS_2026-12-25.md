# Lost and damaged packets to the controller, 2026-12-25

**SOURCE + HOST + emulated printer. TARGET remains blocked.** No printer was
connected, heated or moved.

One damaged byte on the serial link could make the print service skip commands.
The controller refuses packets and names the number that it expects. If the start or
the number of a packet was damaged, the service took the expected number over and
dropped every waiting command, also the one with this number. That could skip `G28`
or a heater target during the preparation, and the print went on. Any other damage
ended the print with a fault.
[Issue #782](https://github.com/jatmn/Deneb/issues/782) has the details.

## What the controller does

Read in the [published controller source](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/SerialProtocol.cpp)
and checked with the stock firmware on the emulated printer:

- It takes packets only in the order of their numbers, one at a time. It answers
  each one with an `o` line after the command has run.
- It refuses a wrong number, a bad size, a character that is not allowed and a wrong
  checksum. Each time it writes a `ProtoError` line with the reason, throws away
  everything in its receive buffer and writes an `r` line with the number that it
  expects. Only the `r` line has a checksum.
- After a loss it refuses every packet that was already on its way, each with the
  same number. A command that it has taken before is refused too, and never runs
  twice.
- A packet with a damaged start gets no answer.
- Its receive buffer holds 127 bytes. While a command keeps it busy, it drops what
  arrives beyond that. It then answers nothing, also no temperature request.

The [fault policy](../FAULT_POLICY.md#faults-and-transport-recovery) describes what
the service does with this. It ignores the `ProtoError` line. At 250000 baud a
refusal takes less than 10 ms, so 30 ms without another one mean that all packets of
the window are through and that one resend is enough. The first request after silence
follows after 250 ms, and the waits double up to 32 seconds. In a homing that takes
a minute that is eight requests of 10 bytes, which the receive buffer holds.

## Host tests

[test_lost_packets.c](../../printsvc/tests/test_lost_packets.c) runs a print with its
preparation and finish, a print with Pause and Resume, a print with Stop, and a
manual move. The [simulated controller](../../printsvc/tests/fake_connect.h) reads the
wire byte by byte and refuses like the published source. It must take the same
commands in the same order as without trouble:

- Every packet from the start of the service on is lost, or damaged in each of its
  bytes, also in its first resend. There is at most one resend for each copy that did
  not arrive, and no long wait. After a refusal the simulated controller throws away
  everything, 9 bytes or nothing, because the real one is not always equally fast.
- The answer to each command is lost.
- Homing and `M400` take 25 seconds each while packets get lost, and 20 minutes
  without a loss.
- A packet arrives with the eighth resend. If that fails too, the print ends with a
  fault.
- Stop while a print line is lost or refused never sends that line again. Because the
  controller still waits for it, the job ends with a fault.
- At every step of the work the controller expects a number that no command has, or
  starts again. The work ends with a fault, and no other command of it follows.

Each of these tests fails with the service from before this change.
[test_pause_park.c](../../printsvc/tests/test_pause_park.c),
[test_startup_heat.c](../../printsvc/tests/test_startup_heat.c) and
[test_manual_range.c](../../printsvc/tests/test_manual_range.c) have their own losses.

## Emulated printer

The installed image ran with this service and the stock controller firmware. A relay
on the wire between them damaged one byte of a chosen packet and wrote everything
down. The job has a preparation, two layers and the finish. Without damage nothing
goes out twice, and the controller takes 79 commands apart from status requests. Each
run was compared with that list. The service was built from the complete change for
the issue, which also repeats the heater shutdown after a fault.

| Damaged | Service before this change | Now |
| --- | --- | --- |
| Number of the `G28` packet in the preparation | It skipped `G28`, `G90`, `G92 E0` and the plate target, because its resends brought further refusals. The print then waited for a cold plate. | `G28` went out again 40 ms after the refusal. Same 79 commands. |
| Start of the `G28` packet | It sent nothing more. The run was stopped after almost two minutes. | The first `M105` after about 250 ms was refused, and `G28` went out again. Same 79 commands. |
| A character of `G28` | Fault. The controller also refused `M401`, `M104 S0` and `M140 S0`. | `G28` went out again 38 ms after the refusal. Same 79 commands. |
| A character of a print line, twice in a row | Not tried | The controller took the third copy 85 ms after the first went out. Same 79 commands. |
| Start of a print line | Not tried | The line went out again after 294 ms. Same 79 commands. |

An `M400` in the finish took 17 seconds. The controller got six temperature requests
meanwhile and answered them at the end.

## Open target work

Emulation and tests damage a chosen byte. How often a real link loses one, and
whether real losses come in bursts, is not known.
