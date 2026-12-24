# Pause parks the nozzle away from the part, 2026-12-23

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
report. The head leaves the part only if

- X, Y and Z are homed and inside 0..223, 0..220 and 0..205 mm,
- both modes and the feed rate are known,
- at least 3 mm of lift are left above the head and the highest printed point,
  the clearance with which the head already crosses a finished print, and
- the report matches the followed position within 0.02 mm on all four axes.

In every other case Pause holds in place as before. That includes a pause
during preparation or a heat wait, a moved origin (`G92` on X, Y or Z,
`M206`), released motors, a command the tracker does not know or cannot read
without doubt, and a sequence reset that may have dropped a command. It also
includes three kinds of arc: without a radius, with an end that is not on its
circle, and with an end in line with start and center. The
[published arc planner](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/motion_control.cpp#L29-L51)
can skip such an arc, and the controller then reports an end that the head
never reached and filament that it never fed. An unknown command or such an arc
ends parking for the rest of that job. Commands that change stored offsets or
axis settings end it until the service restarts.

The third kind includes most circles that end where they start. The stock
controller firmware on the emulated printer ran and skipped these as the
published source predicts:

| From | Arc | Result |
| --- | --- | --- |
| X100 Y100 | `G3 X100.04 Y100 I10 J0` | Skipped |
| X100 Y100 | `G3 X100 Y100 I10 J0` | Skipped |
| X100 Y100 | `G2 X100 Y100 I10 J0` | Full circle |
| X95.6 Y90.8 | `G2 X95.6 Y90.8 I3.5 J3.2` | Skipped |
| X95.6 Y90.8 | `G3 X95.6 Y90.8 I3.5 J3.2` | Full circle |
| X105.4 Y105.1 | `G2 X105.4 Y105.1 I5.5 J5.8` | Full circle |

With both I and J, the rounding in the controller decides. So only a clockwise
circle with I or J zero counts as certain. An arc that also changes Z always
reaches its end.

The controller skips other moves too, but these need no care. It leaves out a
move of five steps or less (0.06 mm in X and Y, 0.01 mm of filament), and the
next move makes up for it. Below 170 °C, or above 1000 mm in one line, it feeds
no filament but counts it, so the forward feed at Resume still equals the
retract.

## The moves

| Step | Pause | Resume |
| --- | --- | --- |
| 1 | `M400`, `M105`, `M114`: drained and confirmed | Heat and position confirmed twice, [as before](PAUSE_STOP_2026-12-11.md#resume-confirmation-and-its-limits) |
| 2 | Retract 6.5 mm | Push the 10 mm back, beside the part |
| 3 | Lift straight up to 10 mm above the highest printed point, never above Z205 | Travel at park height to above the saved point |
| 4 | Travel to X5 Y10 | Go straight down to it |
| 5 | Retract 10 mm more | Push the last 6.5 mm back |
| 6 | `M104 S0`, `M400`, `M114` must match | Restore extruder position, modes and feed rate, `M400`, `M114` must match |

The plate stays warm. The moves are plain `G0` and `G1`. Firmware retraction
(`G10`, `G11`) is not used.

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
- A lost or garbled reply, a request to resend, a closed port, or a park or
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
- A cold nozzle, a zero nozzle target, and 20 commands after which Pause must
  hold in place, for arcs also directly after the arc. The simulated controller
  skips arcs by the published formula, and its next move feeds what they left out.
- Draining, leaving or holding, and returning that take 59 seconds each, and a
  drain that takes longer than its 60 seconds.
- A lost reply, a lost command, a damaged packet, a garbled or shifted
  position report, a closed port and Stop, each at every command of Pause and
  of Resume.
- While parked: a second Pause, refused heater and motion commands, a head
  that was moved, and a closed port.

With the print service from before this change the first pause fails at the
check for the parked position. All print service tests pass in the development
and in the image configuration. The new test also passes with the address and
undefined behavior sanitizers.

```sh
cmake -S printsvc -B build/ci-printsvc -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-printsvc --parallel 4
ctest --test-dir build/ci-printsvc --output-on-failure
```

## Emulated printer

The service with this change ran in the image on the emulated printer, with
the stock controller firmware. The jobs are Cura-like: a 20 mm square in
four layers, nozzle 210 °C, plate 40 °C. The bench reads the machine once a
second. Filament is the length the extruder has moved forward since the bench
started, so 27.00 → 20.50 is a 6.5 mm retract.

The run with a skipped arc used the pause code described here. The other two arc
jobs ran before the rule for arcs that end in line with start and center, and
the runs without arcs before the 3 mm margin, all arc rules and the deadline per
stage.

| Run | Point of the pause | Parked | After Resume |
| --- | --- | --- | --- |
| M82, one pause | X110 Y110 Z0.60, filament 29.70 | Seen at X104.69 Y104.94 Z10.60 with 23.20, then X5 Y10 Z10.60 with 13.20 | 23.20 on the way back at Z10.60, then X110 Y110 Z0.60 with 29.70 |
| M83, first pause | X93 Y107 Z0.40, filament 27.00 | X5 Y10 Z10.40 with 10.50 | 20.50 on the way back at Z10.40, then down at X93 Y107 to Z0.40, prints on |
| M83, second pause, after the job's own retract | X93 Y93 Z0.60, filament 36.80 | X5 Y10 Z10.60 with 20.30 | 30.30 at Z10.60, then down at X93 Y93 to Z0.60, prints on |
| Arcs, M82: a tower of circles, two arcs each, to Z3.00, then a low part | X109 Y100 Z0.40, filament 40.58 | X5 Y10 Z13.00 with 24.08 | 34.08 on the way back at Z13.00, then down at X109 Y100 to Z0.40, prints on |

- All three jobs finished. The filament total is 50.40 mm for the squares and
  57.76 mm for the arcs, which is what the files contain.
- The lift in the arc job starts from the circles at Z3.00, not from the layer
  at Z0.40 that was being printed.
- The head reached full height before it moved sideways, and the second lift
  started from the printed height, not from the first park height.
- The state became Paused after the last park move and with the nozzle heater
  off. The plate stayed at 40 °C.
- **A pause of 60 seconds:** the nozzle cooled to 167.6 °C. Resume heated it for
  18 seconds, and the filament moved only at 210 °C. The job finished with the
  same 50.40 mm.
- **An arc without a center in the file:** Pause held in place at X109 Y100 Z0.40
  with the nozzle off, and the print went on from there after Resume.
- **An arc that the controller skipped:** the square with
  `G3 X100.04 Y100 I10 J0` from X100 Y100 in its first layer. A pause in the
  second layer held in place at X93 Y107 Z0.40. The job finished with 50.40 mm.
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
