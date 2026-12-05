# Deneb Print Service

`deneb-printsvc` is the native C replacement track for the stock
`/home/cygnus/marlindriver/print_service.py` service.

Current promotion state and target blockers are authoritative in
[PROJECT_STATUS.md](../docs/PROJECT_STATUS.md); qualifying print-service proof
is indexed in
[PRINTSVC_EVIDENCE_LEDGER.md](../docs/PRINTSVC_EVIDENCE_LEDGER.md).

## Compatibility Boundary

The first-stage native service preserves the stock client contract:

- Status PUB: `tcp://127.0.0.1:5555`
- Command REP: `tcp://127.0.0.1:5556`
- Status topic: `10001`
- Command framing: `COMMAND<json>`
- Commands: `GCODE`, `MACRO`, `JOB`, `ABORT`, `CANCEL_MANUAL`, `PAUSE`, and `RESUME`

Deneb touchscreen and web/API clients route to this native endpoint through
`common/print/print_backend_route.*`.

## Source Layout

The service is split by responsibility so the replacement does not become a
single stock-driver-shaped catch-all:

- IPC and framing: `ipc_zmq.*`, `ipc_frame.*`
- Command parsing and dispatch: `command.*`, `command_dispatch.*`,
  `service_command.*`, `command_audit.*`
- Replies and errors: `command_reply.*`, `error_map.*`,
  `motion_send_error.*`
- Service state: `service.*`, `service_context.*`, `status.*`,
  `runtime_diagnostics.*`
- Marlin transport: `serial_transport.*`, `motion_runtime.*`,
  `motion_sender.*`, `marlin_packet.*`, `crc.*`, `flow_control.*`
- Status parsing: `status_parser.*`
- Jobs and lifecycle: `job_control.*`, `job_streamer.*`, `job_lifecycle.*`,
  `print_control.*`
- Pause/resume and abort policy: `pause_resume.*`,
  `pause_resume_control.*`, `motion_policy.*`
- G-code and macros: `gcode_stream.*`, `gcode_rewrite.*`,
  `gcode_control.*`, `macro_registry.*`, `macro_runner.*`,
  `macro_control.*`
- Heater waits and firmware checks: `heater_wait.*`, `motion_firmware.*`,
  `motion_observer.*`
- Diagnostics: `diagnostics_log.*`, `command_audit.*`

Shared client policy lives under `common/print/`, including command formatting,
backend route selection, print-state rules, print actions, pending-job files,
job summaries, printer responses, motion/temperature planning, material
catalog/profile helpers, diagnostics export, frame light, language, and printer
identity.

## Intentional Behavior

- Startup fails closed if `/dev/ttyS1` cannot be opened. `--dry-run` is for
  host/lab debugging only and must not be used by packaged init scripts.
- Native firmware probing adds bounded `M115` diagnostics while keeping normal
  recurring polling on the stock-shaped `M105`/`M114` cadence.
- Pause waits for the controller to finish queued motion (`M400`) before
  requesting the `M114` position used for retract/park/cool and Resume.
  Periodic position requests wait until the Pause probe has completed.
- Resume uses the saved positive job nozzle target for the leading `M109`
  reheat. If a paused position-aware job has no positive saved nozzle target,
  resume fails closed instead of restoring motion cold.
- Job prepare homes once, centers the head, waits for heat, then enters the
  behavior-compatible startup/prime sequence. Deneb intentionally does not release Z
  during normal print prepare, so it does not perform the old second `G28 Z`
  before startup.
- Abort uses a clean-room, behavior-compatible cleanup sequence with relative wipe/retract,
  `G28 X Y`, `G28 Z`, heater/fan off, `M400`, and `M84`. It keeps status in
  `aborting` until cleanup drains, then clears active identity to idle.
- Completion keeps the job active until Deneb-authored finish cleanup and flow
  drain complete. Finish cleanup waits for motion, lowers the bed slightly,
  homes XY/Z, cools heaters/fan, waits again, releases motors, then clears
  active file/source/UUID/heater state.
- G-code streaming is bounded and line-oriented; jobs and macros are not loaded
  fully into memory.
- Deneb-owned macros are resolved from `/etc/deneb/marlindriver/gcode/` and
  fail closed if missing instead of falling back to stock macro files.

## Diagnostics Log

`deneb-printsvc` writes comparison-oriented diagnostics to
`/var/log/ultimaker/deneb-printsvc.log`, falling back to `/tmp` when needed.
Normal ACK, line-number, and `flow_last_response` churn is heartbeat-throttled
so logs do not grow rapidly during healthy serial traffic. Resend, reject,
error, state change, latency, and lifecycle information remains visible.

Each location retains up to 1 MiB, split between the current log and one
`deneb-printsvc.log.deneb-previous` generation. The daemon rotates full
generations and rechecks the active file periodically to follow external
rename or truncate operations.

Continue measuring diagnostics log size during active soaks.

## Host Build

```sh
cmake -S printsvc -B /tmp/deneb-printsvc-host -DBUILD_HOST_STUB=ON
cmake --build /tmp/deneb-printsvc-host
ctest --test-dir /tmp/deneb-printsvc-host --output-on-failure
```

When `sh` is available, CTest also runs shell selftests for the smoke verifier,
stability harness, CLI behavior, init handoff, release gate, native package
audit, and integration audit.

For host memory checks from WSL/Linux:

```sh
tools/deneb-printsvc-valgrind.sh
```

Run Valgrind Memcheck where practical before accepting native print-service
changes that touch streaming, parsers, lifecycle state, flow control, or shared
print-control helpers. Valgrind and sanitizer runs prove the host test surface
is clean. They do not replace target-side `/proc`, log, and hardware evidence.

### Motion controller readback

The host-stub build includes `deneb-motion-firmware-verify`. Run it as
`deneb-motion-firmware-verify 3<IMAGE.hex` with a connected local stream socket
on standard input, already speaking STK500v2. The caller opens the Intel HEX
image on file descriptor 3. The CTest peer exercises the verifier over a
socket pair with synthetic firmware. Run it with
`ctest --test-dir /tmp/deneb-printsvc-host -R deneb-motion-firmware-verify-tests`.

The verifier requires a nonempty Intel HEX image ending in one EOF record. It
accepts data (00), EOF (01), extended segment address (02), and extended linear
address (04) records. It rejects invalid lengths or checksums, overlapping data,
and records that wrap around their 16-bit offset window. Allowed application byte
addresses run from `0x00000` to `0x3dfff`, reserving the maximum 8 KiB boot area.
Readback uses whole words within populated 256-byte pages. It compares only
bytes supplied by the image, including explicit `0xff` bytes. A success therefore
attests to the listed application bytes and the expected ATmega2560 signature.

After validating the complete image, the verifier sends signature reads, flash
address selections, and flash reads. It reports identity mismatch, incomplete
or invalid replies, timeout, disconnect, and byte mismatch as failures. It
opens no serial device or GPIO and sends no programming-mode, write, or erase
commands. The normal service's local image digest and cached programming receipt
are separate from fresh readback.

The [Connect Marlin board definition](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/pins.h#L8-L10)
specifies the ATmega2560. The [Microchip datasheet](https://ww1.microchip.com/downloads/en/devicedoc/atmega640-1280-1281-2560-2561-datasheet-ds40002211a.pdf)
defines its signature and boot size, and [AVR068](https://ww1.microchip.com/downloads/en/Appnotes/doc2591.pdf)
defines the STK500v2 framing and commands.

Before replacing the deployed programmer, supervised target acceptance must
confirm the stock loader's identity and readback, including the high flash
addresses. It must establish safe serial and reset ownership, validate failure
and interruption recovery using a known-good restorable image, and prove
application and bootloader restoration. See the
[platform roadmap](../docs/PLATFORM_MODERNIZATION_ROADMAP.md#phase-1---finish-runtime-de-pythonization-on-the-legacy-base).

## Release Package Gate

The full release build cross-compiles and packages `deneb-printsvc`:

```powershell
powershell -ExecutionPolicy Bypass -File tools/build-update-release.ps1
```

Package and installer gates require:

- `deneb-printsvc` and `deneb-printsvc.init`
- Smoke, verify, compare, stability, active-soak, stock-baseline, CLI, init,
  release-gate, native-audit, and integration-audit tools
- Deneb-owned macro defaults
- Manifest fields for channel and native print-service evidence boundary
- Declared notices, including the TLSF notice
- No packaged Python driver artifacts such as `*.py`, `*python*`, or
  `print_service.py`

Native print-service packages default to `experimental`. `nightly` or `stable`
builds must provide verified stock/native summaries and pass
`deneb-printsvc-smoke-compare --require-reduction`.

## Device Smoke Harness

Release packages install `/usr/bin/deneb-printsvc-smoke` for target evidence.
Observe-only mode records route, status, process, resource, and readiness
snapshots. Physical phases fail closed unless `--physical-ok` or
`DENEB_PRINTSVC_SMOKE_PHYSICAL_OK=1` is set.

Common examples:

```sh
deneb-printsvc-smoke --native --boot-sync --client-proof --firmware-proof
deneb-printsvc-smoke --physical-ok --native --heat
deneb-printsvc-smoke --physical-ok --native --job /home/3D/test.gcode --pause-resume
deneb-printsvc-smoke --physical-ok --native --cura-job /tmp/deneb-representative-xyz.gcode --prehome-action home
deneb-printsvc-smoke --physical-ok --native --complete-job /tmp/deneb-complete-z.gcode
deneb-printsvc-stock-baseline --allow-stock-switch --summary /tmp/stock-printsvc.summary -- --boot-sync --firmware-proof
```

Fixture helpers:

- `--make-complete-fixture PATH [CYCLES]` creates bounded Z completion input.
- `--make-active-fixture PATH [CYCLES]` creates bounded active-print input.
- `--make-preheat-abort-fixture PATH` creates low-temperature preheat-abort
  input.
- `--make-representative-fixture PATH [CYCLES]` creates bounded Cura-style XYZ
  input with no heat, extrusion, dwell, or internal homing.

Representative XYZ fixtures require `--prehome-action home`; Z-only fixtures
use guarded `z_home` where appropriate. Every physical phase records a safety
plan naming axes, required homing, expected travel/range, and stop conditions.
These records are evidence metadata, not a replacement for supervised hardware
observation.

## Verification Commands

```sh
deneb-printsvc-smoke-verify /tmp/deneb-printsvc-smoke.summary
deneb-printsvc-smoke-verify --stock --resources /tmp/stock-printsvc.summary
deneb-printsvc-smoke-verify --native --idle --boot-sync --client-proof --firmware-proof /tmp/native-observe.summary
deneb-printsvc-smoke-verify --native --idle --job --pause-resume --cura-job --preheat-abort --active-abort --complete-job --resources /tmp/native-full.summary
deneb-printsvc-smoke-compare --require-reduction /tmp/stock-printsvc.summary /tmp/native-full.summary
deneb-active-physical-soak-runner --duration 7200 --fixture /tmp/deneb-active-physical-soak-xyz.gcode
```

The update installer runs the smoke, CLI, init and package-audit checks from its
extracted package. To rerun them during lab work, extract the same verified
`.deneb` into a scratch directory and keep the extracted files together. Run
the following commands from that directory on the printer:

```sh
sh ./deneb-printsvc-smoke-selftest
sh ./deneb-printsvc-cli-selftest /usr/bin/deneb-printsvc
DENEB_PRINTSVC_INIT=/etc/init.d/deneb-printsvc DENEB_INSTALLER=./update.sh \
    DENEB_PRINTSERVER_INIT=/etc/init.d/printserver sh ./deneb-printsvc-init-selftest
sh ./deneb-printsvc-native-audit --package-dir .
sh ./deneb-printsvc-native-audit-selftest
sh ./deneb-printsvc-integration-audit --package-dir .
```

Run the release-gate and integration-audit fixtures on the build host from the
same source checkout using `sh tools/deneb-printsvc-release-gate-selftest.sh`
and `sh tools/deneb-printsvc-integration-audit-selftest.sh`.

An upgrade removes a previous validation script from `/usr/bin` only if its
contents, ownership and permissions match the known Deneb copy. Older or
locally changed files can remain. Compare a remaining file to the corresponding
script from the old package before removing it manually.

## Acceptance And Status

The commands above generate evidence; they do not promote the service by
themselves. In particular:

- static audits and host tests do not prove live MIPS or physical behavior;
- generated, Cura, Web, LCD, Digital Factory, and arbitrary-slicer workflows
  remain separate evidence classes;
- accepted completion and abort summaries must settle to `idle` with
  `native_active:false`, `native_stop_allowed:false`, and no verifier debt;
- long-soak acceptance requires active heat/motion/job cycles.

Use the evidence ledger for print-service gates and the project dashboard for
