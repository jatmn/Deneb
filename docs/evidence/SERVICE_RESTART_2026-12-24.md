# Print service restart, 2026-12-24

**SOURCE + HOST + emulated printer. TARGET remains blocked.** No printer was
connected, heated or moved.

A print service that ended during a print and started again left both heaters on.
The controller switches them off by itself after five minutes without a command,
but the new process asks for temperatures every second. The queue entry of the
interrupted job stayed as well, and other uploads were refused.
[Issue #765](https://github.com/jatmn/Deneb/issues/765) has the details.

## What a start does now

1. The full service sends `M104 S0`, `M140 S0` and `M401`. The controller does not
   know the packet numbers of the new process and refuses the first ones with the
   number that it expects. The service takes that number and repeats all three
   after 3 seconds.
2. It repeats them until the controller has confirmed each command and reports both
   targets as 0, without a time limit. Until then it accepts no job, no manual
   command and no Resume, and it does not count as idle: a restart from the Web UI,
   formatting the card, deleting a file and **Print removed** have to wait. The
   published status says the same, so the touchscreen shows **Preparing** and keeps
   **Print removed** disabled, and Digital Factory does not take the printer as idle.
   The targets alone are not enough: they can be 0 from the start while a move still
   runs. If the controller has room for one command at a time, the service goes on
   with the next one, or after a loss with the first one that may be missing.
3. When its [print record](../BACKEND_IPC_PROTOCOL.md) names an interrupted print, it
   removes the queue entry of that job. The notice and the request to confirm the
   clear build plate stay.

`M401` drops the moves that the controller still has. It is there for a material
load, which is one long move. Without it the emulated controller went on for
another 170 mm after the crash, while the nozzle cooled below 140 °C.

The controller reads no command while it waits for a move to end (`M400`, which
follows a move by hand) or for a free place among its planned moves. The shutdown
then has to wait too, as the
[fault policy](../FAULT_POLICY.md#best-effort-shutdown) says. On the emulated
printer a move by hand of 38 seconds went on to its end after the crash. Only then
did the service report the heaters off and accept commands.

A service without a verified controller keeps the serial port closed as before.
The status-only build and `--dry-run` send none of this.

## Host tests

- [test_startup_heat.c](../../printsvc/tests/test_startup_heat.c): six packet numbers
  after a print, a preheat and a cold start, a planner that is full or has one or
  two free places, an unreadable report of the expected number, each of the commands
  or its reply lost, also while they go out one or two at a time, a status request
  lost while the tries begin again, 40 minutes of silence, no serial link, and a
  controller fault.
  `M401` must arrive every time, also with cold heaters.
  Everything that heats or moves is refused until the end, and a new target stays
  after it. `CHECK_COLD`, `CHECK_IDLE` and `PLATE_CLEAR` are refused as long, also
  with cold heaters, and accepted right after it. After each poll, the published
  status goes through the rules that the touchscreen and the Web use: not ready and
  no print until the end, ready right after it.
- [test_notice.c](../../ui/tests/test_notice.c) and
  [test_main_loop.c](../../ui/tests/test_main_loop.c): **Print removed** is disabled
  during the start, also for a tap before the next refresh, and enabled after it. The
  start sound waits for the end of the start.
- [test_backend_rpc.c](../../web/tests/test_backend_rpc.c) and
  [test_ui_motion.cjs](../../web/tests/test_ui_motion.cjs): the Web reports no print
  and no idle printer during the start, shows **Preparing**, and offers Stop only while
  a target is on.
- [test_cluster_configuration.cjs](../../web/tests/test_cluster_configuration.cjs) and
  test_backend_rpc.c: Stop during the start succeeds in the Web, on the Cura route and
  on the touchscreen, and a job that waits stays in the queue. After the start, Stop
  removes it as before.
- [test_status_screen.c](../../ui/tests/test_status_screen.c) and test_ui_motion.cjs:
  after such a Stop, 10 seconds of status that still shows a target bring neither
  **Stopping** nor "unconfirmed" on the touchscreen, and Stop can be sent again. The
  Web keeps "Cancel accepted". Neither offers Pause.
- [test_reviewed_job.c](../../printsvc/tests/test_reviewed_job.c): the entry of the
  interrupted job goes, also after a busy lock. An entry of another job, one that
  waits for the operator and one that this process has started stay.
- [test_diagnostics_sd.c](../../printsvc/tests/test_diagnostics_sd.c): the real `main`
  asks for the shutdown at every start with a controller, and only then.

All print service, Web and touchscreen tests pass in the development and in the
image configuration. The three print service tests also pass with the address and
undefined behavior sanitizers.

## Emulated printer

The installed image ran with this service and the stock controller firmware.
Each time `kill -9` ended the service, and the image started it again after
5 seconds. These runs are older than the published status described above, which only
the host tests cover.

| Crash during | Then |
| --- | --- |
| A print at 210 °C and 40 °C | The controller went on printing the moves that it already had. After about 8 seconds the service ended them in the middle of a line, and both heaters went off. The queue was empty. |
| A paused print | Both heaters off 9 seconds after the crash, the head stayed in its place, and the queue was empty. |
| Manual heating, 200 °C and 50 °C | Both heaters off 9 seconds after the crash. Commands were refused until then and accepted afterwards. |
| A material load at 200 °C | The load stopped 9 seconds after the crash, and the nozzle heater went off at the same time. |

In both print cases another upload was refused only with "Confirm print removal on
the touchscreen". In a run with an earlier build of this change, the panel showed
**Print interrupted** with the last saved progress, and after **Dismiss** the request
to check the build plate. Once the nozzle was below 60 °C, **Print removed** ended that
request, and the next upload was accepted and began to heat.

## Open target work

Emulation does not show how a real printer stops during a fast move. `M401` is the
command that Stop uses, so the [supervised Stop test](PAUSE_STOP_2026-12-11.md#required-target-work)
covers this too. A crash of the whole printer or a power loss is not part of this
change.
