# Pause lifts and parks the nozzle, 2026-12-23

**SOURCE + HOST + emulated printer. TARGET remains blocked.** No printer
was connected, heated or moved. The emulated printer runs the image and the
stock controller firmware, but its heaters, motors and filament are models.

Until now Pause turned the nozzle off and
[left it standing on the part](PAUSE_STOP_2026-12-11.md)
([issue 741](https://github.com/jatmn/Deneb/issues/741)). The reason was
sound: the controller reports a position, but not whether it is homed or
which modes and feed rate are active. The print service now follows its own
commands to know these things, and moves the head only when it does.

## When the head moves

[position_tracker.c](../../printsvc/src/position_tracker.c) reads every
command that is written to the controller during a job. It keeps the
position, which axes are homed, the G90/G91 and M82/M83 modes, the feed rate
and the highest point at which the job has printed. Every move that feeds
filament counts toward that height, up to the higher end of the move. That
includes arcs that end where they start, and new filament fed in one spot. It
leaves out filament that only returns after a retract.

Pause first drains the queued moves with `M400` and asks for a fresh `M114`
report. The head moves only if

- X, Y and Z are homed and inside 0..223, 0..220 and 0..205 mm,
- both modes and the feed rate are known,
- the job has not set a flow (`M221`) below 50 %,
- at least 3 mm of lift are left above the head and the highest printed point,
  the clearance with which the head already crosses a finished print, and
- the report matches the followed position within 0.02 mm on all four axes.

In every other case Pause holds in place as before. That includes a pause
during preparation or while the job waits for a heater, a moved origin (`G92` on
X, Y or Z, or `G28` with a number) and released motors. Homing the axis ends the
last two. A nozzle or plate that still heats while the job goes on, as after
`M104`, does not count as a wait.

A command that the tracker does not know or cannot read without doubt ends parking
for the rest of that job. Commands that change the build volume or the axis directions, such as
`M12000`, end it until the service restarts. A new service does not know about
them.

`M206` sets a home offset for each axis that it names. The controller adds it at
the next `G28` of that axis, and keeps it when the job ends or the service starts
again. So every job begins with three unknown offsets, and only zero followed by a
`G28` of that axis allows parking. The preparation of each job sends
`M206 X0 Y0 Z0` and `G28 X Y Z`. Without that line, or with another offset in the
job, Pause holds.

The service writes a plain `G280` out as its own prime. That feeds filament up to
Z6 and pulls it back 6.5 mm, so a pause in the first layers of such a job parks at
Z16. A pause during the prime parks too. The prime also taught a lesson: its speed
of 1200 went out as `F1.2e+03`. The controller reads that, but the tracker refuses a
number with an exponent, so at first Pause held in place in every job with a prime.
The generated commands now have the same values without an exponent. The tracker is
as strict as before.

At a flow of zero (`M221 S0`) the controller
[skips a move of the extruder alone](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/planner.cpp#L484-L493)
but still reports the filament as moved. Once the flow is back, the next travel
makes up for the skipped move. After a parked pause at zero flow that travel would
feed 6.5 mm too much. If the job itself retracted at zero flow, the travel must still
pull that filament back, and the park moves would prevent it, even after the job has
set the flow back. So after such a flow Pause holds in place for the rest of the job.
A low flow has the same effect on short moves, because the controller skips up to
five steps: 1.5 mm in the file at 1 %, but less than 0.03 mm from 50 % on. So the
limit is 50 %. An earlier job has no effect: the preparation of each job sends
`M221 S100`, and its `G28` drops what is left of a skipped move.

A retract that returns at another flow returns with another length. So filament that
returns after the flow has changed counts as printed, up to the next retract. An
`M221` that repeats the flow changes nothing. The first one of a job counts as a
change, because the flow is unknown before it. The controller cuts the percentage to a
whole number of 16 bits, and the tracker does the same; above 32767 Pause holds too.
A difference of up to 0.001 mm is not new filament either. That is less than half a
step of the extruder, and rounding can cause it if `G92 E` or `M83` stands between a
retract and its return. The tracker keeps such an amount in its balance, so many of
them add up to new filament.

Arcs need more care. The controller turns from the start to the direction of
the end, backwards for G2, and moves to the end itself last. If turn and height
together come to less than 0.001 mm, the
[published arc planner](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/motion_control.cpp#L29-L51)
skips the arc. The controller then reports an end that the head never reached
and filament that it never fed. The tracker makes the same calculation:

| Arc | Controller |
| --- | --- |
| Ends in line with start and center, on the same side of the center | G3 skips it, G2 makes a full circle. With both I and J, rounding can swap the two. |
| Ends just ahead of that line, in the direction of the arc | Short arc, skipped below 0.001 mm |
| Ends just behind that line | Almost a full circle |
| Has neither I nor J, such as one with R | Skipped |
| Ends closer to the center or farther away than it starts | Decided by the direction alone, as above |
| Changes the height by 0.001 mm or more | Always runs |
| Only feeds filament | Skipped |

Where rounding could change the result, the tracker expects both. That is up to
0.0005 mm at each limit, plus 0.002 mm per meter of radius, and more if the end
is closer to the center than the start.

After a skipped arc the controller keeps two positions: the one it reports, and
the one from which it plans the next move. The tracker keeps both too. As long
as they differ, Pause holds in place. What brings them together decides what
happens to the distance and the filament that the arc left out:

| Next command | Position | Filament |
| --- | --- | --- |
| A move, with or without X, Y, Z or E | The head goes from the real place to the place in the job. It can park again. | Fed on this move, which counts as printed up to its higher end |
| `G92 E` | Still differs until the next move | Never fed. The next move prints nothing. |
| `G28` | Known again with the next absolute move | Never fed |
| `G28` for single axes, or `G92` on X, Y or Z | The other axes that were left behind have another origin. Pause holds in place until they are homed. | Never fed |
| `M84` | Unknown until `G28` | Fed on the next move |

The controller cuts an arc into straight lines, one for each whole millimeter.
It divides the way from the position that it reports, but the first line starts
where the last move ended. So this line alone makes up for the filament that
skipped arcs left out, and the other lines can take it back. The tracker follows
the first line and the rest apart. Without such a gap, height and filament change
evenly from one end of an arc to the other, and so does every straight move.

The tracker knows less than the controller, so it stays careful in these cases:

- After `G28` an axis has no known place until the job names one. The reply does
  not contain the home coordinate. Filament fed before that counts as printed at
  the top of the build volume, and so does filament fed while the origin of Z has
  moved or its motor was released.
- An origin that was moved counts as moved until the axis is homed, even if a
  later `G92` happens to restore it.
- `M84` for one of X, Y and Z counts for all of them.
- An arc within the rounding margin counts as run and as skipped. If rounding
  could change the number of its lines, filament that a skipped arc left out
  counts up to the higher end of the arc.
- Filament that returns after a retract counts as printed if the head moves at
  the same time.

The stock controller firmware on the emulated printer ran and skipped these as
the published source predicts:

| From | Arc | Result |
| --- | --- | --- |
| X100 Y100 | `G3 X100.04 Y100 I10 J0` | Skipped |
| X100 Y100 | `G3 X100 Y100 I10 J0` | Skipped |
| X100 Y100 | `G2 X100 Y100 I10 J0` | Full circle |
| X95.6 Y90.8 | `G2 X95.6 Y90.8 I3.5 J3.2` | Skipped |
| X95.6 Y90.8 | `G3 X95.6 Y90.8 I3.5 J3.2` | Full circle |
| X105.4 Y105.1 | `G2 X105.4 Y105.1 I5.5 J5.8` | Full circle |
| X100 Y100 | `G3 X100 Y100.005 I10`, `G2 X100 Y99.999 I10` | Almost full circles |
| X100 Y100 | `G2 X100.04 Y100 I10`, `G2 X105 Y100 I10` | Full circles, then to the end |
| X100 Y100 | `G3 X105 Y100 I10` | Skipped |
| X100 Y100 | `G3 X110 Y120 I10` | Three quarters of the circle, then to the end |
| X100 Y100 | `G2 X110 Y110` | Skipped |
| X100 Y100 | `G2 X110 Y110 Z0.6` | Straight to the end |

It also did what the table above says after a skipped arc. Each row starts at
X100 Y100 with `G3 X120 Y110 R10` and ends with `G0 X60 Y60`:

| In between | Head at the end | Filament fed on the way |
| --- | --- | --- |
| `G92 E0` (the arc had 5 mm) | X60 Y60 | None |
| `G28` (the arc had 5 mm) | X60 Y60 | None |
| `G28 X` (the arc had 5 mm) | X60 Y50 | None |
| `G92 X120` | X40 Y50 | - |
| `G92 X100` | X60 Y50 | - |
| `M84` (the arc had 5 mm) | X60 Y60 | 5.00 mm |

An arc with 4 mm and then `G2 X100 Y100 I-10 J-5`, which sets E back to its old
value: the filament went 3.88 mm forward on the first line and back again by the
end of the arc. That is the 4 mm, less the first of 35 equal steps back.

The controller skips other moves too, but these need no care. It leaves out a
move of five steps or less (0.06 mm in X and Y, 0.01 mm of filament), and the
next move makes up for it. Below 170 °C, or above 1000 mm in one line, it feeds
no filament but counts it, so the forward feed at Resume still equals the
retract.

## The moves

| Step | Pause | Resume |
| --- | --- | --- |
| 1 | `M400`, `M105`, `M114`: drained and confirmed | Heat and position confirmed twice, [as before](PAUSE_STOP_2026-12-11.md#resume-confirmation-and-its-limits) |
| 2 | Retract 6.5 mm | Push the 10 mm back, still at X5 Y10 |
| 3 | Lift straight up to 10 mm above the highest printed point, never above Z205 | Travel at park height to above the saved point |
| 4 | Travel to X5 Y10 | Go straight down to it |
| 5 | Retract 10 mm more | Push the last 6.5 mm back |
| 6 | `M104 S0`, `M400`, `M114` must match | Restore extruder position, modes and feed rate, `M400`, `M114` must match |

The plate stays warm. The moves are plain `G0` and `G1`. Firmware retraction
(`G10`, `G11`) is not used.

**Known limit:** X5 Y10 is where UltiMaker firmware parks too, but it lies inside the
[printable area](SLICER_PROFILES_2026-12-14.md). A plate-filling part or a brim can be
below the parked nozzle. The lift clears it, but a drop can fall on it. The corner
outside that area holds a plate clip, and nothing shows yet that the nozzle clears it.

Resume puts back exactly the filament that Pause pulled back, as [UltiMaker
firmware does](https://github.com/jatmn/Deneb/issues/741). Any more would hang
from the nozzle and be dragged onto the part. There is also no wipe across the
part, because at print height the nozzle could hit a taller object.

The controller ignores extrusion below 170 °C but still counts it. The
filament moves are therefore left out when the nozzle target or its reading is
below 175 °C. The head still parks.

## When something goes wrong

- No job line is sent between Pause and the confirmed return. The service
  reports Paused only when the head is parked and the nozzle target is zero.
- Draining, leaving the part or holding in place, and returning have 60 seconds
  each, however long the stage before took. Reheating keeps its ten minutes. A
  missed deadline is a fault.
- A lost or damaged packet goes out again, as the
  [fault policy](../FAULT_POLICY.md#faults-and-transport-recovery) describes.
- A garbled reply, an unknown packet number, a closed port, or a park or
  return position that does not match is a fault. The service then tries to
  stop the motors and turn off both heaters, and the job does not continue.
- Stop works in every phase. It sends no move and leaves the head where it is.
  A move that the controller has already accepted still finishes.
- After Stop or a fault while parked, the filament stays pulled back by up to
  16.5 mm, because Stop moves nothing and the nozzle is cold. The next job does
  not know this, so its start can come out thin or empty.
- A job whose nozzle target is zero is parked too, but Resume refuses it.
  Only Stop ends that pause.

## Host tests

[test_pause_park.c](../../printsvc/tests/test_pause_park.c) runs whole jobs
through the print service against a controller that keeps its own position,
modes, temperatures and filament. The measure is the print: every job line
must start and end at the same place, with the same filament and feed rate,
as in a run without a pause.

- A pause after every single line of an M82 job (with arcs, `G92` and
  retracts), an M83 job and a G91 job.
- The lift near the top of the build volume, with 2.99, 3.00 and 3.01 mm left.
- The lift beside a taller finished object that was printed with lines, full
  circles, arcs that rise or fall, a vertical move or a dot in one spot, and over
  three pauses in the same place. The lift does not add up.
- A pause after every line of a job that starts with a plain `G280`, for each of
  the four nozzle sizes. It parks after every line, also during the prime.
- 20 jobs with home offsets, three of them after a start of the service with an
  offset on every axis. Pause parks after the normal preparation, also after a
  manual Home or move. That preparation is `G90`, `M220 S100`, `M221 S100`, `M203 E45`,
  `M206 X0 Y0 Z0`, `G28 X Y Z` and `G0 X105 Y0 F9000`, and the test compares it line
  by line. Pause holds in a job whose preparation starts after `M206` and after an
  offset that the job sets. An `M206` that gets lost goes out again, and Pause
  parks. The simulated controller applies the offset, so parking with one would leave its build volume. One job
  retracts at zero flow and Pause holds, and in the job after it Pause parks.
- Outside a pause every command must arrive as in the run without one, not only the
  moves. During a pause only the commands of Pause, Resume and Stop may arrive.
- After every fault with a working serial link, `M401`, `M104 S0` and `M140 S0`
  must arrive once and in this order, then nothing but `M105`. The controller must
  stop and turn both heaters off.
- A flow percentage (`M221`) of 50 and 120. It scales the way back as much as the
  way out, so the filament ends where it was, like after the retracts of the job.
  Nothing can change it during a pause: job lines wait, and a manual `M221` is
  refused.
- A flow of 0, 0.9 (which the controller cuts to 0) and 1 %, with and without a
  retract of the job, and with and without `G92 E0` after it. Pause comes while the
  flow is low, or directly after `M221 S100`, and again one travel later. It holds
  each time, and the filament is the same as without a pause. If Pause parks instead,
  the filament differs after the travel. The simulated controller skips a move of the
  extruder alone with at most five steps, like the published source.
- A retract that returns high above the print. After a change of the flow the next
  pause lifts from there, or holds without room for that. After an `M221` with the same
  flow, after `G92 E0` and after `M83` it lifts from the print.
- No command that reaches the simulated controller may have an exponent.
- A cold nozzle, a zero nozzle target, and 14 commands after which Pause must
  hold in place.
- Six skipped arcs: Pause holds in place directly after the arc and parks after
  the next move. The simulated controller skips arcs by the published formula,
  and its next move feeds what they left out. Four more jobs go on with `G92 E0`
  and a travel at Z203, or with `G28`. Pause parks 10 mm above the print there too.
- Two skipped arcs at Z50, each before an arc that feeds their filament and takes
  it back. The next pause, at Z5, lifts to Z60.
- Every parked pause is also compared with the highest place at which the
  simulated controller really fed new filament.
- Draining, leaving or holding, and returning that take 59 seconds each, and a
  drain that takes longer than its 60 seconds.
- A lost reply, a lost command, a damaged packet, a garbled or shifted
  position report, a closed port and Stop, each at every command of Pause and
  of Resume. After the first three the print must come out as without a pause.
- While parked: a second Pause, refused heater and motion commands, a head
  that was moved, and a closed port.

[test_position_tracker.c](../../printsvc/tests/test_position_tracker.c) compares
the tracker with a small model of the published controller source. The model
keeps the reported position, the place where the next move starts, the place of
the head, and the highest point with new filament. It runs an arc line by line,
as the source does.

- 50,000 random jobs of about 50 commands each: straight moves and arcs, with
  and without E, `G28` for all and for single axes, `G92` on each axis, M82/M83,
  G90/G91, M84, M221, home offsets, and about 25,000 primes as the service writes
  them.
  Many of the arcs are skipped or within the margin, and about 850 feed filament
  and take it back. More than 10,000 refills in one spot differ from their retract by
  about as much as the tracker allows for rounding, some by less and some by more.
  After every command the tracker must not
  trust a wrong position or miss a printed height. It must also trust a right
  position and count no height without filament, except in the cases listed above.
- The exact state after a prime: place, modes, speed, 6.5 mm pulled back and Z6 as
  the highest printed point.
- Six jobs about filament that an arc feeds and takes back, with the exact number
  of lines.
- Eight jobs with refills that are up to 0.0011 mm longer than the retract, and with
  tiny amounts that add up or belong to a thin line.
- 37 arcs for every way to a zero length, 12 commands after a skipped arc, and
  20,000 random arcs, most of them around the zero point.

With the print service from before this change the first pause fails at the
check for the parked position. All print service tests pass in the development
and in the image configuration. Both tests also pass with the address, undefined
behavior and float conversion sanitizers of Clang.

```sh
cmake -S printsvc -B build/ci-printsvc -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-printsvc --parallel 4
ctest --test-dir build/ci-printsvc --output-on-failure
```

## Emulated printer

The service with this change ran in the image on the emulated printer, with the
stock controller firmware. The jobs are Cura-like: a 20 mm square in four
layers, nozzle 210 °C, plate 40 °C. Only the jobs in the last three rows have a prime,
so the earlier runs did not show the exponent. The bench reads the machine once
a second. Filament is the length the extruder has moved forward since the bench
started, so 27.00 → 20.50 is a 6.5 mm retract.

The last two rows used the build before the rule for a low flow, and the others
earlier builds of this change. The two single runs with a skipped arc below had
the arc table above, but not yet the two positions. The tower of circles ran before
the rule for arcs that end in line with start and center, and the runs without arcs
before the 3 mm margin, all arc rules and the deadline per stage. A later build ran
the job with the prime again after a manual Home. Pause parked in the prime at Z16.10
and in the print at Z16.00, and the job ended with 75.99 mm.

| Run | Point of the pause | Parked | After Resume |
| --- | --- | --- | --- |
| M82, one pause | X110 Y110 Z0.60, filament 29.70 | Seen at X104.69 Y104.94 Z10.60 with 23.20, then X5 Y10 Z10.60 with 13.20 | 23.20 on the way back at Z10.60, then X110 Y110 Z0.60 with 29.70 |
| M83, first pause | X93 Y107 Z0.40, filament 27.00 | X5 Y10 Z10.40 with 10.50 | 20.50 on the way back at Z10.40, then down at X93 Y107 to Z0.40, prints on |
| M83, second pause, after the job's own retract | X93 Y93 Z0.60, filament 36.80 | X5 Y10 Z10.60 with 20.30 | 30.30 at Z10.60, then down at X93 Y93 to Z0.60, prints on |
| Arcs, M82: a tower of circles, two arcs each, to Z3.00, then a low part | X109 Y100 Z0.40, filament 40.58 | X5 Y10 Z13.00 with 24.08 | 34.08 on the way back at Z13.00, then down at X109 Y100 to Z0.40, prints on |
| Skipped arcs, M82: one with filament, `G92 E2` and a travel at Z203, then another one and `G28` | X110 Y110 Z0.60, filament 29.00 | X5 Y10 Z10.60 with 12.50 | 22.50 on the way back at Z10.60, then down at X110 Y110 to Z0.60, prints on |
| Skipped arc at Z50, M82: the next arc feeds 4 mm there and takes it back, then on at Z0.20 | X93 Y107 Z0.40, filament 27.00 | X5 Y10 Z60.00 with 10.50 | 20.50 on the way back at Z60.00, then down at X93 Y107 to Z0.40, prints on |
| Prime, M82: a plain `G280`, then a 30 mm square in six layers | X90 Y90 Z0.60, filament 32.50 | X5 Y10 Z16.00 with 16.00 | 26.00 above X90 Y90, then down to Z0.60, prints on |
| The same job after `M206 X10 Y-5 Z1` in the job before, a restart of the service and a manual Home. First pause, in the prime | X105 Y0 Z6.10, filament 8.50 | X5 Y10 Z16.10 with -8.00 | 2.00 on the way back at Z16.10, then down at X105 Y0 to Z6.10 with 8.50, prime goes on |
| Its second pause, in the print | X90 Y90 Z0.60, filament 32.50 | X5 Y10 Z16.00 with 16.00 | 26.00 above X90 Y90, then down to Z0.60, prints on |

- All seven jobs finished. The filament total is 50.40 mm for the squares and
  57.76 mm for the tower of circles, which is what the files contain. It is
  50.40 mm for the skipped arc at Z50 too, and 49.70 mm for the two skipped arcs
  before it, because the controller never feeds their 0.70 mm. The two jobs with the
  prime ended at 76.00 mm: 8.50 for the prime and 72 in the file, less its last retract.
- The prime fed 8.50 mm on the way up to Z6, pulled 6.50 mm back and moved from Y0 to
  Y10. The pause at Z0.60 therefore lifted to Z16.
- The job with `M206 X10 Y-5 Z1` homed again after it. X70 Y50 Z5 in the file was then
  X60 Y55 Z4 on the machine, and Pause held in place there. The places in the last two
  rows are on the machine too, so the offset was gone.
- The lift in the arc job starts from the circles at Z3.00, not from the layer
  at Z0.40 that was being printed.
- The head reached full height before it moved sideways, and the second lift
  started from the printed height, not from the first park height.
- The state became Paused after the last park move and with the nozzle heater
  off. The plate stayed at 40 °C.
- **A pause of 60 seconds:** the nozzle cooled to 167.6 °C. Resume heated it for
  18 seconds, and the filament moved only at 210 °C. The job finished with the
  same 50.40 mm.
- **An arc that the controller skipped, earlier in the job:** the square with
  `G3 X100.04 Y100 I10 J0` from X100 Y100 in its first layer, and a job with an
  arc without a center. A pause a few moves later parked at X5 Y10 Z10.40,
  returned to Z0.40, and both jobs finished with the filament in their files,
  50.40 and 33.55 mm.
- **Zero flow:** a job with the prime set `M221 S0`, and Pause came just before its
  `M221 S100` and a travel. Pause held at X120 Y98 Z0.20, and the job ended with
  10.50 mm, which is right. The build before this rule parked and ended with 17.00 mm.
  In that run Pause still parked again after the job had set the flow back. That it
  now holds until the job ends was tested on the host only.
- **Stop while parked:** both heaters went off, the head stayed at X5 Y10
  Z10.60, and no job line followed.
- **Nozzle heater without power, found at Resume:** the controller reported the
  heater fault after about 30 seconds. Both heaters went off, the head stayed
  parked, no job line followed and the job ended as failed.
- **Controller restarted while parked:** the restart turned the heaters off
  and the replies stopped. The service stayed in Paused. Resume was accepted
  but moved nothing, because no reply came. Without Stop it would have ended at
  its ten-minute deadline. Stop ended in a fault after its own 60 seconds. No
  job line was sent.

The time from the button to Paused was 12 to 15 seconds. Nearly all of it is
the moves that the controller had already accepted.

## Open target work

The [safety gate and the supervised tests](PAUSE_STOP_2026-12-11.md#required-target-work)
stay open. Emulation cannot show

- lost steps, or a head or plate that sags while the motors hold for hours,
- how much a real nozzle leaks while it cools and heats, and whether 16.5 mm
  comes back without a gap or a blob,
- how the plate and the head move at these speeds beside a real part, and
- how long a real printer moves on after Stop.

A supervised test must stay within 0..190 mm. The lift is 10 mm above the
highest printed point, so the part must stay below 180 mm.
