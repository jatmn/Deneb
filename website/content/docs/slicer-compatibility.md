---
title: Slicer compatibility
kicker: "05 // Technical Reference"
subtitle: "User-facing slicer support matrix, UltiMaker 2+ Connect controller protocol hazards, and G-code safety boundaries."
badge: "Reconciled: 2026-12-14"
badgeType: info
audience: "Slicer & profile authors"
artifact: "ultimaker2_plus_connect"
weight: 140
---

This is the user-facing slicer contract for Deneb. The detailed controller-source
evidence is in
[MARLIN_COMMAND_PROTOCOL_AUDIT.md](https://github.com/jatmn/Deneb/blob/main/docs/evidence/MARLIN_COMMAND_PROTOCOL_AUDIT.md).

## Current support
Developers can check a completed plain-text job with the offline
[command checker](https://github.com/jatmn/Deneb/blob/main/docs/SLICER_COMPATIBILITY.md#offline-check-for-a-generated-file).
It names each rejected command with its line number and reason. The optional
`--absolute-profile` check also looks for explicit absolute modes and
an extrusion origin in a candidate export. It cannot certify a profile,
verify that a move is safe, or prevent the printer from accepting an unchecked job.

<div class="deneb-compare deneb-compare-3" aria-label="Slicer support matrix">
  <div class="deneb-compare-card is-ok">
    <span class="deneb-compare-kicker">Target-proven happy path</span>
    <h3>Cura 5.13 + Deneb plugin</h3>
    <p>Maps Deneb to Cura's maintained <code>ultimaker2_plus_connect</code> definition. Broader failure modes still remain open.</p>
  </div>
  <div class="deneb-compare-card is-warn">
    <span class="deneb-compare-kicker">Development profiles</span>
    <h3>PrusaSlicer / Orca</h3>
    <p>Deneb printer profiles pass host checks. No print has been made with them yet, so they are not released. SuperSlicer and generic profiles have none.</p>
  </div>
  <div class="deneb-compare-card is-danger">
    <span class="deneb-compare-kicker">Unsupported &amp; unsafe</span>
    <h3>Direct USB / UART stream</h3>
    <p>Never connect a slicer directly to the motion controller serial line—always upload files through Deneb.</p>
  </div>
</div>

The Cura plugin maps Deneb to Cura's maintained
`ultimaker2_plus_connect` definition. That is the current reference for machine
geometry, nozzle variants, material profiles, and generated print metadata.

## Deneb printer profiles for PrusaSlicer and OrcaSlicer

<div class="deneb-callout deneb-callout-warn">
  <p class="deneb-callout-title">Development profiles</p>
  <p>These profiles pass host checks, and jobs sliced with them pass the command checker. No one has printed with them yet. Use them only if you can watch the first layer and stop the print.</p>
</div>

The [profiles](https://github.com/jatmn/Deneb/tree/main/slicer-profiles)
cover the 0.25, 0.4, 0.6 and 0.8 mm nozzles:

- PrusaSlicer 2.9: `prusaslicer/deneb-um2plus-connect.ini`, imported
  with **File > Import > Import Config Bundle**.
- OrcaSlicer 2.5: one `orcaslicer/deneb-um2plus-connect-<nozzle>.json`
  machine preset per nozzle, imported with **File > Import > Import
  Configs**, and `deneb-um2plus-connect-process.json` as the base for
  your process preset.

They use a 223 × 220 × 205 mm build volume with the four bed-clip
corners cut out, absolute extrusion and plain-text Marlin (legacy) G-code.
Set 2.85 mm in your filament preset. Deneb homes the printer before the
file runs. The start G-code then heats the bed and nozzle and waits for
both. The end G-code retracts 2 mm and turns the heaters and fan off.
Deneb then lifts the nozzle, homes and turns the motors off.

Keep firmware retraction off, binary G-code off, and color-change and
pause G-code empty. In OrcaSlicer keep every acceleration at 0, as in the
base process: other values write `M204`, which stays in effect after
the job. Check each exported file with
`deneb-slicer-preflight --absolute-profile job.gcode` before you upload
it. The checker names each command it rejects, with its line.

The profiles leave thumbnails off, so the touchscreen shows **No preview**
for these jobs. You can turn on PNG thumbnails in the printer preset: the
checker and Deneb skip those comment lines. One printer showed previews
made that way in a RAM test.

For time remaining, Deneb uses the **normal mode** estimate that both
slicers write near the end of the G-code. The countdown starts at the
first layer. If there is no time in the header and the estimate is
missing from the last 32 KiB, the duration stays unknown.

Each job states its nozzle and material, as a Cura job does, so the
touchscreen review can warn when they differ from what is installed. The
material follows the filament type of your filament preset: `PLA`,
`PETG`, `ABS`, `CPE`, `PA` or `NYLON`, `PC`, `PP` and `TPU` select the
Generic material of that kind. With any other type the review shows
**Unknown** for the material.

The match is by filament type alone, and the job names that one Generic
material. The review warns whenever the printer is set to any other
material. A `PLA` job shows a mismatch while the printer is set to
Generic Tough PLA or to an imported PLA of some brand, as a Cura job
sliced for Generic PLA does. You can still continue from the mismatch
page.

Computer tests read these values from files of both slicers. No printer
has shown them yet.

Before homing or heating for a print, Deneb refuses files containing
`G10`, `G11`, `M92`, `M302` or the conflicting commands `M290`, `M401`, `M405`,
`M406` and `M407`. It reports the command and line number. For malformed
commands it may give only the line number. Check the slicer's start and
end G-code and profile settings, then export the job again.

Remove `M92` from the slicer profile. It changes how far an axis or the
feeder moves, even in later prints. Keep `G92 E0` in the supplied profiles.
It resets the extrusion coordinate without changing the calibration.

If the printer is configured to reject warnings, Deneb also refuses
files with commands outside the checked set, such as `G28`, `M73` or
`M204`, before homing or heating. It checks this policy for each new
file. Changing the warning setting never enables calibration commands.

After a warning refusal, **Status** keeps the command and line number
visible. Correct the file and upload it again, or choose another file
on the touchscreen or Web dashboard. You can retry when the printer
is idle, the plate is clear and there is no printer fault.

In the default **Warn** mode Deneb sends those other commands and
writes the first one and its line to the printer's system
log. In the installed build, tap the amber **G-code** button on the
touchscreen's **Status** page for the report during an active job. The
[Web dashboard](/docs/web-ui/) also shows it under **Status**. The job
has already been accepted. The warning does not pause it. Check the file
and your slicer settings before printing it again. A full status message
can leave out the warning, so keep using the offline checker.

## Why generic Marlin profiles are unsafe

<div class="deneb-callout deneb-callout-danger">
  <p class="deneb-callout-title">Controller protocol hazard</p>
  <p>The UltiMaker 2+ Connect controller is <strong>not</strong> standard modern Marlin. It uses a framed sequence/CRC serial transport and private G-code/M-code meanings—generic Marlin start/end templates can trigger unintended quick-stops or power-budget commands.</p>
</div>

| Code | Connect/Deneb meaning | Generic modern-Marlin risk |
| --- | --- | --- |
| `M401` | Quick-stop and stopped-position report | Modern Marlin uses it to deploy a probe |
| `M290` | Controller power budget | Modern Marlin uses it for babystepping |
| `M405`–`M407` | Connect flow-sensor control/readout | Modern Marlin uses them for filament-width sensing |
| `M142 w...` | Frame light | Connect requires lowercase `w` |
| `M12030` | Top-cap fan | Private Connect command |
| `M109`/`M190` | Deneb accepts and host-rewrites heater waits | Connect controller has no native handlers |
| `G280` | Deneb/legacy prime marker | Not a controller G-code |
| `G10`/`G11` | Not implemented by public Connect source | Firmware-retract output is unsafe to assume |

These differences matter both before and after the modern Marlin port. Profiles
must be versioned against the Deneb host and controller protocol versions.

## Draft configuration for unsupported slicers

<div class="deneb-chip-panel">
  <p class="deneb-chip-panel-head">Intended Deneb boundary (draft — not yet a final allowlist)</p>
  <div class="deneb-chip-group">
    <span class="deneb-chip deneb-chip-ok">M104</span>
    <span class="deneb-chip deneb-chip-ok">M140</span>
    <span class="deneb-chip deneb-chip-ok">M109</span>
    <span class="deneb-chip deneb-chip-ok">M190</span>
    <span class="deneb-chip deneb-chip-ok">M106</span>
    <span class="deneb-chip deneb-chip-ok">M107</span>
    <span class="deneb-chip deneb-chip-ok">M82</span>
    <span class="deneb-chip deneb-chip-ok">M83</span>
    <span class="deneb-chip deneb-chip-ok">M400</span>
    <span class="deneb-chip deneb-chip-ok">G0 / G1</span>
    <span class="deneb-chip deneb-chip-ok">G2 / G3</span>
    <span class="deneb-chip deneb-chip-ok">G21</span>
    <span class="deneb-chip deneb-chip-ok">G90</span>
    <span class="deneb-chip deneb-chip-ok">G91</span>
    <span class="deneb-chip deneb-chip-ok">G92</span>
  </div>
</div>

`G21` is accepted because the published Connect source has no handler for
it: a controller built from that source acknowledges it and changes nothing,
and millimetres are its only unit. Whether the controller in your printer
matches that source is not yet proven on a printer.

<div class="deneb-chip-panel">
  <p class="deneb-chip-panel-head">Do not emit from generic printer profiles</p>
  <div class="deneb-chip-group">
    <span class="deneb-chip deneb-chip-danger">M92</span>
    <span class="deneb-chip deneb-chip-danger">M290</span>
    <span class="deneb-chip deneb-chip-danger">M302</span>
    <span class="deneb-chip deneb-chip-danger">M401</span>
    <span class="deneb-chip deneb-chip-danger">M405</span>
    <span class="deneb-chip deneb-chip-danger">M406</span>
    <span class="deneb-chip deneb-chip-danger">M407</span>
    <span class="deneb-chip deneb-chip-danger">M998</span>
    <span class="deneb-chip deneb-chip-danger">M12000+</span>
    <span class="deneb-chip deneb-chip-danger">G10 / G11</span>
  </div>
</div>

Use one command per line and start comments with a semicolon. The development
job reader rejects parenthesized comments, multiple G or M commands on a
line, and `M302` overrides of the minimum extrusion temperature. The full
service checks the whole file before job homing or heating. Finish copying
the file and close any editor before starting. Deneb normally protects
the file with a read lease during preparation. If another program breaks
that lease, Deneb stops the job and reports a storage error. Close the
program and review the file again before retrying.

On storage that lacks read leases, Deneb can use a protected copy in RAM
for jobs up to 2 MiB. Changes to the original after acceptance do not
change that print. Larger jobs need storage with lease support. Deneb
also checks the file as it prints. Earlier commands may already have
run when it detects a later change.

These guidelines are for profile development only. No third-party profile
is approved for release, including the Deneb profiles above.

1. Start from the slicer's UltiMaker 2+ Connect definition when one exists.
   Otherwise copy physical geometry, nozzle, material, acceleration, and speed
   limits from the matching Cura definition; do not guess them.
2. Select file-based Marlin G-code output, but upload the completed file through
   Deneb. Never connect the slicer directly to the controller UART.
3. Use slicer-generated extrusion moves rather than firmware retract `G10`/`G11`.
4. `M104`, `M140`, `M109`, `M190`, `M106`, `M107`, `M82`, `M83`, `M400`, `G0`/`G1`, `G2`/`G3`, `G21`,
   `G90`, `G91`, and `G92` are within the current intended Deneb boundary. This is not yet
   a complete allowlist or third-party-profile proof.
5. Do not emit `M92`, `M290`, `M401`, `M405`, `M406`, `M407`, `M998`, or `M12000`-series commands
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

<div class="deneb-checklist">
  <p class="deneb-checklist-head">Conformance checklist for third-party slicers</p>
  <ul>
    <li><span class="deneb-checklist-num">01</span><span>Export and version the actual profile and reviewed start/end templates.</span></li>
    <li><span class="deneb-checklist-num">02</span><span>Generate representative jobs covering layers, arcs, retracts, travel, support, cooling, heating, pauses, completion, and abort.</span></li>
    <li><span class="deneb-checklist-num">03</span><span>Extend the offline checker to job admission, classifying every command as pass-through, rewritten, Deneb-only, controller-private, unsupported, or unsafe/conflicting.</span></li>
    <li><span class="deneb-checklist-num">04</span><span>Reject unknown or unsafe commands before any heat or motion.</span></li>
    <li><span class="deneb-checklist-num">05</span><span>Run host conformance first, then target testing under the physical-machine safety contract.</span></li>
    <li><span class="deneb-checklist-num">06</span><span>Publish the Deneb version, controller-firmware version, slicer version, and profile hash used for each accepted profile.</span></li>
  </ul>
</div>

## Firmware retract and print preparation

<div class="deneb-callout deneb-callout-warn">
  <p class="deneb-callout-title">Keep firmware retraction off</p>
  <p>The full print service under development checks the file before job homing or heating. It rejects <code>G10</code> and <code>G11</code> and omits them from its own sequences. A large job can appear as Preparing while Deneb checks the remaining lines. Stop cancels the check.</p>
  <p>If storage stops responding, Stop cancels the job. You may need to wait for the last read to finish before starting another job or using card maintenance.</p>
  <p>Host tests cover this check. Priming and first-layer behavior still need printer testing. The check cannot establish that a tool path or temperature is safe.</p>
</div>
