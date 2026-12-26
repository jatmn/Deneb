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
- On each installed service start, the bundled firmware file and local
  receipt must both match the verifier's pinned SHA-256. A missing file,
  symlink, FIFO or mismatched digest blocks startup of the controller link.
  The service keeps the serial port closed, publishes `controller_unverified` with missing temperatures
  and rejects every command until restart. A fresh installation has no
  receipt until the installed image's
  [first-boot controller check](../image/README.md#first-boot-controller-check)
  has read the controller back. The service's own check cannot verify
  the physical controller.
- A new process owns no work. It first turns both heaters off, ends the moves
  that the controller still runs, and refuses jobs, manual commands and Resume
  until the controller reports both targets as 0. Until then it does not answer
  as idle or cold either. It moves nothing itself. It
  also releases the queued upload of the print that its record names as
  interrupted.
- The service tries `M115` up to six times per connection. A firmware name
  alone leaves the machine and board unknown. The carried 1.5.3 controller
  reports only `PCB_ID:` and `BUILD:` under emulation. Both are published
  as a partial identity. A reply that also starts with `MACHINE_TYPE:`
  supplies all three fields. The parser accepts leading whitespace and an
  optional `echo:` before either form. Only whitespace may follow
  the closing quote of `BUILD`. Retries wait for idle time and leave
  recurring `M105`/`M114` polling in place. Unreported fields are
  published empty, never as a placeholder, and a reply that arrives after
  the retries end still fills them in.
- Pause blocks new job lines, waits for queued motion (`M400`), turns the
  nozzle off (`M104 S0`), and requires a fresh `M114` report and ACK.
  Periodic position requests wait for this probe. If the service knows a
  homed position, the modes and the feed rate, and `M114` agrees, it first
  retracts, lifts up to 10 mm above the highest printed point (at most Z205)
  and parks at X5 Y10. Otherwise, with less than 3 mm of lift left, and during
  preparation or a heat wait, the head stays in place.
  [position_tracker.c](src/position_tracker.c) follows the sent commands for
  this. A command it does not know, or a flow below 50 % (`M221`), ends parking for
  that job.
- Resume requires matching position telemetry and a valid positive saved
  nozzle target. If the job has already switched off the nozzle with
  `M104 S0`, or the saved target is missing or invalid, Stop is the only
  way to end the pause. The service keeps monitoring position and never
  substitutes an earlier temperature. An accepted Resume enters Preparing
  and waits for a fresh `M105` report confirming the `M104` target and heat,
  plus all outstanding ACKs. A parked head then refills the nozzle, returns
  above the saved point, goes down to it, and restores the extruder
  position, modes and feed rate before streaming.
  A parked job also takes a
  [material change](../docs/BACKEND_IPC_PROTOCOL.md#material-change-during-a-pause).
  Resume then waits until the change has ended and the settings confirm the
  loaded material.
  [Parking](../docs/evidence/PAUSE_PARK_2026-12-23.md) and
  [holding in place](../docs/evidence/PAUSE_STOP_2026-12-11.md) have
  evidence records with the open target checks.
- Job prepare homes once, centers the head, waits for heat and sets the
  initial modes, E origin and feed rate. This wait and each `M190` or `M109` of
  the file have a [time limit](../docs/FAULT_POLICY.md#heating-time-limits). Startup and the `G280` rewrite
  omit unsupported `G10` commands. Bare `G280` still generates motion
  and extrusion, at a speed that follows the set nozzle size. Deneb intentionally does not release Z
  during normal print prepare, so it does not perform the old second `G28 Z`
  before startup. The home offset (`M206`) of an earlier job is cleared before
  the homing.
- Abort stops host submission, retires pending replies without replaying
  cancelled work, and queues Connect's `M401`, heater/fan shutdown, a drain,
  default modes and motor release. It stays in `aborting` through the final
  ACK. A timeout or transport failure requires recovery.
- Completion keeps the job active until Deneb-authored finish cleanup and flow
  drain complete. Finish cleanup waits for the last move, because the
  controller applies `M104` ahead of queued moves. It then switches the heaters
  off, asks for the nozzle temperature and the position, retracts 6.5 mm while
  moving 10 mm in X and in Y toward the middle of the plate, lowers the bed 3 mm
  and homes XY. It feeds the 6.5 mm forward again, homes Z, stops the fan, waits,
  releases the motors, requires a position report that
  [shows these moves](../docs/FAULT_POLICY.md#faults-and-transport-recovery), and
  clears the active file/source/UUID/heater state. Each
  move names its own speed, so the last one of the file has no effect.
  - These moves start with `G92 E0` and `M221 S100`. After `M401`, E is what the
    motor has really done, so on Abort `G1 E0` returns the part of the retract
    that is missing. The controller does not count a flow override of the file in
    E, so both moves use 100 %.
  - The filament goes forward again because a job without a `G280` prime starts
    from the nozzle tip, and a prime of 8.5 mm does not make up for this retract
    and Cura's own 6.5 mm at the end of a file.
  - The controller feeds nothing below 170 °C. Without a reading of at least
    190 °C, which leaves time to home, both filament moves and the sideways move
    are left out.
  - Without a position, or after a `G92 X` or `G92 Y` that no homing of that axis
    followed, only the sideways move is left out.
- G-code streaming is bounded and line-oriented; jobs and macros are not loaded
  fully into memory.
- Deneb-owned macros are resolved from `/etc/deneb/marlindriver/gcode/` and
  fail closed if missing instead of falling back to stock macro files.

## Print Record

`deneb-print-active` on the microSD card names the running print, for the notice
and the history entry after a crash or power loss. The service saves it when a
print starts, at each 5 % of progress and at least every 5 minutes, and removes it
at the end. [print_record_tracker.c](src/print_record_tracker.c) does this on a
thread of its own, one pass at a time, because a card can take seconds to confirm
a write, above all while an upload is written. A slow card delays the record, never
the print, its status, Pause or Stop. After a crash the notice shows the last save
that the card had finished, which can be older than those steps. A result that comes back after the job has
ended or changed does not count for the new state. On shutdown the service waits up
to 4 seconds in total for a running pass and, if a print has just ended, for the
removal of its record.

## Diagnostics Log

The packaged image runs the status-only monitor and keeps volatile logs.
The optional full service built with `DENEB_IMAGE_STORAGE=ON` writes
`deneb-logs/deneb-printsvc.log` on the accepted microSD volume.
If the manual storage session reports `log_probe=unconfirmed`, the record
may already be in the log. Check for `event=storage_probe` before retrying.
The command exits with a failure status because it could not verify the save.
If it reports `log_probe=skipped log_recovery=unconfirmed`, the sync failed
while recovering an earlier record. No new probe was written.

A bounded queue keeps card I/O off the serial loop. Each record needs a
fresh storage lease. An unavailable card, full queue or write failure can
drop records. The writer reports rejected send attempts on stderr when
it resumes. Several attempts can refer to one status that later succeeds.
If the queue fails to start or the writer exits, a command or status update
retries startup at most once per minute. There is no internal fallback.
On shutdown the service waits
up to 200 ms for the writer to finish. A slow card can leave queued records
unwritten when the process exits.

The service user must own `deneb-logs`. Group or other write permission
disables logging. The service and probe lock this directory during writes.
Other processes running as the service user or root must leave it alone.
Both the current and previous SD logs must be regular files with one link,
owned by the service user, with mode `0600` (owner read and write only).
Each must start with `# Deneb printsvc microSD diagnostics v1`. If either
file fails these checks, logging stops to protect it. With the printer off,
back up the affected file and move it out of `deneb-logs` before reusing
the card.

If incomplete or unrecognized files occupy all 16 staging slots, logging
cannot start a new generation.
With the printer off, back up and move at least one hidden file named
`.deneb-printsvc.log.00.tmp` through `.deneb-printsvc.log.0f.tmp` out of
`deneb-logs`. Deneb leaves these files intact if it cannot recover a record.

SD rotation and oversized log recovery use separate `.next` and `.old`
files with the same numbered prefixes. An interruption can leave these
files outside the two live generations. The `.old` file can hold the
original log. If all 16 pairs are occupied, rotation stops. With the
printer off, back up the directory and move the recovery files out of
`deneb-logs` to free a matching pair.

The legacy service uses
`/var/log/ultimaker/deneb-printsvc.log`, falling back to `/tmp`.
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

For host memory checks on Linux:

```sh
tools/deneb-printsvc-valgrind.sh
```

Run Valgrind Memcheck where practical before accepting native print-service
changes that touch streaming, parsers, lifecycle state, flow control, or shared
print-control helpers. Valgrind and sanitizer runs prove the host test surface
is clean. They do not replace target-side `/proc`, log, and hardware evidence.

### Motion controller verification and programming

Both host-stub and target builds compile `deneb-motion-firmware-verify`. The
caller owns file and device selection through inherited descriptors:

- standard input (fd 0): a connected `AF_UNIX` `SOCK_STREAM` peer or a
  read-write serial TTY (`0<>/dev/ttyS1`);
- file descriptor 3: the Intel HEX application image (`3<IMAGE.hex`);
- file descriptor 4 (optional, with `--reset`): a writable AVR reset GPIO
  descriptor (`4>/dev/gpio/avr_reset`);
- file descriptor 5 (optional, with `--write-flash --cache-fd`): a writable
  regular firmware receipt file (`5<>/etc/deneb/motion-controller-firmware.sha256`).

`--inspect` alone validates the Intel HEX on descriptor 3 and reports the
application span without opening a peer or touching the reset line. See
[the application rehearsal](../docs/evidence/AVR_APPLICATION_REHEARSAL_2026-12-11.md).

The [Step 3 RAM diagnostic](../image/README.md#step-3-controller-readback)
builds the same source with `DENEB_AVR_PROBE_ONLY`. Only `--inspect` and
`--probe` are available. The latter takes a read-write `/dev/ttyS1` on
stdin, the carried HEX on fd 3 and the writable
`/sys/class/gpio/deneb-avr-reset/value` on fd 4. The supervisor must
verify those bindings. The probe validates the HEX and locks the TTY
at 250000 baud before pulsing GPIO 17 high for 20 ms and releasing it
low. It reports the ATmega2560 signature separately before comparing
each byte specified in the HEX. It cannot program flash or update a
receipt.

#### Installed controller receipt

Only the installed filesystem builds the verifier with
`DENEB_AVR_VERIFY_INSTALLED`. It accepts `--inspect` for offline checks
and `--verify-installed` for the readback. It has no flash writer, except
in a [controller repair test image](#controller-repair). The installed image runs the readback at boot when no receipt exists
([first-boot controller check](../image/README.md#first-boot-controller-check));
a person can also run it under supervision. The caller must supply the
same UART and GPIO descriptors as the RAM probe and the installed stock
HEX on fd 3. The
verifier checks all three bindings, the file digest and the parsed
application before reset. The controller must return the ATmega2560
signature and match all 281 application pages, including 120 zero bytes
at the end. The bootloader region is outside this comparison.

Only after a successful leave reply and UART restoration does the verifier
write the first receipt in `/etc/deneb` while holding both serial locks.
It restores the serial settings it found, except echo, which it leaves
off. A port nobody has configured since boot echoes, and would send the
controller's start-up text back to it as input.
It syncs a private staging file, renames it without replacing an existing
entry, then syncs the directory. It retries interrupted syncs and checks
that the staging name still identifies its file before publishing or
removing it. Stop for review on any failure. A running service stays
latched in its existing fault state.

- Exit 14 means the receipt directory failed validation or the verifier
  could not write the receipt.
- Exit 16 means the receipt is visible but its persistence is uncertain.
  The service accepts a visible receipt. The controller did match, and
  a receipt lost to a power failure only repeats the check.
- Exit 17 means a receipt already exists, or something else created a
  receipt or staging file during the run. The verifier leaves it in
  place. A receipt present at the initial check blocks reset.
- Exit 18 means the verifier could not confirm staging file identity,
  removal or the directory sync after cleanup. Inspect the directory
  before retrying.

A staging file alone, such as a power cut leaves, is not a receipt. The
next run removes it before the reset, without reading it or following a
link, and makes the full comparison again. If it cannot be removed, the
run ends with exit 14 and no reset.

**HOST only.** The simulated readback checks the handoff to the service's
receipt reader. The installed kernel still needs the named reset export.
First-install programming, supervised reset and readback, recovery and
subsequent service startup still need separate hardware acceptance.

#### Controller repair

`DENEB_CONTROLLER_REPAIR` adds `--repair-installed` to the installed
verifier. Only an image built with
[`--controller-repair`](../image/README.md#controller-repair-test-image)
defines it. **HOST only**: it has run in a simulation, never on a printer
([record](../docs/evidence/CONTROLLER_REPAIR_2026-12-23.md)).

The operation takes the same descriptors and makes the same checks as
`--verify-installed`. It reads the application twice, each time after a
reset, and writes only if both readbacks agree and differ from the
carried firmware. Before the first write it records the attempt as
`/etc/deneb/.motion-controller-write.1`, `.2` or `.3`, synced to flash.
The controller is held in reset meanwhile.

The stock bootloader starts the application about a second after the
last command and at every power-on, complete or not. So the first page
gets a stop instruction before anything else is written, and that page
is read back after a reset. If it is wrong, the verifier writes it again,
three times at most. The real first
page replaces it only after the other 280 pages have been read back. A
last readback covers all 281 pages. Then the verifier starts the
application, restores the UART, creates the receipt and removes the
attempt marks. It sends no command for the bootloader area, fuses, lock
bits, EEPROM or a chip erase.

The exit codes above apply, and exit 10 or 13 can follow a failed write.
With this option, `--verify-installed` and `--repair-installed` leave a
controller that failed the comparison or the write in reset. The reset
line keeps its level after the program ends (**SOURCE**, `gpiolib-sysfs.c`
of the pinned kernel), so nothing runs on the controller until a repair or
the next start of the printer.

- Exit 19 means the two readbacks differ. Nothing was written.
- Exit 20 means three attempts are used up. The controller was not reset.
- Exit 21 means the attempt could not be recorded. Nothing was written.
- Exit 22 means the stop instruction did not read back. No other page was
  changed.
- Exit 23 means both readbacks match the carried firmware, although an
  earlier check found a difference. Nothing was written. The receipt was
  created: this is the proof of `--verify-installed`, twice.

#### Manual RAM programmer

The separate [manual RAM programmer](../image/README.md#step-3-stock-application-programmer)
uses `DENEB_AVR_PROGRAM_STOCK`. Every operation requires the exact
parsed stock application on fd 3. For live operations it also compares
stdin and fd 4 to the UART and reset paths above before taking the same
locks and pulsing reset. It accepts exactly one operation.

- `--inspect` validates the file offline.
- `--probe` checks the controller signature and application without writing.
- `--program-stock` requires a matching signature, application and padding
  before programming all 281 pages from page zero.
- `--recover-stock` requires the same signature and pinned input but
  permits a damaged application. Recovery never runs automatically.

Both write operations keep the UART locked across a second reset,
sign on again and recheck the signature. They verify all 71,936
bytes before requesting application restart. The last 120 bytes are
outside the HEX data. This profile requires and writes the zero padding
[observed on the stock controller](../docs/evidence/AVR_STOCK_PROGRAM_2026-12-13.md).
A failed UART settings restore turns
an otherwise successful operation into exit 15. Check the UART before
restarting the service. Do not repeat a write on this basis.
The supervisor must first verify that the installed system is stock
and that its firmware receipt is absent, following the
[installed-system preflight](../image/README.md#step-3-stock-application-programmer).
RAM cannot invalidate a receipt on installed flash. Either write could
leave it stale. Neither operation requests application startup after a
programming or readback failure or repairs a missing bootloader.

The remaining options below apply to the unrestricted tool.

Default invocation (`deneb-motion-firmware-verify 3<IMAGE.hex`) is strictly
read-only and sends no write or erase commands. Over a connected local stream
socket without `--session` or `--write-flash`, it runs the read-only signature
and sparse flash readback checks directly. Over a serial TTY, it acquires an
exclusive non-blocking POSIX record lock (`F_SETLK`, excluding concurrent
verifiers sharing an inherited TTY descriptor) and `flock` (shared with
`deneb_serial_open()` in `deneb-printsvc`), configures raw 8N1 serial via
`termios2` (`--baud RATE`, default `115200`), flushes stale input before
communicating, and restores the original `termios2` settings and file flags
before unlocking on exit. When `--reset` is passed, it pulses reset fd 4 (`'0'`
for 20 ms, `'1'` with bounded release retries and 150 ms settle, and RX flush on
TTYs) after image validation and peer setup. Over a serial TTY or with
`--session`, it runs the full STK500v2 session (`CMD_SIGN_ON`,
`CMD_ENTER_PROGMODE_ISP`, `CMD_READ_SIGNATURE_ISP`, flash readback, and
`CMD_LEAVE_PROGMODE_ISP`).

Explicit opt-in flash programming requires `--write-flash`. After validating the
complete Intel HEX image, locking the serial peer, signing on, entering
programming mode, and confirming the ATmega2560 signature (`0x1e 0x98 0x01`), it
invalidates any deployed SHA-256 firmware receipt before the first flash write
(truncating and syncing fd 5 when `--cache-fd` is passed, or unlinking
`/etc/deneb/motion-controller-firmware.sha256` and syncing its parent directory
even when already absent on TTY peers when `--cache-fd` is omitted), then
programs 256-byte pages sequentially from `0x00000` through the highest
populated page (strictly below the `0x3e000` bootloader boundary, padding
unpopulated bytes with `0xff`), verifies every programmed page by full readback,
and leaves programming mode cleanly. Failures before flash mutation still send
`CMD_LEAVE_PROGMODE_ISP` while the peer remains connected; if flash programming
or post-write readback fails, it does not send `CMD_LEAVE_PROGMODE_ISP` so it
never explicitly starts an unverified application image; writing a fresh SHA-256
receipt remains the responsibility of the target caller after verification
succeeds. The CTest suite exercises socket peers, real Linux PTYs, reset-pulse
timing, cache-receipt invalidation, serial lock exclusion, and negative paths;
run it with
`ctest --test-dir /tmp/deneb-printsvc-host -R deneb-motion-firmware-verify-tests`.

The verifier requires a nonempty Intel HEX image ending in one EOF record. It
accepts data (00), EOF (01), extended segment address (02), and extended linear
address (04) records. It rejects invalid lengths or checksums, overlapping data,
and records that wrap around their 16-bit offset window. Allowed application byte
addresses run from `0x00000` to `0x3dfff`, reserving the maximum 8 KiB boot area.
Read-only readback skips empty pages and requests all 256 bytes of each
populated page, including the last one. The controller returned an invalid
trailing status on a [short final read](../docs/evidence/AVR_RAM_PROBE_2026-12-13.md).
Both status bytes must indicate success. Only bytes supplied by the image
are compared, including explicit `0xff` bytes. A success
therefore attests to the listed application bytes and the expected ATmega2560
signature. The normal service's local image digest and cached programming
receipt remain separate from fresh readback and programming.

The [Connect Marlin board definition](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/pins.h#L8-L10)
specifies the ATmega2560. The [Microchip datasheet](https://ww1.microchip.com/downloads/en/devicedoc/atmega640-1280-1281-2560-2561-datasheet-ds40002211a.pdf)
defines its signature and boot size, and [AVR068](https://ww1.microchip.com/downloads/en/Appnotes/doc2591.pdf)
defines the STK500v2 framing and commands.

The programmer has never been run against a real controller. Before it is
relied on, supervised target acceptance must confirm the stock loader's
sign-on, baud rate, timeout behavior on failed writes, identity, readback, and
flash programming (including high flash addresses), validate failure and
interruption recovery using a known-good restorable image, and prove
application and bootloader restoration. That test writes controller flash and
needs the owner's authorization. The Deneb image has no stock programmer to
fall back on; the `/home/atmel_programmer/prog.sh.stock` wrapper of old
installs gets no further work. See the
[platform roadmap](../docs/PLATFORM_MODERNIZATION_ROADMAP.md#phase-1---application-gates-that-carry-over-to-the-image).

## Release Package Gate

This section describes the `.deneb` update package of the retired two-file
install. That package is kept only to load test builds onto a printer, and
nothing is released from it. Its gates still run in that builder. The
`nightly` and `stable` channels named below are retired with it.

The package build cross-compiles and packages `deneb-printsvc`:

```sh
bash tools/build-update-release.sh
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

Representative XYZ fixtures and `--pause-resume` require
`--prehome-action home`. Other Z-only fixtures use guarded `z_home`
where appropriate. Every physical phase records a safety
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
