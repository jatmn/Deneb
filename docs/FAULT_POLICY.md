# Deneb Fault Policy

## Faults and transport recovery

A latched native fault or `ERROR` state stops host job/manual submission and
cancels pending preparation, pause, resume and cleanup policies. The service
preserves the fault and job context for diagnosis. A new `JOB` does not clear
it. Normal print parking/homing is never launched as fault cleanup.

While no fault is latched, a lost or damaged packet never makes the service skip a
command:

- With each refusal the controller names the packet number that it expects. If a
  waiting command has it, all commands before that one count as taken. That command
  and all later ones go out again, in order, once no refusal has come for 30 ms.
  The service resends the same command at most eight times and then latches a
  fault.
- A packet can also vanish without an answer. After 250 ms without one the service
  sends `M105`, then again after waits that double up to 32 seconds. A controller
  that misses a packet refuses this and names the packet. During homing or `M400` it
  answers later, and no command goes out twice. After eight requests, which is more
  than a minute, the last one goes out again as the same packet, so they never fill
  the list of waiting packets. The service also asks if the controller does not say
  that its full planner has room again.
- A controller whose nozzle or plate is above 50 °C stops after five minutes without
  a command: it turns the heaters off and ignores all moves, but still acknowledges
  them. It reports that only once, so a broken link can hide it. Work therefore ends
  with a fault after 290 seconds without an answer. `G28`, `G92`, `M400` and `M84` wait
  until all queued moves are done. If one of them is the first command without an
  answer, that can be the reason for the silence, so the limit is one hour. The work
  then only goes on if the first answer confirms that command.
- A controller that has stopped itself keeps answering as if it moved. If its message
  got lost, or only the print service has started again, its position reports still show
  it. The first place in them follows the commands, and the `count` behind it follows
  the motors. The service compares both in each report that it asked for while no move
  was waiting. If they differ by more than 0.5 mm in two of them in a row, it latches
  `controller_stopped`. The service never clears the controller's stop itself, because a
  person has to look at the reason first.
- The end of a print and each manual operation that homes or moves the head or the plate
  only count as done after such a report that was asked for behind the last command. A
  wrong one is asked for once more. Homing makes both places the same, so here Y or Z at 0
  after homing shows the stop too. If a report is missing or damaged, the service asks
  again, up to eight times in all, and then latches ERROR. Pause, the way back in Resume and
  the way to a material change need the same proof within their own 60 seconds.
- Some work counts as done although the controller has stopped, because its position
  cannot show it: filament moves, homing X alone, moves of at most 0.5 mm until they add
  up to more, and a move to X0 Y0 Z0 right after homing. The next longer move ends with
  the fault. Nothing is compared after a command that can change the steps or the origin,
  until the next job starts, or longer if the controller keeps the change, as with `M501`.
- If no waiting command has the number, it is unknown which commands the
  controller took. That is a fault during a job, its pause or its cleanup and
  during manual actions. So is a restart of the controller, or an answer with a
  wrong checksum. Otherwise the service goes on with the number.
- Commands that Stop or a cancellation has retired are never sent again. If the
  controller still waits for one of them, that is a fault.

After its own start, or when the controller starts again, the service does not know
the number yet. It sends only `M105` until the controller has taken one, for as long
as that takes. Meanwhile it refuses to start a job or a manual action.

A lost report is not asked for again. Pause needs the position before and after it
moves the head, and Resume before it moves back. If one of these three is lost, the
job ends with a fault when the time for that step is over. If the last temperature
of a print is lost, the finish does not retract. If the last position is lost, it
retracts without moving to the side.

Once a fault is latched, subsequent responses, including responses in the same
receive batch, cannot replay queued movement. The service then repeats only the
heater shutdown and its own temperature request, both described below. A
`ProtoError` reply about one packet does not replace the latched fault.

| Fault | Response |
| --- | --- |
| Thermal or firmware fault | Stop host submission; retain ERROR; operator/controller recovery required |
| Endstop or homing fault | Stop host submission; retain ERROR; investigate before supervised recovery |
| Host workflow timeout | Stop host submission; retain ERROR; repair the cause before restarting work |
| Plate or nozzle misses the time limit of a job's heat wait | Normal Stop, then Idle with the reason `bed_timeout` or `nozzle_timeout` |
| The job's file can no longer be read or protected from changes, for example because its USB drive was pulled out | Normal Stop, then Idle with the reason `job_unreadable` |
| Lost or damaged packet | Send it and all later ones again, at most eight times, while no fault is latched |
| Transport recovery failure, no answer for too long, or a controller restart during work | Latch ERROR and stop host submission |
| Controller has stopped itself and makes no moves | Latch ERROR and turn both heaters off; switch the printer off and on |
| Print service starts again, for example after a crash | Turn both heaters off and end leftover moves before accepting work. Try until the controller confirms that the heaters are off |
| Controller does not confirm that unused manual heaters are off | Eight tries, 3 seconds apart, then latch ERROR |
| Invalid RPC or rejected command | Return an error; do not advance client state as successful work |

## Heating time limits

Each heat wait of a job has its own limit: 30 minutes for the plate and
3 minutes for the nozzle. That covers the wait during preparation and each
`M190` or `M109` in the file. A wait for both counts the plate first, and the
nozzle's time starts when the plate is ready. Pause stops the count, and Resume
continues it for the plate. The nozzle is off at the end of Pause and of a
[material change](BACKEND_IPC_PROTOCOL.md#material-change-during-a-pause), so
Resume heats it again within its own 10-minute limit.

None of these limits is a controller fault. The job ends through the same cleanup as
an operator's Stop, and the reason stays in the status until the build plate is
confirmed clear or another job starts. The print history saves `bed_timeout` or
`nozzle_timeout` as the result.

## A job file that is gone

A print from USB reads its file until the end, 64 KiB at a time. When a read fails,
the controller is fine, so the job ends in the same way as after a heating time
limit, with the reason `job_unreadable`. This can be long after the drive was pulled
out. The check before the start read the whole file, so Linux can still have all of
it in memory, and then the print even runs to its end. The same reason ends a job
that loses its protection against changes while it is prepared. A drive that hangs
without an error is not covered.

## Best-effort shutdown

On the first fault poll the service retires every waiting command, so no older
movement can go out again. If the serial link is open, it then sends `M401`,
`M104 S0` and `M140 S0`. When a packet before them was lost, the controller waits
for its number and refuses all three. The service then sends all three again under
that number. If no answer comes, it repeats the same packets after 250 ms and then
after waits that double, at most eight times in about a minute. Late answers do not
make these waits short again, because the refusals of needless copies would use up the
repeats. Right after its own start it does not know the number yet, so `M401` goes out
alone until the controller has taken it.

An acknowledgement does not show that the controller took the shutdown. An older
command can have had the same number, and its answer can come late. So once
everything is acknowledged and no answer has come for half a second, the service sends
one `M105`. The shutdown is confirmed only when the answer to this request reports
both targets as 0. Otherwise all three commands go out again, at most eight times
together with those after a refusal.

ABORT does not start the shutdown again or erase ERROR. Status retains observed
heater targets until telemetry reports otherwise; submitting a shutdown command is
not cooling evidence.

This is **best effort**. A broken serial link, or one that damages every packet,
can prevent acceptance. Connect's M401 is queued and cannot interrupt every blocked
controller command. This path does not replace MCU thermal protection or an
operator's physical emergency response. Recovery requires resolving the cause
and restarting the service/controller as appropriate; there is no automatic
fault-clear transition from JOB or ABORT.

## Temperatures during a fault

The fault stays latched, but the printer can still be hot. Once a report has
confirmed the shutdown, the service sends `M105` at the idle status interval, with at
most one request open. It sends nothing else. Current values and targets are what the
controller reports, not what the host last commanded.

Until then the service sends only the shutdown and the request for that report, and
after the last repeat nothing at all. Each accepted command restarts the controller's
own five-minute serial timeout, which switches the heaters off if `M104` or `M140`
was lost. This timeout works only while the nozzle or the plate measures above 50 °C.
If no repeat of `M140 S0` arrives, a plate with a target of 50 °C or less can
therefore stay on once the nozzle is cold, until the printer is switched off.

An unanswered request is repeated at the same interval, under the same packet
number or the one the controller says it expects. A failed write ends the
requests. A sensor with no report for five seconds is published as missing
(`headMissing`, `bedMissing`), never with its old number. The five seconds count
from its last report, also when that came before the fault. The next report
makes it live again. Without a fault, silence is not a sign of a lost sensor: the
controller answers no `M105` during homing, `M400` or other long commands.

The status-only monitor is separate. It stops polling on a fault and labels its
readings **Last reported temperatures**.

## Evidence boundary

Host fixtures cover fault precedence over heat waits, cancellation of host
queues, fault-plus-resend in one receive batch, a lost, damaged or refused
shutdown, retained ERROR, and live, missing and returning temperatures. They do
not prove physical stop latency, cooling, or recovery on a printer. Do not induce
destructive hardware faults in automated tests.
