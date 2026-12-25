# Material change rehearsal, 2026-12-12

**SOURCE.** The old screen could offer Load from residual heat before the
operator set a target. After Set, the general manual control guard also
blocked the screen's own move when the service reported standalone heating.

The touchscreen now requests Set, Load or Unload through a named material
macro. The service checks the previous nozzle target and excludes print
work and competing manual operations. Loading and unloading require the
selected and reported nozzle targets to agree, the bed target to be off,
and both nozzle temperatures to be within 170 to 260 °C. The current
reading must be within 2 °C of the target. A slider edit disables movement
until the selected value matches the accepted target again.

Each material macro ends with a decimal string field named `request`.
The local UI sets bit 63 on a monotonic nanosecond reading. The service
only accepts readings after its startup and the previous request,
at most the current reading and less than five seconds old. It consumes
the token even if a later check rejects the action. The same token becomes
`manualId`, so a missing admission reply leaves the UI able to monitor or
stop that exact action. Set only changed the target then. Since
[24 December](#head-position-and-hand-steps-on-the-emulated-printer) it is an
operation as well.
The UI never retries a move automatically.

The service pairs a complete controller T0 report with the immediately
following numbered acknowledgement of its M105 request. A sample expires
five seconds after the request. It checks the sample at admission and
before sending each part of the existing material move. The service
refuses manual GCODE containing an extruder field or a retract or prime
command. Tests include compact, numbered and changed-feedrate forms.

**HOST.** The following checks passed using a local socket pair and stub
touchscreen backends. No printer was contacted.

- `deneb-material-flow-tests` exercised target changes, an active job,
  an unavailable link, missing, duplicate, unsolicited, malformed,
  non-finite, stale and out-of-range readings, an unnumbered reply, and
  expiry between admission and dispatch. The fixture drained the unload
  barrier, rejected an identical retry, admitted a separate load,
  rejected the previous operation's
  cancellation and checked that a matching cancellation waited for
  cleanup before publishing completion and a zero nozzle target.
- `deneb-touchscreen-motion-tests` exercised the heat controls, disabled
  moves, explicit Unload then Load, missing admission replies, status loss,
  failed Stop, retry and exit cooldown. After Unload the operator must
  choose Load explicitly. The UI never uses an estimated duration as
  evidence of completion.
- `deneb-screen-presentation-tests` drove the LVGL controls and checked
  movement, cancellation and timeout while another screen covered the
  workflow. Both UI tests compared the complete macro payloads, including
  direction, target, previous target and request ID.

```sh
cmake -S printsvc -B /tmp/deneb-flow -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build /tmp/deneb-flow --target deneb-material-flow-tests -j2
ctest --test-dir /tmp/deneb-flow -R deneb-material-flow-tests --output-on-failure
cmake -S ui -B /tmp/deneb-flow-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Debug \
    -DDENEB_IMAGE_STORAGE=ON -DDENEB_IMAGE_BOOT=ON
cmake --build /tmp/deneb-flow-ui -j2
ctest --test-dir /tmp/deneb-flow-ui -R 'motion-tests|presentation-tests' --output-on-failure
```

**BLOCKED.** Host replies cannot establish actual feed distance, material
flow, physical stop latency or cooling. The interactive image still needs
supervised hardware checks for load, unload, change, heater display, Stop
during heat and motion, and exit cooldown. These require separate
authorization for heat and motion. No such operation ran here.

## Head position and hand steps on the emulated printer

2026-12-24 · **HOST · EMULATED**. Load used to heat and push filament wherever
the head stood, and the page did not say how the filament gets to the nozzle
([issue 743](https://github.com/jatmn/Deneb/issues/743)).

The run used an installed Deneb image in QEMU with the panel program and the
print service of this change. UltiMaker's controller firmware ran in a
simulated controller that counts motor steps and models the end switches and
the heaters. Taps went through the panel's input device. The same steps on the
image without this change heated at once at X100 Y120 and fed 8 mm there.

| Tap | What the printer did | What the page said |
| --- | --- | --- |
| Set, 210 °C | Plate down to Z207, X and Y home, X105 Y0, then heater on | Keep your hands clear, then heating |
| Stop during the homing | Homing ended, heater never on, no filament moved | Set a target |
| Load | Nothing | Three steps at the feeder |
| Load again | Fed 1 mm/s at X105 Y0 | Tap Done when clean filament comes out |
| Done | Stopped feeding, 2 mm back, heater off | Load finished, nozzle off |
| No Done | The same after 180 mm in three minutes | Tap Done if clean filament came out |
| Unload, twice | 360 mm back | Pull the filament out by hand |

- A print was stopped at X30 Y30 Z0.4. Until **Print removed** was tapped, Set
  stayed grey, the page opened the plate question, and no motor turned. After
  it, Set lowered the plate from Z0.4 to Z207 before X or Y moved.
- ABS was selected, then PLA. The page suggested 250 °C, the value for ABS, and
  said why. A load that ran its three minutes did not change that, and **Done**
  was offered afterwards. After **Done** the slider went to 210 °C.
- **Done** was grey while the head homed and moved to the front, and the page
  said so. It became available when the feeder moved.
- ABS was loaded again and confirmed with **Done**, then PLA was selected for the
  next change. The page suggested 250 °C, also after a restart of the panel
  program and after PETG was selected instead. PLA selected with **Already in
  the nozzle** switched on brought it to 210 °C.
- `init.gcode` ran to its end. Its `G92 E0` is the only extruder line in the
  installed macros, and the service accepts exactly that line in a macro file.

[deneb-material-flow-tests](../../printsvc/tests/test_material_flow.c) checks
the same order of commands, a cancellation during the homing, an occupied
plate, both ends of a load and a feed from the Web UI after its own heating. It
also runs every macro file that the image installs.
[deneb-screen-presentation-tests](../../ui/tests/test_screen_presentation.c)
covers a change to a hotter and to a cooler material and a load that ran its
time. It also walks 19 orders of selecting, loading, stopping and unloading ABS,
PETG and PLA through the pages, at once and with 15 minutes and closed pages in
between. The suggestion always has to cover each material that nobody has
confirmed to be gone. The confirmation is **Done**, **Already in the nozzle**
in Set Material, or continuing a print that needs the selected material. An
unload ends it before the filament moves, also when it is stopped halfway.

## A selected material before a print

2026-12-24 · **HOST · EMULATED**. A selection used to count as the loaded
material at once, so a PLA file started with ABS still in the printer as soon as
PLA was selected. Now the printer asks once before such a print. The same machine
ran with the panel program, the print service and the API of this change. Each
job was stopped after its start.

| Selected, older material not confirmed as gone | File | Result |
| --- | --- | --- |
| PLA after ABS | PLA from Cura's upload route | Waits, loaded material **Unknown** |
| The same, continued by the API's `force` | PLA | Started, the older material was forgotten |
| ABS after PLA after an imported silicone | ABS, continued on the panel | Started, forgotten in the same way |
| The same, next file | ABS | Started without a question |
| PLA after ABS | ABS from Saved jobs, continued | Started, still asks before a PLA file |

- The API kept reporting the selected material during all of this.
- The imported silicone stayed recorded while PLA and then ABS were selected.
  Its print temperature was not known in this run, so it counted as the hottest
  one. (A profile now [keeps its own temperature](BUILT_IN_MATERIALS_2026-12-24.md).) The
  Change Material page suggested 250 °C for ABS and asked for the temperature
  of the hotter of the two materials.
- The page was open while the PLA file was continued and stopped again. It then
  changed its suggestion from 250 °C to 210 °C.

[deneb-printsvc-tests](../../printsvc/tests/test_printsvc.c) checks the upload,
the refused, lost and accepted answer and a selection that changes while the
question is open.
[deneb-cluster-configuration-tests](../../web/tests/test_cluster_configuration.cjs)
does the same with the API and the print service, and
[deneb-print-review-tests](../../ui/tests/test_print_review.c) with a file from
USB and from the card.
[deneb-setup-tests](../../ui/tests/test_setup.c) lets the panel select another
material while the answer for the earlier one is saved.

### A change while the job waits

2026-12-24 · **HOST · EMULATED**. The same day on a new emulated printer that was
set up on its panel. Its image was a test merge of `main` with #758, #766, #771
and #776, and the panel program, the print service and the API came from this
change before its rebase on #758. PLA was selected.

| Step on the panel | Result |
| --- | --- |
| **Unload** while another program held the settings lock | **Save failed**, no filament move, no record |
| **Unload** after the lock was free | Record saved, the feeder pulled back until **Stop** |
| PLA file from the upload route | Waits, installed material **Unknown**, three buttons |
| **Change Material**, then back | The same question again, the job still waits |
| **Change Material**, **Set**, **Load**, **Done** | Heated and fed at the front, 2 mm back, nozzle off, record gone |
| Back to the question | Installed **PLA**, required **PLA**, no warning text |
| **Continue Anyway** | The print started |

The emulator has no filament. Whether 2 mm stop the oozing, and how far a
person has to push the filament by hand, is not tested.
