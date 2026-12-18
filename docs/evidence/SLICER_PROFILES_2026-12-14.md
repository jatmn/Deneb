
The slicer runs below used these settings. Since then only the printer
notes text has changed, to say that Deneb lifts and homes after the file.
# PrusaSlicer and OrcaSlicer profiles, command report

2026-12-14 · Phase 6 Part B · **SOURCE + HOST**. No printer was contacted.
No job was printed, heated or moved. Printing with the
[profiles](../../slicer-profiles/README.md) remains a **TARGET** gate.

## Command boundary from source

The print service, at this change:

| Input | Service behavior | Source |
| --- | --- | --- |
| `G10`, `G11`, `M302` | Refused before homing or heating; the report names the opcode | `deneb_gcode_line_allowed` in `printsvc/src/gcode_rewrite.c` |
| Two G or M opcodes on a line, parentheses, a bad `N` number, CR without LF, NUL, an overlong command | Refused as malformed | same, and `line_char` in `printsvc/src/gcode_stream.c` |
| A file with no executable command | Refused | `deneb_gcode_stream_check` |
| `M109 S`, `M190 S` | Rewritten to `M104 S` or `M140 S` plus a host wait | `rewrite_wait_command` |
| `M117` | Dropped | `deneb_gcode_rewrite_special` |
| `G280`, `G280 S` | Expanded to Deneb's prime, or `G92 E-16.5` for a nonzero `S` | `rewrite_prime_command` |
| Anything else | Sent unchanged | `deneb_gcode_stream_next` |

The carried controller's command set is the
[Connect v1 inventory](../../printsvc/tests/connect-v1/commands.tsv), taken
from the published source at `acb22046c69a`. One further point was read
from that source's
[`Marlin_main.cpp`](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/Marlin_main.cpp)
for this change. The G switch from line 607 and the M switch from line
780 have no default case. A G or M number without a handler, such as
`G21`, `M73`, `M486` or `M600`, does nothing, and line 1497 still sends
the normal acknowledgement. Only a line with no `G`, `M` or `T` letter
gets the unknown-command echo at line 1491. `code_seen` at line 270 finds
the first matching letter anywhere in the line, which is one more reason
to keep one command per line. Lines 1519–1521 stop the controller with a
position error for a target outside its limits. Whether the carried
binary matches this source is still unproven.

## Shared command table

`printsvc/src/gcode_report.c` now holds the command table that
`deneb-slicer-preflight` used privately. The offline checker and job
admission both use it, so their warnings cannot drift apart. The table
does not list what admission refuses: a lookup first asks
`deneb_gcode_line_allowed`, and an opcode it refuses, such as `G10`,
`G11` or `M302`, is reported as `refused at admission`. The offline
checker keeps its earlier rules. It accepts one new command, `G21`, and
names the opcode of a rejected line, for example
`line 1: unsupported M73 (outside the reviewed subset)`. The printed
opcode is a letter and at most five digits; anything else prints as
`command`.

Admission keeps refusing only what it refused before. A refusal now names
the opcode when the opcode alone is refused:
`unsupported G-code G11 on line 3`. Commands that admission sends but the
reviewed set does not cover are counted, and the first is named in one
system-log line, for example
`deneb-printsvc: job file warning: G28 on line 3: homing belongs to Deneb; 3 lines outside the reviewed command set`.
The job is accepted. The reviewed commands, `G21`, `M117`, `T0` and
`G280` are not counted, so a Cura job with its prime marker and tool
select stays quiet. Whether to refuse, and whether to show the warning on
the touchscreen and in the Web UI, is recorded as an open owner decision.

On the host, checking a 151,300-line, 3.9 MB PrusaSlicer file took about
30 ms without the report and 33 ms with it (`-O2`, x86-64, three runs).
The table's object file is 2,372 bytes of text and 1,768 bytes of data in
the x86-64 Debug build. `G0` and `G1`, most lines of a job, are the first
two entries.

## Profiles

| File | SHA-256 |
| --- | --- |
| `slicer-profiles/prusaslicer/deneb-um2plus-connect.ini` | `afa842b718a9a88cbcbf8fb1697e50d3fd112221478e8b92b2b51f99286844e0` |
| `slicer-profiles/orcaslicer/deneb-um2plus-connect-0.25.json` | `4322294de5071ccbbcbfdb8b19486722d9a55705bb1eaf5410f9eb8daa44793c` |
| `slicer-profiles/orcaslicer/deneb-um2plus-connect-0.4.json` | `53ee43f1f2a5c115fb6da264c9b8624305abe075133d133c3295db79582eb8e9` |
| `slicer-profiles/orcaslicer/deneb-um2plus-connect-0.6.json` | `d5c671b63c1eca68d371a6478339fae4709133ecc101fa916e7f50b07ddcd21b` |
| `slicer-profiles/orcaslicer/deneb-um2plus-connect-0.8.json` | `5f8c0beacc1ec574841c7d012be970f18960a2e88143976b878fff3e4f97714b` |
| `slicer-profiles/orcaslicer/deneb-um2plus-connect-process.json` | `52c883aa80c7284afdf0d619863bd91fb8f560eab2cd32bac3e09b4ecc82c851` |

These are the files of version 1.
[Version 2](SLICER_MATERIAL_NOZZLE_2026-12-18.md) adds the nozzle and
material lines to the start G-code.

Values and where they come from:

| Value | Source |
| --- | --- |
| Build volume 223 x 220 x 205 mm | `DENEB_BUILD_VOLUME_*` in `common/print/print_job_file.h` |
| Nozzles 0.25, 0.4, 0.6 and 0.8 mm | The nozzle choices in `common/print/print_profile.c` |
| Maximum X and Y speed 300 mm/s, for time estimates only | `DENEB_GCODE_MAX_MOVE_SPEED_MM_S` in `common/print/gcode_command.h` |
| Retraction 6.5 mm | `DENEB_REWRITE_RETRACT_DISTANCE` in `printsvc/src/gcode_rewrite.c` |
| Retraction speed 45 mm/s | The `retraction_speed` value of Cura's public `ultimaker2_plus_connect` definition (5.9) |
| Bed-clip corners cut out: X 0–29 and 213–223 mm, within 7 mm of the front and back edges | The four disallowed areas of the same Cura definition, converted to printer coordinates and rounded outward |
| Filament 2.85 mm (in the README; a filament setting) | The `material_diameter` default Cura's UltiMaker 2 definitions inherit |

The start and end G-code were written for Deneb and use only reviewed
commands. The order of host and file commands is in
[slicer compatibility](../SLICER_COMPATIBILITY.md#third-party-printer-profiles).
The profiles are MPL-2.0 Deneb files, covered by the `REUSE.toml`
default, with an SPDX header in the INI file. Only setting names and
placeholders are shared with the slicers, as their file formats require.
No UltiMaker or slicer-vendor profile text was copied. Neither slicer is
a dependency of the repository or the image.

## Host runs with the real slicers

Each slicer was run from its own scratch directory, outside the
repository:

- PrusaSlicer 2.9.2, from the Debian `prusa-slicer_2.9.2+dfsg-1` package
  and its missing libraries, unpacked without installing and run as
  `prusa-slicer --export-gcode`. The CLI loads one flat configuration, so
  each printer section was cut out of the bundle unchanged.
- OrcaSlicer 2.5.4, from the release AppImage
  (`OrcaSlicer_Linux_AppImage_Ubuntu2404_V2.5.4.AppImage`), unpacked and
  run as `orca-slicer --slice 0` with each machine preset and the base
  process.

The model was a 20 x 20 x 10 mm cube centred on the bed. Filament was
2.85 mm at 210 °C and a 60 °C bed. Every key in the printer presets
appeared in the configuration the slicer wrote into its G-code, so
neither slicer ignored a setting. Every coordinate stayed inside
X 95–128 mm, Y 93–127 mm and Z 0–10 mm.

| Slicer | Nozzle | Print settings | Commands in the file | `deneb-slicer-preflight --absolute-profile` |
| --- | --- | --- | --- | --- |
| PrusaSlicer | 0.25 | 0.12 mm layers, arcs off and on | G1, G2/G3 with arcs, G21, G90, G92, M82, M104, M106, M107, M109, M140, M190 | Pass, 0 rejected |
| PrusaSlicer | 0.4, 0.6, 0.8 | Defaults, arcs off and on | as above | Pass, 0 rejected |
| OrcaSlicer | 0.25, 0.4, 0.6, 0.8 | Base process | G1, G21, G90, G92, M82, M104, M106, M107, M109, M140, M190 | Pass, 0 rejected |

The twelve saved outputs, eight PrusaSlicer and four OrcaSlicer, were
checked again after refusals moved to `deneb_gcode_line_allowed`, and
once more after the refused-opcode naming changed, on a checker built
from the sources below. All twelve pass with 0 rejected lines. A commit
ID changes when the branch is rebased, so the build is named by the Git
blob IDs of its sources, which `git hash-object` reproduces from any
checkout:
`printsvc/tools/slicer_preflight.c` `6f564a814be1`,
`printsvc/src/gcode_report.c` `83e06a00c468`,
`printsvc/src/gcode_report.h` `39dd5de02105` and
`printsvc/src/gcode_rewrite.c` `e72aa62a0391`.

Two results drove changes. Before `G21` was accepted, every PrusaSlicer
and OrcaSlicer file failed on its one `G21` line. With OrcaSlicer's
default process the 0.4 mm file also had 413 `M204` lines, from its
nonzero accelerations. The base process sets them to 0; that file then
had no `M204`. With PrusaSlicer's default print settings the 0.25 mm
nozzle refused to slice because the 0.35 mm first layer is thicker than
the nozzle; that is a print setting, not a printer-profile value.

The generated files were not committed. They are slicer output for one
test model and repeat the profile values.

## Tests

```sh
cmake -S printsvc -B build/ci-printsvc -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-printsvc --parallel
ctest --test-dir build/ci-printsvc --output-on-failure
```

All 25 print-service tests passed. The new and changed ones:

- `deneb-slicer-profile-tests` runs `printsvc/tests/test_slicer_profiles.sh`.
  It checks every printer preset's nozzle, bed shape, height, output
  flavor and the settings above. It renders the start and end G-code at
  60/210, 0/0 and 110/260 °C and runs each through the checker. It
  also checks an assembled job with the slicer preamble under
  `--absolute-profile` and that both slicers carry the same templates.
  The test then runs itself on twelve mutated copies, and each must
  fail: a wrong nozzle, bed point or height, `M73` progress on, `G28` in
  a start template, a layer template, a missing nozzle section, firmware
  retraction on, a missing OrcaSlicer `version`, `G10` in a start
  template, `M84` in an end template and a nonzero OrcaSlicer
  acceleration.
- `deneb-slicer-preflight-tests` checks that `M73`, `M486`, `M600`, `G20`,
  `M84`, `M204` and `T0` are each named with their line, that an
  overlong opcode is not printed and that `G21` passes.
- `deneb-printsvc-cli-selftest` admits a job containing `G28`, `M401`,
  `G21`, `T0` and `M73`, at line 3 onwards and after 32 KiB of padding.
  Both runs accept the job and log the warning for `G28` with a count of
  three. A reviewed job logs no warning. A late `G11` is refused with
  its name.
- `deneb-reviewed-job-tests` and `deneb-storage-tests` check the named
  refusals and that a second opcode, a parenthesis, a bad line number or
  a refused rewrite stays `unsupported or malformed`, also beside a
  refused `G10` or `G11`.

## Limits

- Previews: the profiles leave thumbnails off. With `thumbnails =
  116x116/PNG` set, the PrusaSlicer 2.9.2 command line still wrote no
  `; thumbnail begin` block, so slicer-made previews for the touchscreen
  are untested. The profile test puts a thumbnail block before the start
  G-code and the checker skips it. A [later record](SLICER_PREVIEW_MATERIAL_RAM_2026-12-18.md)
  covers previews exported from both slicers' windows.
- No print, heat or motion. The bed-clip cut-outs, the retraction and the
  combined start sequence need a supervised print.
- The slicers' GUI import was not run. The CLIs loaded the same files.
  The import code was read instead. PrusaSlicer 2.9.2 reads a bundle with
  the same INI parser its CLI used here, and imports each `[printer:...]`
  section as a user preset. OrcaSlicer 2.5.4 `import_json_presets` skips
  a JSON preset without a parseable `version` and needs
  `printer_settings_id` or `print_settings_id`; every preset has them.
- Admission writes its warning only to the system log.
- The checker cannot judge tool paths, temperatures for a material or
  first-layer adhesion.
