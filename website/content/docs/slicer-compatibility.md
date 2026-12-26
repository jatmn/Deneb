---
title: Slicer compatibility
kicker: "05 // Technical Reference"
subtitle: "Supported slicers, PrusaSlicer/OrcaSlicer development profiles, and UltiMaker 2+ Connect G-code safety boundaries."
badge: "Reconciled: 2026-12-25"
badgeType: info
audience: "Slicer & profile authors"
artifact: "ultimaker2_plus_connect"
weight: 140
---

This page is the user-facing slicer contract for Deneb. For controller-source evidence, see [MARLIN_COMMAND_PROTOCOL_AUDIT.md](https://github.com/jatmn/Deneb/blob/main/docs/evidence/MARLIN_COMMAND_PROTOCOL_AUDIT.md).

## Current support

<div class="deneb-compare deneb-compare-3" aria-label="Slicer support matrix">
  <div class="deneb-compare-card is-ok">
    <span class="deneb-compare-kicker">Reference happy path</span>
    <h3>Cura + Deneb plugin</h3>
    <p>Maps Deneb to Cura's maintained <code>ultimaker2_plus_connect</code> definition. Tested with Cura 5.13 on a printer. Cura 5.14.1 and failed uploads were tested with an emulated printer only.</p>
  </div>
  <div class="deneb-compare-card is-warn">
    <span class="deneb-compare-kicker">Development profiles</span>
    <h3>PrusaSlicer / OrcaSlicer</h3>
    <p>One job from each printed to the end with an emulated printer. No real printer has used the profiles yet. Not approved for release. SuperSlicer and generic profiles are unsupported.</p>
  </div>
  <div class="deneb-compare-card is-danger">
    <span class="deneb-compare-kicker">Unsupported &amp; unsafe</span>
    <h3>Direct USB / UART stream</h3>
    <p>Never connect a slicer directly to the motion controller serial line—always upload files through Deneb.</p>
  </div>
</div>

Developers can pre-check plain-text G-code offline with `deneb-slicer-preflight` ([offline checker docs](https://github.com/jatmn/Deneb/blob/main/docs/SLICER_COMPATIBILITY.md#offline-check-for-a-generated-file)). It reports rejected commands with line numbers (and with `--absolute-profile`, checks for explicit absolute modes and extrusion origin), though it cannot verify toolpath safety.

## PrusaSlicer and OrcaSlicer development profiles

<div class="deneb-callout deneb-callout-warn">
  <p class="deneb-callout-title">Untested on physical hardware</p>
  <p>Jobs made with these profiles printed only on an emulated printer, which shows the movements and temperatures but not the plastic. Use them only if you can supervise the first layer and stop the print immediately.</p>
</div>

### Importing the profiles

The [profiles in Git](https://github.com/jatmn/Deneb/tree/main/slicer-profiles) cover 0.25, 0.4, 0.6, and 0.8 mm nozzles:

- **PrusaSlicer 2.9:** import `prusaslicer/deneb-um2plus-connect.ini` via **File → Import → Import Config Bundle**.
- **OrcaSlicer 2.5:** import the matching `orcaslicer/deneb-um2plus-connect-<nozzle>.json` machine preset and `deneb-um2plus-connect-process.json` base process via **File → Import → Import Configs**.

### Profile settings and metadata

- **Machine & filament:** 223 × 220 × 205 mm build volume (bed-clip corners excluded), 2.85 mm filament, absolute extrusion, and plain-text Marlin (legacy) G-code.
- **Required toggles:** keep firmware retraction off, binary G-code off, color-change/pause G-code empty, and (in OrcaSlicer) accelerations at `0` so the slicer does not emit persistent `M204` commands.
- **Start/end ownership:** Deneb homes before the job starts. Afterward it turns the heaters off, retracts 6.5 mm while the nozzle moves 10 mm aside, lowers the plate, homes, moves the filament forward again, and disables the motors. A nozzle that is already below 190 °C keeps its filament and does not move aside. A hotter one only moves aside if Deneb knows its position, so not after a file shifted its X or Y origin with `G92` without homing that axis again. Start G-code heats bed and nozzle; end G-code retracts 2 mm and turns heaters/fan off.
- **Thumbnails, time, and material checks:** PNG comment thumbnails can be enabled in the printer preset; Deneb reads the normal-mode duration estimate near the end of the file; filament types (`PLA`, `PETG`, `ABS`, `CPE`, `PA`/`NYLON`, `PC`, `PP`, `TPU`) map to the matching Generic material for mismatch prompts (other types show **Unknown**).

## G-code admission checks and warnings

Before homing or heating, the full print service scans the whole file (close editors before starting; files are protected by a read lease or a RAM copy up to 2 MiB on storage without leases):

- **Always refused:** `G10`, `G11` (firmware retract), `M92` (steps/mm calibration—keep `G92 E0` instead), `M302` (cold extrusion override), Connect collisions `M290`, `M401`, `M405`–`M407`, parenthesized comments, and multiple G/M commands on one line.
- **Unreviewed commands (e.g. `G28`, `M73`, `M204`):** in default **Warn** mode, Deneb allows the print and shows an amber **G-code** warning on the touchscreen and [Web UI Status](/docs/web-ui/) naming the first flagged command and line. Switching **G-code warnings** to **Reject job** refuses these files before homing or heating.
- **Firmware retract:** keep firmware retraction off—`G10`/`G11` are rejected at admission, and large files may briefly show **Preparing** while checking (Stop cancels).

## Why generic Marlin profiles are unsafe

<div class="deneb-callout deneb-callout-danger">
  <p class="deneb-callout-title">Controller protocol hazard</p>
  <p>The UltiMaker 2+ Connect controller is <strong>not</strong> standard modern Marlin. It uses a framed sequence/CRC serial transport and private G-code/M-code meanings—generic Marlin templates can trigger unintended quick-stops or power-budget commands.</p>
</div>

| Code | Connect/Deneb meaning | Generic modern-Marlin risk |
| --- | --- | --- |
| `M401` | Quick-stop and stopped-position report | Modern Marlin uses it to deploy a probe |
| `M290` | Controller power budget | Modern Marlin uses it for babystepping |
| `M405`–`M407` | Connect flow-sensor control/readout | Modern Marlin uses them for filament-width sensing |
| `M142 w...` | Frame light (requires lowercase `w`) | Different LED syntax |
| `M12030` | Top-cap fan | Private Connect command |
| `M109` / `M190` | Host-rewritten heater waits | Connect controller has no native handlers |
| `G280` | Deneb/legacy prime marker | Not a controller G-code |
| `G10` / `G11` | Not implemented by Connect controller | Firmware-retract output is unsafe |

## Draft command boundary for profile authors

<div class="deneb-chip-panel">
  <p class="deneb-chip-panel-head">Current intended boundary (draft — not yet a final allowlist)</p>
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

- Use one command per line, semicolon comments only, and millimetres (`G21` is accepted as a no-op because millimetres are the controller's only unit).
- Copy physical geometry, nozzle, acceleration, and speed limits from Cura's `ultimaker2_plus_connect` definition rather than guessing.
- Do not add lighting, top-cap, homing, probing, or controller-config commands to start/end G-code; Deneb owns prepare, homing, modal startup, heater waits, pause/resume, abort, and finish cleanup.

## Conformance checklist for supported slicers

<div class="deneb-checklist">
  <p class="deneb-checklist-head">Required before marking a third-party slicer supported</p>
  <ul>
    <li><span class="deneb-checklist-num">01</span><span>Export and version the profile and reviewed start/end templates.</span></li>
    <li><span class="deneb-checklist-num">02</span><span>Test representative jobs covering layers, arcs, retracts, travel, cooling, heating, pauses, completion, and abort.</span></li>
    <li><span class="deneb-checklist-num">03</span><span>Classify every emitted command in job admission (pass-through, rewritten, Deneb-only, controller-private, unsupported, or unsafe).</span></li>
    <li><span class="deneb-checklist-num">04</span><span>Reject unknown or unsafe commands before any heat or motion.</span></li>
    <li><span class="deneb-checklist-num">05</span><span>Pass host conformance first, then supervised physical printer testing.</span></li>
    <li><span class="deneb-checklist-num">06</span><span>Publish the tested Deneb version, controller firmware, slicer version, and profile hash.</span></li>
  </ul>
</div>
