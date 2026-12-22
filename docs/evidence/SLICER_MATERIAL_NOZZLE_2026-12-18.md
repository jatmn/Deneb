# Material and nozzle in PrusaSlicer and OrcaSlicer jobs, 2026-12-18

**HOST.** Version 2 of the [slicer profiles](../../slicer-profiles/README.md)
makes each job state its nozzle and material in the two header lines a
Cura job carries. Deneb's review reader returned the expected values for
33 files sliced by PrusaSlicer 2.9.2 and OrcaSlicer 2.5.4. No printer was
used for this record. A
[later RAM boot](RAM_PREVIEW_ROUND1_2026-12-22.md#target--usb-folders-and-job-review)
showed the values on the touchscreen for comment-only copies of four of
the files.

The owner decided on 2026-12-18 that these jobs state their material and
nozzle as Cura jobs do
([issue 362](https://github.com/jatmn/Deneb/issues/362)). Until then the
review showed **Unknown / ?** for them
([RAM boot](SLICER_PREVIEW_MATERIAL_RAM_2026-12-18.md#target--usb-list-and-review)).

## What changed

The start G-code of every printer preset gained one comment and two
header lines, after its first two comment lines:

```text
; Deneb reads the nozzle and material from the next two lines. Keep them as written.
;EXTRUDER_TRAIN.{initial_extruder}.NOZZLE.DIAMETER:{nozzle_diameter[initial_extruder]}
;EXTRUDER_TRAIN.{initial_extruder}.MATERIAL.GUID:{if filament_type[initial_extruder]=~/PLA/}506c9f0d-…{elsif …}…{endif}
```

For the printer's one extruder the slicer writes, for example:

```text
;EXTRUDER_TRAIN.0.NOZZLE.DIAMETER:0.4
;EXTRUDER_TRAIN.0.MATERIAL.GUID:506c9f0d-e3aa-4bd4-b2d2-23e2425b1aa9
```

`deneb_print_job_file_metadata_fd()` in `common/print/print_job_file.c`
already read both keys, so no Deneb code changed. The start G-code
comment and the printer notes now say version 2. The end G-code is
unchanged.

The material comes from the filament type of the slicer's filament
preset. A slicer matches the whole type against each pattern:

| Filament type | Material in `common/print/print_profile.c` |
| --- | --- |
| `PLA` | Generic PLA |
| `PETG` | Generic PETG |
| `ABS` | Generic ABS |
| `CPE` | Generic CPE |
| `PA`, `NYLON` | Generic Nylon |
| `PC` | Generic PC |
| `PP` | Generic PP |
| `TPU` | Generic TPU 95A |

For any other type the material line has no value. The reader treats
that as no material, so the review shows **Unknown** and compares only
the nozzle. No filament type selects Generic Tough PLA or Generic CPE+.

Both slicers end a G-code file with their settings, which repeat the
start G-code template. The reader takes the first place a key appears
in each 4 KiB block of the first 128 KiB. With the key written out in
the template, a job of an unlisted type read the template text `{if` as
its material: the profile test's first mutation reproduces that. The
`{initial_extruder}` placeholder keeps the key out of the template text
and writes `0` in the job.

| File | SHA-256 |
| --- | --- |
| `slicer-profiles/prusaslicer/deneb-um2plus-connect.ini` | `18c62e074b7fcf1fcbb4148e11adf5dd505d995ecce26ceebc9f1f68f7c6cd9c` |
| `slicer-profiles/orcaslicer/deneb-um2plus-connect-0.25.json` | `519512efc93e3da572496bda65b0019cd21dbcffba1cab2784a5ae36b6ecef33` |
| `slicer-profiles/orcaslicer/deneb-um2plus-connect-0.4.json` | `2b733051c688839c55aac0d956a32fecdbfd27da9481d3ab22e6a84b77a923cf` |
| `slicer-profiles/orcaslicer/deneb-um2plus-connect-0.6.json` | `cf1bebeaa0101df7f326ad542717a96d32cfacf5d8b4d8ac462b5438a2037524` |
| `slicer-profiles/orcaslicer/deneb-um2plus-connect-0.8.json` | `17e8ad8c3fa297fa99abb5a45c1d2e8468514f7edc9aa4f8f8e57d1371399b66` |
| `slicer-profiles/orcaslicer/deneb-um2plus-connect-process.json` | `52c883aa80c7284afdf0d619863bd91fb8f560eab2cd32bac3e09b4ecc82c851`, unchanged |

## Runs with the real slicers

The slicers, the cube and the way they were run are those of the
[earlier host runs](SLICER_PROFILES_2026-12-14.md#host-runs-with-the-real-slicers).
Each run had no network access. PrusaSlicer got its filament type from
`--filament-type`, OrcaSlicer from a filament preset written for the
run. The 0.25 mm PrusaSlicer run used 0.12 mm layers.

Each file was then read with `deneb-slicer-preflight --absolute-profile`
and with `deneb-slicer-preview-test --review`, which calls
`deneb_print_job_review()` as the touchscreen does.

| Slicer | Nozzle preset | Filament types | Nozzle read | Material read |
| --- | --- | --- | --- | --- |
| PrusaSlicer | 0.4 | `PLA`, `PETG`, `ABS`, `CPE`, `PA`, `NYLON`, `PC`, `PP`, `TPU` | 0.4 | The material of the table above |
| PrusaSlicer | 0.4 | `ASA`, `PET`, `FLEX`, `PLA+` | 0.4 | None |
| PrusaSlicer | 0.25, 0.6, 0.8 | `PLA` | 0.25, 0.6, 0.8 | Generic PLA |
| OrcaSlicer | 0.4 | `PLA`, `PETG`, `ABS`, `CPE`, `PA`, `NYLON`, `PC`, `PP`, `TPU` | 0.4 | The material of the table above |
| OrcaSlicer | 0.4 | `ASA`, `PET`, `FLEX`, `PLA-CF` | 0.4 | None |
| OrcaSlicer | 0.25, 0.6, 0.8 | `PLA` | 0.25, 0.6, 0.8 | Generic PLA |
| OrcaSlicer | 0.8 | `ASA` | 0.8 | None |

All 33 files passed the preflight with no rejected line, and the reader
returned the expected value for each. Every file had the two header
lines once, on lines 16 and 17 from PrusaSlicer and 21 and 22 from
OrcaSlicer, and no other text with either key.

The settings at the end started inside the 128 KiB the reader scans in
the PrusaSlicer files for the 0.4, 0.6 and 0.8 mm nozzles, at bytes
55,865 to 82,532, and in the OrcaSlicer files for 0.6 and 0.8 mm, at
bytes 78,969 to 105,213. So the files of unlisted types from PrusaSlicer,
and the 0.8 mm `ASA` file from OrcaSlicer, show that the repeated
template is not read. In the other files the settings started later.

The generated files were not committed.

## Tests

```sh
cmake -S printsvc -B build/ci-printsvc -DBUILD_HOST_STUB=ON
cmake --build build/ci-printsvc --parallel
ctest --test-dir build/ci-printsvc --output-on-failure
```

All 26 print-service tests passed. `deneb-slicer-profile-tests` changed:

- It expands the three new expressions the way the slicers do and fails
  on any other expression or leftover placeholder.
- For each of the eight presets it renders a job for the nine listed
  filament types and for `ASA`, `PET`, `FLEX`, `PLA+`, `PLA-CF` and
  lower-case `pla`. Each job has 400 moves and ends with the templates
  as a slicer writes them, so the repeated template lies in a later
  block. The job must pass the preflight. `deneb_print_job_review()`
  must return the preset's nozzle and the expected material, or none,
  and `deneb_print_profile_material_label_from_guid()` must name that
  material.
- Presets are still compared with each other after rendering, with the
  nozzle line set to one value.
- Seven more mutated copies must each fail: the key written out in the
  template, a changed material identifier, the `NYLON` pattern removed,
  `ASA` added to the PLA pattern, a fixed nozzle value, the nozzle line
  removed and the `TPU` branch removed. Each failed at the check it was
  written for.

The test's timeout went from 20 to 120 seconds. It took 13 seconds on the
build host.

## Limits

- No printer was used. The review, the mismatch line and the mismatch
  page with these jobs need a RAM boot or the installed image.
- The print service records a file's material and nozzle for the job, as
  it does for a Cura job (`printsvc/src/pending_job_registration.c`).
  That path was read, not run with these files.
- The material follows the filament type only. A preset with the wrong
  type, or a material that shares a type with another, is not detected.
- The slicers' windows were not used. In the
  [thumbnail exports](SLICER_PREVIEW_MATERIAL_RAM_2026-12-18.md#host--slicer-exports)
  made from them with version 1, the start G-code began within the
  first 10 kB of each file. Thumbnails larger than about 128 KiB in
  total would push the two lines past what the reader scans.
- No print was made with either version of the profiles.
