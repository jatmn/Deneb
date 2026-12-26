# Deneb slicer profiles

Version 2. Printer profiles for an UltiMaker 2+ Connect running Deneb.
They are **HOST**-tested only. One job from each slicer printed to the end
[on an emulated printer](../docs/evidence/SLICER_PRINT_EMULATED_2026-12-25.md).
No real printer has used them, so they are development profiles, not a
released or supported slicer path. See
[slicer compatibility](../docs/SLICER_COMPATIBILITY.md#third-party-printer-profiles)
for the rules and the [evidence](../docs/evidence/SLICER_PROFILES_2026-12-14.md)
for the test runs.

| File | Slicer | Import |
| --- | --- | --- |
| `prusaslicer/deneb-um2plus-connect.ini` | PrusaSlicer 2.9 | File > Import > Import Config Bundle |
| `orcaslicer/deneb-um2plus-connect-<nozzle>.json` | OrcaSlicer 2.5 | File > Import > Import Configs |
| `orcaslicer/deneb-um2plus-connect-process.json` | OrcaSlicer 2.5 | Base for your own process preset |

There is one printer preset per nozzle: 0.25, 0.4, 0.6 and 0.8 mm. Each
uses the Deneb build volume of 223 x 220 x 205 mm with the four bed-clip
corners cut out, absolute extrusion, Marlin (legacy) output and 2.85 mm
filament. Set the filament diameter in your filament preset.

The start G-code sets absolute modes, resets the extruder and heats the
bed and nozzle with `M140`, `M104`, `M190` and `M109`. The end G-code
retracts 2 mm and switches the heaters and fan off. Deneb homes before
the file runs and lifts, homes and switches the motors off after it, so
the templates do none of that. Do not add `G28`, `G280`, `M84`, lights or
machine settings to them.

Keep these settings:

- plain-text G-code (PrusaSlicer: binary G-code off);
- firmware retraction off;
- no `M73` progress output and no machine limits in the G-code;
- color change and pause G-code empty: Deneb has no filament-change command;
- OrcaSlicer accelerations at 0, as in the base process. Any other value
  makes OrcaSlicer write `M204`, which stays in effect after the job.

The profiles leave thumbnails off. The touchscreen shows a preview from
`; thumbnail begin` PNG blocks, and the checker and Deneb skip those
comment lines, so you may turn on PNG thumbnails, for example
`116x116/PNG`. Export from the slicer's window: the command lines of
PrusaSlicer 2.9.2 and OrcaSlicer 2.5.4 wrote none. One printer showed
[previews from both slicers](../docs/evidence/SLICER_PREVIEW_MATERIAL_RAM_2026-12-18.md)
in a RAM boot. QOI thumbnails show **No preview**.

The start G-code also writes two header lines that state the job's
nozzle and material, as a Cura job does (owner decision, 2026-12-18). The
touchscreen review compares them with what is installed and warns about
a mismatch. The nozzle is the preset's. The material follows the
filament type of your filament preset:

| Filament type | Material on the printer |
| --- | --- |
| `PLA` | Generic PLA |
| `PETG` | Generic PETG |
| `ABS` | Generic ABS |
| `CPE` | Generic CPE |
| `PA`, `NYLON` | Generic Nylon |
| `PC` | Generic PC |
| `PP` | Generic PP |
| `TPU` | Generic TPU 95A |

The type must match exactly. With any other type, such as `ASA` or
`PLA+`, the review shows **Unknown** for the material and compares only
the nozzle.

The job names that one Generic material, and the review warns whenever
the printer's material is any other one. A `PLA` job therefore shows a
mismatch while the printer is set to Generic Tough PLA or to an imported
PLA of some brand, as a Cura job sliced for Generic PLA does. The
mismatch page still lets you continue.

Keep the two lines as written. Both slicers copy the
template to the end of each file, and the `{initial_extruder}`
placeholder stops Deneb from reading that copy. Deneb reads the first
128 KiB of a file for these lines, so very large thumbnails can hide
them. [Host runs](../docs/evidence/SLICER_MATERIAL_NOZZLE_2026-12-18.md)
read the values from files of both slicers, and one printer showed them
on the job review for comment-only copies of four files in a
[RAM boot](../docs/evidence/RAM_PREVIEW_ROUND1_2026-12-22.md#target--usb-folders-and-job-review).
No printer has printed such a job.

Check every exported file before you upload it:

```sh
cmake -S printsvc -B build/ci-printsvc -DBUILD_HOST_STUB=ON
cmake --build build/ci-printsvc --target deneb-slicer-preflight
build/ci-printsvc/deneb-slicer-preflight --absolute-profile job.gcode
```

The profiles are original Deneb files under MPL-2.0. They copy no
UltiMaker or slicer-vendor profile text.
