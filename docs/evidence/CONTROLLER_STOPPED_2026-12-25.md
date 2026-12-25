# A controller that has stopped itself, 2026-12-25

**SOURCE + HOST + emulated printer. TARGET remains blocked.** No printer was
connected, heated or moved.

After its own stop the controller acknowledges every command but makes no move. It
reports the stop only once. When that message got lost, or only the print service
started again, a whole print ran like that and counted as finished.
[Issue #788](https://github.com/jatmn/Deneb/issues/788) has the details.

## What shows the stop

Read in the published source of the
[planner](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/planner.cpp#L428-L432)
and the
[commands](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/Marlin_main.cpp),
and checked with the stock firmware on the emulated printer:

- After a stop the planner drops every new move. The moves that it already holds, up to
  15, still end.
- No answer names the stop. `M114` reports two places: the first follows the commands,
  and the one behind `count` follows the motor steps. They differ after the first
  dropped move of the head or the plate. `G28`, `G92` and `M401` make them the same again.
- The answer to every command has the number of free places in the planner. If all 15 are
  free, no move waits, and both places must be the same.
- `G28` then does not find the end of the axis. The plate stands at 0 or -70 in the
  report afterwards, and at 207 on a controller that works.

Each regular `M114` therefore shows the stop if the answer before it says that no move
waits. The service needs no further command for that. Only the end of a print asks for
the position once more, after the last homing. The
[fault policy](../FAULT_POLICY.md#faults-and-transport-recovery) describes what the
service does with it.

The recordings of 33 runs with the stock firmware have 21,893 reports with an empty
planner before them. They are prints without trouble, with lost or damaged packets and
with late answers. In all of these reports both places are the same to the last digit,
0.01 mm. Rounding and moves that are too short can make up to 0.07 mm. The limit is
0.5 mm.

## What does not show it

- Homing and filament moves alone do not show the stop. The next move of the head or the
  plate does.
- After a start of the service nothing tells it either, until something moves. The service
  does not move anything only to find out.
- A job can use an arc without a center, which the controller skips although it reports its
  end, or a command that can change the steps or the origin. Reports after that are not
  compared, so that a job on a working controller does not end with a fault. The next
  job is checked again, except after changes that stay in the controller, such as `M501`.

## Host tests

[test_controller_stopped.c](../../printsvc/tests/test_controller_stopped.c) runs a print,
a print with Pause and Resume, one with a material change in the pause, manual moves,
homing and the material page. The
[simulated controller](../../printsvc/tests/fake_connect.h) drops moves after its stop,
reports both places and counts the moves in its planner:

- It has stopped before the work begins, with answers that take up to 200 ms. Every work
  that moves something ends with the fault. A print ends before its first own line. The
  nozzle for a material change can heat for up to 1.5 seconds until then.
- It stops in each step of the work, also without any regular request in the finish. No
  print counts as finished if the stop came before the last homing.
- One report after the other is wrong, and the next but one as well. The same commands
  follow as without that.
- A controller that works never gets the fault: other origins, home offsets, relative
  moves, skipped arcs, changed settings, moves that take up to half a second, reports
  without `count`, and reports that end after any character.
- After a restart of the controller the same service prints and moves again.

With the service from before this change the print on a stopped controller counts as
finished in this test. The test also fails for each of 25 single faults put into the new code.

## Emulated printer

The service ran on the installed image with the stock controller firmware. A relay on the
wire between them put `M998` in the place of one command. That command stops the
controller like one of its own errors, here without any message.

| Stop | Result |
| --- | --- |
| None | The same 79 commands as before this change. In all 1220 reports that count, both places are the same. |
| Before `G28` in the preparation | Fault after 0.14 seconds, behind the first move to the front. No heater had a target yet. In another run the plate had one for 20 ms. |
| During the second layer | The controller finished the 15 moves in its planner, which took 17 seconds, and dropped the rest. The fault came right after the last of them, before the finish moved anything. |
| In the finish, before its moves | The finish ran through in 0.1 seconds without any movement. Both reports after it had the plate at 0, and the print ended with the fault. |
| In the finish, between its two homings | The plate stayed up, and both reports after it had it at 0. The print ended with the fault half a second after the stop. |
| Controller still stopped, only the service started again, then a print | Fault 0.1 seconds after the first command of the print. No heater had a target. |

After every stop both heaters were off at the end, and the print history has the print
with an error and not as completed. The service from before this change sent all 79
commands to a stopped controller, heated to 209 °C and 40 °C, and counted the print as
finished.

On the working controller a print with Pause and Resume, two moves by hand, and the parking
and heating of the material page ran as usual, without this fault. Unload and Load were
not run there. The host test has them.

The Error screen shows `controller_stopped` with the advice to switch the printer off and
on again, and the Web UI shows the same advice.

## Open target work

How often a controller stops itself on a real printer without the service hearing it is
not known.
