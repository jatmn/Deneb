# Material change during a pause, 2026-12-24

**SOURCE + HOST. TARGET remains blocked.** No printer was connected, heated or
moved.

After [Pause parks the nozzle](PAUSE_PARK_2026-12-23.md), a spool that ran out
could still end the print: every material action was refused while a job was
paused ([issue 742](https://github.com/jatmn/Deneb/issues/742)). The
[print service](../BACKEND_IPC_PROTOCOL.md#material-change-during-a-pause) now
takes a change from the park position.

## Decisions

- **Place.** The part is on the plate, so nothing homes. The head is above the
  corner X5 Y10 then, only 3 to 10 mm higher than the print. Filament that is
  pushed through there would fall on the plate or on the part, and there is little
  room for a hand. So the plate goes down to Z205 first, and the head to X105 Y0.
  That is where a change without a print happens too. The position has to be
  confirmed before the nozzle heats.
- **Only from a park.** If Pause held in place, the nozzle can be over the part. The
  change is refused then. That also applies to the rest of a job that has set a flow
  (`M221`) below 50 %. If its spool runs out, only Stop is left.
- **Extruder.** The end of a change puts the flow, the feeder limit and the
  extruder position back. After a load it also pulls the filament back as far as
  Pause had. Resume does not need to know about the change: it sends the same
  commands and feeds back the same distance. Without this step, about 16.5 mm
  too much would come out on the part after a load. A controller that stays on
  keeps the feeder limit of an earlier job, and a print service that has just
  started cannot know it. So every job starts with the default limit, `M203 E45`.
- **No filament, no Resume.** After an unload, or a load that did not end, Resume
  is refused until a load is complete. The status tells it (`needsLoad`) as soon as
  the filament moves, also to a client that connects during the change.
- **No other material without a question.** Once a change was opened, Resume needs
  settings that count the selected material as loaded. Load and Unload end that
  before they move filament, as without a print, so somebody has to confirm the new
  material first. The service checks it for every client. A pause without a change
  asks nothing.
- **Temperature.** The nozzle still holds what the job has melted, so the target
  of the job is the lowest one for a change. Resume heats to the target of the job.
  The plate keeps its target all the time.
- **Heat limit.** The nozzle goes off 30 minutes after the last filament move, as
  in a change without a print. The print stays paused.
- **Web and Cura** get no new command. Their 1 mm moves stay refused in a pause.

## Host tests

[test_pause_material.c](../../printsvc/tests/test_pause_material.c) runs whole jobs
through the print service against a simulated controller. The measure is the same
job with the same pause and no change: at the end of the change the controller must
have the same extruder position, flow, feeder limit and modes, and the filament the
same distance to the tip of the nozzle. From Resume on, every command must be the
same, also for a second pause.

- Five jobs: absolute extrusion, relative extrusion with a flow of 85 % and a lower
  feeder limit, a pause while the job itself had retracted, a pause after a change
  of the flow, and a pause with all moves relative.
- For each one a load only (the spool ran out), unload and load, a load that is
  ended early, two changes in one pause, and heating without any move.
- In every test filament may only move at X105 Y0 Z205.
- Refused without a park, also at and after a flow of 0 %, without a nozzle target,
  below the target of the job, during the print, and after it while the part is still
  on the plate. Also refused: a load or an unload that the settings do not record, or
  cannot show. Refused all the time: 1 mm moves and raw G-code. A refused command
  sends nothing, and the change goes on without it.
- Resume refused after each change, also after heating only, while the settings do not
  confirm the material or do not answer. It is accepted once they do. A second pause
  without a change does not ask, and Stop works all the time.
- Resume refused for the change, with 409, from the first heating until its end is
  confirmed. While Pause or Resume itself is still running, and after Stop or a fault
  during the change, the reason is another one.
- The next print after a Stop with the filament out. It does not wait for a load.
- The print service restarted while the controller keeps a feeder limit of 30 mm/s
  from the job before. The next job has 45 mm/s, with and without a change.
- Leaving, Stop, a restarted controller, a closed port and a controller that no
  longer answers, each while the head moves to the front, the nozzle heats, the page
  waits, the filament goes out or in, and the change ends. After leaving, the print
  goes on with the same commands. After Stop and after a fault nothing feeds any more.
- Each of the 13 commands of a change lost, and each of their answers lost. In five
  cases the link repairs that. In all others the job ends with a fault, as it does in
  Pause.
- The heat limit with the plate on, a nozzle that cools before or during a load, a
  damaged move that the controller asks for again after leaving, and a head that does
  not arrive in front.
- The print service restarted in each of these stages. It turns both heaters off and
  ends the move, then refuses Resume, heating and filament moves.
- During the whole change the status keeps the job, its file and its ID, which the
  [record of the print](RECOVERED_PRINT_UPDATE_NOTICE_2026-12-14.md) follows. After a
  restart in any stage the record brings up the notice about the interrupted print.

[test_cluster_configuration.cjs](../../web/tests/test_cluster_configuration.cjs) checks
that both HTTP routes give the reason for a refused Resume.

45 changes to the code, one at a time, each make a test fail.

## Known limit

If a job retracts, then changes the flow, and the pause falls before the filament
returns, the service does not know that retract any more. After a load the new filament
then stands further forward by its length, a few millimetres.

## Not checked

No hardware was available: how clean the nozzle is after a change, how much the new
filament oozes at the front, and whether 16.5 mm fits every material.
