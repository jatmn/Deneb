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
waits. The end of a print and each manual operation that homes or moves the head or the
plate ask for the position once more behind their last command, and count as done only
after that report. The
[fault policy](../FAULT_POLICY.md#faults-and-transport-recovery) describes what the
service does with it.

The recordings of 33 runs with the stock firmware have 21,893 reports with an empty
planner before them. They are prints without trouble, with lost or damaged packets and
with late answers. In all of these reports both places are the same to the last digit,
0.01 mm. Rounding and moves that are too short can make up to 0.07 mm. The limit is
0.5 mm.

## What does not show it

- Filament moves, homing X alone, moves of at most 0.5 mm until they add up to more, and a
  move to X0 Y0 Z0 right after homing. They count as done. The next longer move of the head
  or the plate shows it.
- After a start of the service nothing tells it either, until something moves. The service
  does not move anything only to find out.
- A job can use an arc without a center, which the controller skips although it reports its
  end, or a command that can change the steps or the origin. Reports after that are not
  compared, so that a job on a working controller does not end with a fault. The next
  job is checked again, except after changes that stay in the controller, such as `M501`.

## Host tests

[test_controller_stopped.c](../../printsvc/tests/test_controller_stopped.c) runs a print,
a print with Pause and Resume, one with a material change in the pause, manual moves,
homing, a leveling step and the material page. The
[simulated controller](../../printsvc/tests/fake_connect.h) drops moves after its stop,
reports both places and counts the moves in its planner:

- It has stopped before the work begins, with answers that take up to 200 ms. Every work
  that moves something ends with the fault, and no manual operation counts as done. A
  print ends before its first own line. The nozzle for a material change can heat for up
  to 1.5 seconds until then.
- It stops in each step of the work, also without any regular request in the finish. No
  print and no manual move counts as done if the motors have not made it.
- Reports get lost while their "ok" arrives, one, several or all of them. The service asks
  again, the work then ends as usual, and without any report it ends with an error.
- One report after the other is wrong, and the next but one as well. The same commands
  follow as without that.
- A controller that works never gets the fault: other origins, home offsets, relative
  moves, skipped arcs, changed settings, moves that take up to half a second, reports
  without `count`, and reports that end after any character. If none of its reports can be
  used, the work ends with a serial error instead.
- After a restart of the controller the same service prints and moves again.

With the service from before this change the print on a stopped controller counts as
finished in this test. Each of 42 single faults put into the new code fails in a host test.

## Emulated printer

The service ran on the installed image with the stock controller firmware. A relay on the
wire between them put `M998` in the place of one command. That command stops the
controller like one of its own errors, here without any message.

| Stop | Result |
| --- | --- |
| None | The same 79 commands as before this change. In all 1220 reports that count, both places are the same. |
| Before `G28` in the preparation | Fault after 0.1 seconds, behind the first move to the front. No heater had a target yet, or the plate had one for about 20 ms. |
| During the second layer | The controller finished the 15 moves in its planner, which took 17 seconds, and dropped the rest. The fault came right after the last of them, before the finish moved anything. |
| In the finish, before its moves | The finish ran through in 0.1 seconds without any movement. Both reports after it had the plate at 0, and the print ended with the fault. |
| In the finish, between its two homings | The plate stayed up, and both reports after it had it at 0. The print ended with the fault half a second after the stop. |
| While idle, then a move, homing, leveling step 1 or `home_release.gcode` | The operation was running and then ended as failed with this fault, 25 to 50 ms after its last `M400`. |
| In leveling step 3, in the place of the move to the wheel | Steps 1 and 2 had counted as done. Step 3 ended as failed, 61 ms after its last `M400`. |
| While paused, then Resume | The nozzle heated, and the print ended with the fault before its next line. |
| Controller still stopped, only the service started again, then a print | Fault 0.1 seconds after the first command of the print. No heater had a target yet, or the plate had one for about 20 ms. |

After every stop both heaters were off at the end, and the print history has the print
with an error and not as completed. The service from before this change sent all 79
commands to a stopped controller, heated to 209 °C and 40 °C, and counted the print as
finished.

The relay also dropped position reports behind the last command of a print, but not their
"ok". After two lost ones the third request was answered and the print finished. Without any
report the service asked eight times within 0.2 seconds, and the print ended with an error.

The report behind a manual operation costs about 10 ms: over 13 moves the wire was quiet
21 ms after the last `M400` instead of 11 ms (median). The published status has a period of
one second. In it, moves to the ends of the axes, the five leveling steps, and plate up and
down ended after the same time as without this report, give or take 0.1 seconds.

On the working controller these ran as usual, without this fault: a print with Pause, a
whole material change (Unload 360 mm, Load 180 mm) and Resume, moves by hand, and the
parking and heating of the material page.

The Error screen shows `controller_stopped` with the advice to switch the printer off and
on again, and the Web UI shows the same advice.

## Open target work

How often a controller stops itself on a real printer without the service hearing it is
not known.
