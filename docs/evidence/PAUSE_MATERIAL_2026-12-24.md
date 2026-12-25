# Material change during a pause, 2026-12-24

**SOURCE + HOST + emulated printer. TARGET remains blocked.** No printer was
connected, heated or moved. The emulated printer runs the image and the stock
controller firmware, but its heaters, motors and filament are models.

After [Pause parks the nozzle](PAUSE_PARK_2026-12-23.md), a spool that ran out
could still end the print: every material action was refused while a job was
paused ([issue 742](https://github.com/jatmn/Deneb/issues/742)). The
[print service](../BACKEND_IPC_PROTOCOL.md#material-change-during-a-pause) now
takes a change from the park position, and the paused
[Status page](../../website/content/docs/touchscreen.md#printing-from-usb-and-saved-jobs)
has a **Material** button for it.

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
  asks nothing. A Resume that comes while the change still ends, or while a load is
  missing, has a reply of its own, because there is nothing to confirm yet.
- **Temperature.** The nozzle still holds what the job has melted, so the target
  of the job is the lowest one for a change. Resume heats to the target of the job.
  The plate keeps its target all the time.
- **Heat limit.** The nozzle goes off 30 minutes after the last filament move, as
  in a change without a print. The print stays paused.
- **Panel.** The page is the one for a change without a print. In a pause it takes
  the higher of the temperatures of the old and the new material and of the target
  of the job, and the slider does not go below the last one. **Move Material** stays
  locked. Leaving the page ends the change.
- **Restart of the touchscreen.** The page takes over the change that it finds, or
  nothing on the touchscreen could end it: a hot nozzle, and also a move that still
  runs. The status does not tell a load from an unload, so such a load cannot be ended
  early with **Done**, only stopped. If it runs to its end, **Resume** asks what came out.
- **Recorded material.** The first tap on **Unload** or **Load** ends the confirmation of
  the selected material in the settings, and **Done** gives it again, as without a
  print. If that cannot be saved, the page says so and nothing moves. If Resume is
  refused because the confirmation is missing, it opens the page with that question.
  Any other refusal of **Resume** opens nothing.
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
  during the change, the reason is another one. Only the missing confirmation has the
  reply that opens the question.
- Leaving just after the nozzle has become hot, when the page does not know that yet.
  The change still ends, and the nozzle goes off.
- The next print after a Stop with the filament out. It does not wait for a load.
- The print service restarted while the controller keeps a feeder limit of 30 mm/s
  from the job before. The next job has 45 mm/s, with and without a change.
- Leaving, Stop, a restarted controller, a closed port and a controller that no
  longer answers, each while the head moves to the front, the nozzle heats, the page
  waits, the filament goes out or in, and the change ends. After leaving, the print
  goes on with the same commands. After Stop and after a fault nothing feeds any more.
- Each of the 13 commands of a change lost, and each of their answers lost. The print
  service [repeats what is missing](LOST_PACKETS_2026-12-25.md), and the change and
  the print go on as without the loss.
- The link down when a load begins. After up to 30 seconds the load waits for a new
  temperature and goes on. If the nozzle has cooled down meanwhile, or after 100
  seconds, it ends before filament moves, and the next change works. A run over all
  lengths up to 130 seconds put the limit at 31.5 seconds.
- The heat limit with the plate on, a nozzle that cools before or during a load, a
  damaged move that the controller asks for again after leaving, and a head that does
  not arrive in front.
- The print service restarted in each of these stages. It turns both heaters off and
  ends the move, then refuses Resume, heating and filament moves.
- During the whole change the status keeps the job, its file and its ID, which the
  [record of the print](RECOVERED_PRINT_UPDATE_NOTICE_2026-12-14.md) follows. After a
  restart in any stage the record brings up the notice about the interrupted print.

[test_cluster_configuration.cjs](../../web/tests/test_cluster_configuration.cjs) checks
that both HTTP routes give the reason for a refused Resume, for both replies.

[test_motion_workflows.c](../../ui/tests/test_motion_workflows.c) runs the page
against sample status reports: a whole change, the suggested temperature (the highest
of the new material, the one still in the nozzle and the print), the refusal without a
park, an unload that cannot be saved, leaving in each stage, and a change that the
service has ended.
[test_screen_presentation.c](../../ui/tests/test_screen_presentation.c) checks the
question that a refused **Resume** opens: with and without another selection, answered
or left, and not on a page opened from the menu. It also opens the page like after a
restart of the touchscreen: on the way to the front, during an unload or a load, with a
hot nozzle, and before the first status. The page waits, is left, or stops the move.
[test_status_screen.c](../../ui/tests/test_status_screen.c) checks the three buttons
in all seven languages, that **Resume** is locked while the nozzle is hot or a load
is missing, and that it stays available after the question. A refusal while the change
still ends opens no page and is gone with the next status.

[test_locale.c](../../ui/tests/test_locale.c) now also fails for a text that is only in
the language files. English would show its bare key.

94 changes to the code, one at a time, each make a test fail.

## On the emulated printer

The installed image ran with this print service, panel and Web API against the stock
controller firmware, operated on the panel. The job is for PLA at 190 °C and has
relative extrusion, a flow of 85 % and a feeder limit of 30 mm/s. Filament is what
the motor has moved.

| Step | Place | Filament |
| --- | --- | --- |
| The whole job without a pause | | 40.78 mm |
| Paused in the third layer, and another material (ABS) selected | X5 Y10 Z10.6 | 2.97 mm since the start |
| **Set** at the suggested 250 °C: the plate goes down, then the head to the front, then the nozzle heats | X105 Y0 Z205 | no move |
| **Unload** | X105 Y0 Z205 | -360 mm |
| **Load**, and **Done** after 16 mm | X105 Y0 Z205 | then back by 14.0 mm, 85 % of 16.5 mm |
| **Resume** to the end | from X130 Y130 Z0.60 | 37.81 mm |

2.97 and 37.81 mm together are the 40.78 mm of the job without a pause.

- Resume over the API was refused with 409 during the unload, and accepted after
  **Done**: the ABS was selected and somebody had seen it come out.
- The next print of the same file asked first, because it needs PLA.
- That print paused in the fourth layer, after 8.07 mm. This time the change was only
  a load, without another selection, and the person left without an answer. Resume over
  the API was refused with 409, and **Resume** on the panel opened the question with the
  name of the material. After **Done**, **Resume** printed the other 32.71 mm.

Another print of the same file, with a restart of the touchscreen program in the middle
of a move:

- During an unload. The page that was opened next showed the running move with **Stop**.
  Once it had ended, going back turned the nozzle off. The print stayed paused, and
  **Resume** was locked with **Load material first.**
- During an unload again, and back while it still ran. The motor stopped and the nozzle
  went off.
- During a load, which then ran to its end. **Resume** asked for the name of the material.
  After **Done**, **Resume** printed the rest: 1.27 mm before the pause and 39.52 mm after
  it, which is the 40.78 mm of the whole job up to the rounding of the readings.

In that print, **Resume** was also tapped right after leaving the page, while the head was
still on its way to the front. No page opened, the API gave 409, and the print stayed
paused.

An earlier version of this change ran these cases:

- **Unload** while another program held the settings lock showed **Save failed**, and
  nothing moved. When the lock was free, a second tap recorded the unload and the
  feeder pulled back. **Done** removed the record.
- Going back during a load stopped it and turned the nozzle off. The print stayed
  paused, and **Resume** was locked with **Load material first.**
- Stop from the Web during a load ended the print with both heaters off, and the panel
  asked for the plate.
- At a flow of 0 % Pause held at X90 Y90 Z0.80, and the page refused the change.

## Known limits

Resume does not wait until a nozzle that was hotter for the change has cooled down to
the target of the job. The first lines can print hotter.

If a job retracts, then changes the flow, and the pause falls before the filament
returns, the service does not know that retract any more. After a load the new filament
then stands further forward by its length, a few millimetres.

## Not checked

No hardware was available: how clean the nozzle is after a change, how much the new
filament oozes at the front, and whether 16.5 mm fits every material.
