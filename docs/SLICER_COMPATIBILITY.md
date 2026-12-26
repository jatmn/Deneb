# Third-Party Slicer Compatibility

Last reconciled: 2026-12-25

Operator summary: https://deneb3d.dev/docs/slicer-compatibility/

This is the slicer/protocol contract for Deneb. The detailed controller-source
evidence is in
[MARLIN_COMMAND_PROTOCOL_AUDIT.md](evidence/MARLIN_COMMAND_PROTOCOL_AUDIT.md).

## Current support

| Slicer path | Status |
| --- | --- |
| Cura 5.13 with the Deneb plugin and stock UltiMaker 2+ Connect definition | **Target-proven happy path; broader failures remain** |
| Cura 5.14.1 with the same plugin and definition | **HOST-tested [with an emulated printer](evidence/CURA_DESKTOP_2026-12-25.md), failed uploads included** |
| PrusaSlicer 2.9 and OrcaSlicer 2.5 with the [Deneb printer profiles](#third-party-printer-profiles) | **HOST-tested development profiles, printed [on an emulated printer](evidence/SLICER_PRINT_EMULATED_2026-12-25.md) only; not released** |
| SuperSlicer and generic custom profiles | **Not yet released or target-proven** |
| Direct USB/UART streaming to the motion controller | **Unsupported and unsafe** |

The Cura plugin maps Deneb to Cura's maintained
ultimaker2_plus_connect definition. That is the current reference for machine
geometry, nozzle variants, material profiles, and generated print metadata.

## Why generic Marlin profiles are unsafe

The Connect controller is not standard modern Marlin. It uses a framed
sequence/CRC serial transport and private command meanings. In particular:

| Code | Connect/Deneb meaning | Generic modern-Marlin risk |
| --- | --- | --- |
| M401 | Quick-stop and stopped-position report | Modern Marlin uses it to deploy a probe |
| M290 | Controller power budget | Modern Marlin uses it for babystepping |
| M405-M407 | Connect flow-sensor control/readout | Modern Marlin uses them for filament-width sensing |
| M142 w... | Frame light | Connect requires lowercase w |
| M12030 | Top-cap fan | Private Connect command |
| M109/M190 | Deneb accepts and host-rewrites heater waits | Connect controller has no native handlers |
| G280 | Deneb/legacy prime marker | Not a controller G-code |
| G10/G11 | Not implemented by public Connect source | Firmware-retract output is unsafe to assume |

These differences matter both before and after the modern Marlin port. Profiles
must be versioned against the Deneb host and controller protocol versions.

## Offline check for a generated file

Run the host-only checker against one completed, plain-text G-code file.
It opens the file read-only. It cannot upload a job or contact a printer.

```sh
cmake -S printsvc -B build/ci-printsvc -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-printsvc --target deneb-slicer-preflight
build/ci-printsvc/deneb-slicer-preflight job.gcode
```

The checker reports physical line numbers, including comments and blank
lines in the count. It gives command categories, the command and a fixed
explanation. The command is printed only as a letter and at most five
digits, such as `M73`; other opcodes print as `command`. It never echoes
the file name, input lines, parameters or message text.

| Exit | Meaning |
| --- | --- |
| 0 | All commands fit the narrow Connect file rules below |
| 1 | A line was rejected or the file contained no executable command |
| 2 | Usage error, unreadable or changing input, or a non-regular file |

Use uppercase commands and fields, plain decimal values, semicolon comments
and one command per line. The checker covers the commands in item 4 below
and the host-suppressed M117 message. It also accepts `G21`: the
published Connect source has no handler for it, so a controller built
from that source acknowledges it and changes nothing, and millimetres are
its only unit. Whether the carried controller binary matches that source
is not yet proven on a printer. PrusaSlicer and OrcaSlicer write `G21` in
every file. It rejects raw G10/G11, G280,
homing, private machine commands, collisions such as M401, and anything
outside this subset. It checks that M109/M190 waits use an S target the
host can rewrite without rounding it. See the
[host evidence and limits](evidence/SLICER_PREFLIGHT_2026-12-11.md).

A clean result does not establish safe temperatures, tool paths,
retractions, print sequencing or a supported slicer profile. The printer
does not run this tool at job admission. Admission shares its command
table and [refuses a smaller set](#job-checks-in-the-full-print-service).
Host-generated startup and prime sequences remain outside the file check.

### Absolute-mode candidate exports

Use `deneb-slicer-preflight --absolute-profile job.gcode` to test an
absolute-mode export. The candidate must select G90 before motion, set
M82 after G90 and use G92 E0 before the first extrusion move. After another
G90, reselect M82. The checker rejects G91, M83, other origin changes and
files without an extrusion field on a move. The ordinary command checks
still apply. This developer convention gives no printable profile or
geometry guarantee. See [the synthetic tests](evidence/PRODUCT_PARITY_2026-12-12.md).

## Third-party printer profiles

[`slicer-profiles/`](../slicer-profiles/README.md) holds version 2 of the
Deneb printer profiles: one PrusaSlicer config bundle and four OrcaSlicer
machine presets, for the 0.25, 0.4, 0.6 and 0.8 mm nozzles, plus an
OrcaSlicer base process with every acceleration at 0. They are
development profiles with **HOST** evidence only. One job from each slicer
printed to the end [on an emulated printer](evidence/SLICER_PRINT_EMULATED_2026-12-25.md),
with a pause and a separate stop. No real printer has used them.

The build volume, 223 x 220 x 205 mm, and the nozzle sizes come from
`common/print/print_job_file.h` and `common/print/print_profile.c`. The
bed shape leaves out the four bed-clip corners. The retraction length of
6.5 mm is Deneb's own prime retraction. The profiles write plain-text,
absolute-extrusion Marlin (legacy) G-code with firmware retraction,
`M73` progress and machine limits off.

A job then runs in this order:

1. Deneb sends `G90`, then `M220 S100`, `M221 S100` and `M203 E45`, so that no
   job runs with the speed or flow override or the feeder limit of the last one,
   even if that was stopped. `M203 E45` is the limit that the controller starts
   with, and one in the file comes later.
   It sends `M206 X0 Y0 Z0`, homes with `G28 X Y Z`, which lowers the plate
   first, moves to X105 Y0, heats to any targets the request named, then sends
   `G90`, `M82`, `G92 E0` and `G0 F9000`.
2. The reviewed start G-code sets `G90`, `M82` and `G92 E0`, sets the bed
   and nozzle with `M140` and `M104`, and waits with `M190` and `M109`.
   Deneb turns both waits into targets plus host waits.
3. The slicer writes `G21`, `G90`, `M82` and `G92 E0`, then the print.
4. The reviewed end G-code retracts 2 mm with `G92 E0` and `G1 E-2`, then
   sends `M104 S0`, `M140 S0` and `M107`.
5. When the last move has ended, Deneb switches the heaters off, pulls the
   filament back 6.5 mm while the head moves 10 mm in X and in Y toward the
   middle, and lowers the plate 3 mm. It homes X and Y, pushes the 6.5 mm
   forward again, homes Z and switches the fan and the motors off. The next job
   finds the filament where the end G-code left it. Before these moves, Deneb
   sets the flow to 100 % with `M221 S100`. A nozzle
   below 190 °C keeps its filament and does not move aside. Above that, the
   sideways move also needs a position report and an X and Y origin that the
   file has not shifted: `G92 X` or `G92 Y` leaves it out until that axis is
   homed again.

The templates use only reviewed commands. They do not home, prime, park,
switch motors off, use lights or change machine settings, because Deneb
owns those steps. Every job made with these profiles in the
[host runs](evidence/SLICER_PROFILES_2026-12-14.md) passed
`deneb-slicer-preflight --absolute-profile` with no rejected line.
`printsvc/tests/test_slicer_profiles.sh` checks the profile values and
runs the templates through the checker at three temperature pairs.

Since version 2 the start G-code also writes
`;EXTRUDER_TRAIN.0.NOZZLE.DIAMETER` and `;EXTRUDER_TRAIN.0.MATERIAL.GUID`,
the header lines of a Cura job (owner decision, 2026-12-18). The nozzle
is the preset's. The material is the Generic material for the filament
type `PLA`, `PETG`, `ABS`, `CPE`, `PA` or `NYLON`, `PC`, `PP` or `TPU`,
and empty for any other type, which the review shows as **Unknown**. The
match is by filament type alone: a `PLA` job names Generic PLA, so the
review warns while the printer is set to any other material, Generic
Tough PLA, UltiMaker's own PLA or an imported PLA included.

The review reader returned the expected values for files from both
slicers in the [host runs](evidence/SLICER_MATERIAL_NOZZLE_2026-12-18.md),
and the profile test reads them for every preset. One printer showed
them for comment-only copies of four such files in a
[RAM boot](evidence/RAM_PREVIEW_ROUND1_2026-12-22.md#target--usb-folders-and-job-review).
No printer has printed such a job.

Settings outside the printer preset can still add commands. A PrusaSlicer
or OrcaSlicer print preset with nonzero accelerations writes `M204`, a
color change writes `M600` and object labels can write `M486`. The checker
and admission both report them. Printing with these profiles remains a
**TARGET** gate.

## Draft configuration for unsupported slicers

This is a compatibility-development starting point, not a release-ready profile:

1. Start from the slicer's UltiMaker 2+ Connect definition when one exists.
   Otherwise copy physical geometry, nozzle, material, acceleration, and speed
   limits from the matching Cura definition; do not guess them.
2. Select file-based Marlin G-code output, but upload the completed file through
   Deneb. Never connect the slicer directly to the controller UART.
3. Use slicer-generated extrusion moves rather than firmware retract G10/G11.
4. M104, M140, M109, M190, M106, M107, M82, M83, M400, G0/G1, G2/G3, G21,
   G90, G91, and G92 are within the current intended Deneb boundary. This is not yet
   a complete allowlist or third-party-profile proof.
5. Do not emit M92, M290, M401, M405, M406, M407, M998, or M12000-series commands
   from a generic printer profile.
6. Do not add lighting, top-cap, homing, probing, or controller-configuration
   commands to ordinary print-job start/end G-code.
7. Keep all coordinates and temperatures within the selected machine/material
   profile. Deneb's automation safety envelope is not a substitute for slicer
   machine limits.

Deneb currently owns prepare, homing, modal startup, heater-wait translation,
prime handling, pause/resume, abort, and finish cleanup. Third-party start/end
templates must not duplicate those sequences until the profile conformance
fixtures prove the combined behavior.

## Required work before calling a slicer supported

- Export and version the actual profile and reviewed start/end templates.
- Generate representative jobs covering layers, arcs, retracts, travel, support,
  cooling, heating, pauses, completion, and abort.
- Expand the offline command check against the reviewed profiles and
  verify host-generated sequences as well as file contents.
- Reject unknown or unsafe commands before any heat or motion.
- Run host conformance first, then target testing under the physical-machine
  safety contract.
- Publish the Deneb version, controller-firmware version, slicer version, and
  profile hash used for each accepted profile.

## Job checks in the full print service

The service scans the open G-code file before job homing or heating. It uses
the stream's command rules, including rejection of raw `G10`, `G11`, `M92`, `M302`
and the Connect collisions `M290`, `M401`, `M405`, `M406` and `M407`.
Print files and raw manual commands cannot set steps per unit with `M92`.
The slicer can still set the extrusion coordinate with `G92 E0`.
Deneb can still send `M401` to stop motion or cancel a material move.
This is a narrower check than the offline tool. It allows the
existing `G280` prime marker. Deneb's [generated sequences omit
`G10`](evidence/GENERATED_G10_2026-12-11.md).

The installed service reads the job warning preference once when it
starts checking a file. The default is to warn. With rejection enabled,
the first advisory opcode and physical line appear in a refusal before
the printer homes or heats. Existing refusals always apply. The setting
cannot change a running job or validate coordinates, speeds or materials.
The setting is a two-byte record at `/etc/deneb/reject-job-warnings`.
An absent record or `0` followed by a newline means warn. A `1` followed
by a newline means reject. If the record cannot be read or is damaged,
the service rejects jobs that would have raised a warning.

A successful request can reserve a job while the service is still checking
the file. Stop cancels the check. A line rejected during admission leaves
the job unstarted and reports its physical line number. When the opcode
alone is refused, the report names it, for example
`unsupported G-code G10 on line 12`. A second opcode, a parenthesis, a
bad line number, a blank between the letter and its number, as in
`G 11`, or a refused rewrite reports
`unsupported or malformed G-code on line 12`, even beside a refused
opcode. Admission refuses such a blank whatever the number.
Connect reads an adjacent `E` as an exponent in an M-code. For example,
`M4011e-1` can trigger `M401`. Admission rejects such ambiguous spellings
of a blocked M-code as malformed. Separate parameters with spaces.
The service also rejects files with no executable commands.

Admission also reports commands that it sends but the reviewed set does
not cover. It uses the offline checker's command table. The reviewed
commands, `G21`, `M117`, `T0` and Cura's `G280` prime marker stay quiet.
Any other accepted command, or a line with no opcode, is counted. The first one is
named with its line and a fixed reason, for example
`G28 on line 3: homing belongs to Deneb; 3 lines outside the reviewed
command set`. In the default mode the service writes that line to the
system log as `deneb-printsvc: job file warning: ...` and accepts the job.
Active-job status includes the same warning as
`jobWarning` when the full report fits alongside the existing telemetry.
The installed touchscreen shows it from Status after acceptance.
See the [roadmap](PLATFORM_MODERNIZATION_ROADMAP.md#open-owner-decisions)
for the open decisions on commands outside the reviewed set. Run the
offline checker before uploading.

When you review a G-code file, the touchscreen creates a token from the
file identity and the first 128 KiB plus one lookahead byte. During
admission the service recomputes that token from the identity and the
buffers it parses. It rejects a mismatch and checks commands throughout
the file, including those beyond the review window.

The review also shows a preview if the opening comments carry a PNG in
`; thumbnail begin WxH LEN` blocks. The touchscreen reads at most 1 MiB
and stops at the first command. The preview is display only. Admission
and printing do not decode it. The
[limits and tests](evidence/PRINT_PREPARATION_2026-12-14.md) use
generated files, not slicer output.

Close any writer before starting a job. The full service normally takes
a Linux read lease on the job file. It checks the lease and file metadata
before homing. A lease break during preparation requests the normal Stop
sequence. Job status retains the storage error after cleanup. Once
preparation finishes, the service releases the lease.

If the system reports that leases are unsupported, the service can copy
up to 2 MiB to a private RAM file. It seals the copy against writes and
resizing before reading metadata or parsing commands. It compares the
source identity and every block with the copy before accepting the job.
The touchscreen token still uses the original file identity. Printing
uses the sealed copy, so later edits to the original have no effect.
Larger jobs require lease support. A busy writer, a permission error or
a failed copy or seal blocks admission.

On either path, the service verifies each 64 KiB block against its
admission SHA-256 before parsing those bytes for printing. Earlier
commands may already have run when it reaches a changed block.

Stop can interrupt reads of metadata, G-code, the RAM copy and thumbnail
data during admission. Uninterruptible kernel I/O can delay cleanup.
The reader keeps the card lock until it exits, blocking another job
and card maintenance.
