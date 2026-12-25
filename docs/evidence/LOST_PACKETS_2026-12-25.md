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
- When its planner is full, it says so with the answer to the last command. Once there
  is room again, it writes one `q` line.
- [Without a command for five minutes](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/Marlin_main.cpp),
  and with a nozzle or plate above 50 °C, it stops: heaters off, and no moves any
  more. It writes `SERIAL_INPUT_TIMEOUT` once. Afterwards it still takes and
  acknowledges every command. A running `M400` or homing does not count. Only a
  command that it takes restarts the five minutes, not a refused copy.
- `G28`, `G92`, `M400` and `M84` are done when all moves before them are. Its planner
  holds up to 15.

The [fault policy](../FAULT_POLICY.md#faults-and-transport-recovery) describes what
the service does with this. From the `ProtoError` line it only takes the number, and
only for the heater shutdown when the `r` line behind it is damaged. At 250000 baud a
refusal takes less than 10 ms, so 30 ms without another one mean that all packets of
the window are through and that one resend is enough. The first request after silence
follows after 250 ms, and the waits double up to 32 seconds. The first eight have
their own numbers and 80 bytes together. A controller that was only busy takes them all
afterwards, and the heater shutdown after a fault still fits behind them. From then on,
after more than a minute, the last one is repeated. It would refuse a copy after a
long command and throw away what waits behind it, so this does not start earlier.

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
- The answer to every single command and status request is lost, or only the report
  in it, or only the acknowledgement. Three positions that Pause and Resume need end
  the print with a fault. Two reports change the finish, as the fault policy says.
- `G28`, `G92`, `M400` and `M84` take 25 seconds each while packets get lost, and
  20 minutes without a loss.
- The link is down for 5 seconds from any step of the work on, for 100 seconds during
  a print, and for 5 minutes, one hour and 10 hours. The simulated controller stops
  like the published source, and its message is lost. After a short gap the same
  commands follow. After a long one the work ends with a fault within 291 seconds, or
  within an hour if one of those four commands waits, and both heaters are off. In 10
  hours the service sends fewer than 1200 packets, and at most 11 of 32 possible ones
  wait for an answer. Without work it goes on as soon as the link is back.
- Only the answers are lost for more than an hour, from any step of the work on. The
  limits are the same. If the service waits for the hour, the controller switches the
  heaters off itself, at most 370 seconds after its last answer.
- After a start of the service with hot heaters no answer arrives for hours. The
  controller takes at most one request and stops itself after five minutes. If only
  its refusals arrive, the service learns the number from them and switches the
  heaters off within two seconds.
- The controller is busy, takes a request late and refuses the copy of it, and that
  refusal is damaged. The service goes on, after a start and later.
- The controller reports a fault while `G28` still takes up to 90 seconds. When it is
  done, it takes the heater shutdown.
- The planner is full, and the line that it has room again is lost.
- After a start of the service or of the controller, the controller refuses every
  request or does not answer for 10 minutes. No job or manual action can start. As soon
  as the controller takes a request, a print runs as usual.
- A packet arrives with the eighth resend. If that fails too, the print ends with a
  fault.
- Stop while a print line is lost or refused never sends that line again. Because the
  controller still waits for it, the job ends with a fault. The heater shutdown then
  takes the number of the lost line, also after a fault of the controller and after a
  damaged refusal. The same for a line with a damaged size or character. If the
  character is not allowed, the reason names no number, and the shutdown starts with a
  wrong one. Its own refusal brings the right one, and both targets reach 0.
- At every step of the work the controller expects a number that no command has, or
  starts again. The work ends with a fault, and no other command of it follows.

Each of these tests, except the fault during `G28`, fails with the service from before
this change. It also hung when a print began before a restarted controller had
answered, and when the `q` line got lost.
[test_pause_park.c](../../printsvc/tests/test_pause_park.c),
[test_startup_heat.c](../../printsvc/tests/test_startup_heat.c) and
[test_manual_range.c](../../printsvc/tests/test_manual_range.c) have their own losses.

### Heater shutdown after a fault

The controller reports a fault, and the service sends `M401`, `M104 S0` and
`M140 S0`. A packet that was lost before them made the controller refuse all three,
and the heaters stayed on until its own timeout, which needs a nozzle or plate above
50 °C. The [fault policy](../FAULT_POLICY.md#best-effort-shutdown) describes the
repeats.

- The fault comes while everything has arrived, while a print line is lost, and while
  one is refused. Each command of the shutdown and the first `M105` after it is lost,
  or damaged in each of its bytes, one to three times in a row.
- The same after 0 to 3 turns of the main loop from the start of the service, for five
  packet numbers.
- The controller is busy for up to ten minutes when the fault comes. It gets at most
  eight repeats within about a minute, then nothing.
- Every answer takes 30 to 400 ms or one second, and the work ends at any moment while
  the lost print line is repeated. Late answers to print commands then have the numbers
  of the shutdown. The same with a full planner and a fan command behind the line. The
  last late answer can then say that there is no room. A service that waited for room
  before the `M105` stayed silent, and both heaters stayed on. When each late answer
  made the next wait short again, needless copies and their refusals used up all
  repeats, and the temperatures did not come back.

Each time the simulated controller must have taken the three commands in this order
after the last print command, both of its targets must be 0, and the temperatures must
come back. With answers that take a second `M401` can be missing: the controller then
finishes the up to 15 moves in its planner, with both heaters off. These tests fail
without the repeats, and the one with late answers also fails if acknowledgements
alone confirm the shutdown.

- One of the three commands or the `M105` after them never arrives, or the nozzle
  target always comes back. The service sends nothing more after at most two and a
  half minutes. The controller, whose nozzle is hot in this test, then stops itself.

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
| A character of `G28` | Fault. The controller also refused `M401`, `M104 S0` and `M140 S0`. | `G28` went out again 36 ms after the refusal. Same 79 commands. |
| A character of a print line, twice in a row | Not tried | The third copy went out 79 ms after the first, and the controller took it. Same 79 commands. |
| Start of a print line | Not tried | The line went out again after 291 ms. Same 79 commands. |

In two more prints, at 210 °C and 40 °C, a print line was damaged nine times.
The print ended with a fault as intended, and the `M401` after it was lost as well:

| Service | After the fault |
| --- | --- |
| Without the repeated shutdown | The controller refused `M104 S0` and `M140 S0`. Both heaters still held their temperatures 15 seconds later, when the run ended. |
| With it | 253 ms after the refusal all three commands went out again under the number of the lost one, and the controller took them. Half a second later the answer to `M105` showed both targets as 0. After 15 seconds the nozzle was at 198 °C. |

In two prints a line was lost, every answer after it came 600 ms late, and the fault
came 1.4 seconds after the loss. The controller refused the shutdown, because it still
waited for older packets. The late answers to the print lines had the same numbers as
the shutdown:

| Service | After the fault |
| --- | --- |
| Taking acknowledgements as the confirmation | It counted the shutdown as done and went on with `M105`. Both heaters still held 212 °C and 40 °C when the run ended, 20 seconds later. |
| Waiting for a report with both targets at 0 | It sent all three commands again after 0.7 seconds, and the controller took them. After 20 seconds the nozzle was at 195 °C and the plate at 38 °C. |

With answers that came 300 ms late, both services switched the heaters off.

In one more print every answer came a second late, and the fault came 2.8 seconds after
the loss. The controller refused the first shutdown. It took `M104 S0` and `M140 S0`
half a second after the fault and all three commands after 2.3 seconds. The report with
both targets at 0 came after 4 seconds, and the temperatures stayed live.

An `M400` in the finish took 17 seconds. The controller got six temperature requests
meanwhile and answered them at the end.

In two more prints the relay let nothing through from the first layer on:

| Time | Result |
| --- | --- |
| 20 seconds | The last command had arrived. The first request after the gap was refused, because the ones before it were missing. The print went on 32 seconds after the cut, with the same 79 commands. |
| 330 seconds | Eight requests went out within 64 seconds, then the last one again every 32 seconds. Both heaters held 212 °C and 40 °C. After 290 seconds the print ended with a fault, and 10 seconds later the controller stopped itself. When the link was back, it took the next repeat of the heater shutdown, and the temperatures came back. |

## Known limit

After its own stop the controller still takes every command, also heater targets, but
it moves nothing until it is restarted. It reports the stop only once. If that message
gets lost while no work runs, or if only the print service starts again, the service
cannot see the stop. On the emulated printer the next prints were then acknowledged and
ended as finished without any movement. The service had no check for this before this
change either. [Issue #788](https://github.com/jatmn/Deneb/issues/788) is about that.

The stop also switches off the 24 V supply of the motors and the nozzle. The emulated
heaters do not follow this switch, so the nozzle heated in those prints as well. On a
printer it should stay cold, unless the switch
[does not work](CONTROLLER_POWER_SWITCH_CHECK_2026-12-22.md).

## Open target work

Emulation and tests damage a chosen byte. How often a real link loses one, and
whether real losses come in bursts, is not known.
