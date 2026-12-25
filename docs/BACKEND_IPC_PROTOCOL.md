# Deneb Backend IPC Protocol

## Architecture

ZeroMQ (ZMQ) over localhost TCP between Deneb's native print service and
Deneb's native UI/API clients. Deneb clients route print-service traffic
directly to native `deneb-printsvc`.

## Port Map

### Native Print Service (`deneb-printsvc`)
- tcp://127.0.0.1:5555 - ZMQ PUB (publishes status, topic "10001")
- tcp://127.0.0.1:5556 - ZMQ REP (receives commands)

These are the stock print-service IPC ports, but Deneb's current print route is
owned by native `deneb-printsvc` rather than the Python
`/home/cygnus/marlindriver/print_service.py` process. The installer-generated
printserver shim stops any surviving exact stock driver process and removes its
stale PID file before native startup.

### Stock Coordinator (`coordinator/coordinator.py`)
- tcp://127.0.0.1:5565 - ZMQ PUB (republishes aggregated status)
- tcp://127.0.0.1:5566 - ZMQ REP (receives commands from menu/UI, proxies to print service)

### Deneb UI and Web/API clients
- tcp://127.0.0.1:5555 - ZMQ SUB (native print status)
- tcp://127.0.0.1:5556 - ZMQ REQ (native print commands)

## Data Flow

```text
deneb-printsvc --[PUB 5555]--> deneb-ui / deneb-api
deneb-ui / deneb-api --[REQ 5556]--> deneb-printsvc
```

## Status Protocol (SUB on port 5555)

Subscribe to topic: "10001"
Frame format: "10001<{json_payload}"

### JSON Fields
- file: current file name (string, "none" when idle)
- headTset: nozzle target temp (float)
- headTcur: nozzle current temp (float)
- bedTset: bed target temp (float)
- bedTcur: bed current temp (float)
- `plateId` is an optional nonzero 64-bit unsigned integer encoded as a
  decimal string. The service sends it while removal is pending in Idle
  or Complete without a fault. Its absence during a job or fault does
  not mean the plate is clear. A restart with an occupied plate issues
  a fresh token.
- `headMissing` and `bedMissing` are optional booleans. The service sends
  `true` for each sensor until its first temperature report after status
  initialization, even without a fault. The status-only monitor resets
  both flags to `true` when it loses the controller link. After reconnecting,
  each sensor's first report clears its own flag, even for a reading of
  zero. The service omits cleared flags. During a latched fault, the
  service sets a sensor's flag again when its last report is five seconds
  old, and the next report clears it. Ignore a reading while its flag is
  set.
  While `controller_unavailable` is active, ignore both readings, even if
  one sensor has already reported. Without a fault, these flags do not
  measure freshness.
- `printInterrupted` is an optional boolean. The service omits it until
  startup recovery checks the job record. Then `true` means a restart
  or power loss interrupted a print and its notice remains active.
  Only an explicit `false` confirms that no notice remains. Clients
  can display or dismiss the notice. The print never resumes.
- When `printInterrupted` is true, `noticeSampleMs` gives the record
  poll time in `CLOCK_MONOTONIC` milliseconds as a decimal string. Web
  uses it to recognize status sampled before a confirmed dismissal
  even if the frame arrives later. Older or full frames may omit it.
- The optional string `heatOffId` is present after the service turned off
  manual heaters that nobody had used for 30 minutes and the controller
  reported both targets as 0. After a material change during
  a pause only the nozzle goes off. Its value is a nonzero
  unsigned 64-bit integer in decimal, with a new one for each time. It
  disappears when a heater is on again. The touchscreen shows it as a notice
  and remembers a dismissal itself.
- X, Y, Z, E: position (float)
- uuid: print job UUID (string)
- The optional string `jobRun` names one print run from its start until it
  completes or is cancelled, even for a reprint of the same file or UUID.
  Its value is a nonzero unsigned 64-bit integer in decimal. The API passes
  it on as `job_run` in live status. Clients use it only for equality.
  It is the last optional field, so a full frame omits it before any other.
  A missing value means unknown, not a different run.
- source: print source (string)
- Ttot: total time estimate (int, seconds)
- Tleft: time remaining (int, seconds)
- The optional string `jobMaterial` names the material type requested by
  the active file (up to 39 bytes). It says nothing about the loaded spool.
  Treat it as unknown when absent, including on older or full frames.
- req: current request type (string, e.g. "Paused", "Resume")
- received_faults: fault list from Marlin (array)
- The optional string `fileRefusalId` identifies a rejected file check.
  Its value is a nonzero unsigned 64-bit integer in decimal with no
  leading zeros. Discard it when missing from the latest status or
  when the connection expires.

## Command Protocol (REQ on port 5556)

Frame format: "COMMAND<json_payload"

The native service rejects oversized frames, payloads, and G-code lists or
lines that exceed the parser's bounds before dispatch.

### Commands
- GCODE<["M140 S70"]                    - Send raw G-code
- GCODE<["G28 X Y", "M18"]              - Multiple G-code commands
- MACRO<{"macro":"init.gcode"}           - Execute Deneb-owned native macro
- JOB<{"file":"/mnt/sda1/file.gcode","source":"USB","uuid":"0"} - Start print
- REVIEWED_JOB<{"file":"/mnt/sda1/file.gcode","review":"<64 lowercase hex digits>"} - Start a touchscreen-reviewed G-code file
- ABORT<{}                               - Abort current print
- ACK_FILE_REJECT<123                    - Acknowledge the matching file refusal
- CANCEL_MANUAL<{"operation":"<id>"}     - Cancel an active manual/macro operation by token
- PAUSE<{}                               - Pause print
- RESUME<{}                              - Resume print
- CHECK_IDLE<{}                          - Check for idle before clearing a queued job
- CHECK_IDLE<{"format":true}             - Confirm idle before formatting the microSD card
- CHECK_COLD<{}                          - Confirm cold idle under maintenance exclusion
- DISMISS_NOTICE<{}                      - Forget the interrupted-print notice
- PLATE_CLEAR<{"id":"<plateId>"}         - Confirm removal at the printer

`PLATE_CLEAR` takes exactly the compact payload above with the current
decimal digits, no leading zero. The service requires Idle or Complete,
no active work, no fault and both heater targets off. The panel must
first obtain local confirmation. A stale or refused request cannot
authorize a start. After a lost response, wait for fresh status and
recheck the plate before confirming again. A successful clear removes
the record without starting a job. A failed restore blocks new jobs
until the record can be read successfully.

Cluster PAUSE, RESUME and ABORT requests carry `{"uuid":"<job UUID>"}`
in place of the empty object. So does Stop on the touchscreen, unless a fault
is reported or only a heater is on. Jobs started from USB or the card share
the fixed ID `deneb-current-job`. The service returns `"status":"stale"` if
the active UUID differs. CHECK_IDLE is a read-only service query. It
returns OK only in Idle or Complete with no fault or active work. A busy
reply uses the same stale status. Neither refusal changes the job.

Under the exclusive maintenance lock, the Web formatter sends exactly
`CHECK_IDLE<{"format":true}`. This form also returns stale if any command
except a read-only status probe awaits controller acknowledgement. Queued
job cancellation uses `CHECK_IDLE<{}` so a pending adjustment such as a
light change does not block it.

`CHECK_COLD` is read-only. It requires a live controller, both targets and
heater outputs off, and both sensors above 0 and below 50 °C in one
fresh Connect temperature report with its numbered acknowledgement.
Unread controller input, including a partial line, prevents clearance.
A link error invalidates the sample and any outstanding temperature probe.
The service refuses active, pending, manual, fault or undrained work. The caller
holds the queue and exclusive maintenance locks. On installed builds
maintenance blocks new commands that could start work. Stop and manual
cancellation remain available. A restart owner can mark the maintenance
lock in `/tmp` to keep work excluded until the next boot.

`DISMISS_NOTICE` accepts only the payload `{}`. It forgets the
interrupted-print notice, which status reports as `"printInterrupted":true`,
and replies `no notice` when there is none. It never resumes, moves or
heats, and is the only command accepted while the controller firmware is
unverified.

Send `ACK_FILE_REJECT` with the exact digits of `fileRefusalId` after
operator acknowledgement. The service accepts it only for the current
preflight command refusal in Idle or Complete with no active work,
heater target or controller fault. A successful reply clears only that
refusal. It never retries a file, changes admission checks or sends
controller commands. A changed or retired refusal returns `stale`.
After a lost reply wait for fresh status before taking another action.

The touchscreen uses `REVIEWED_JOB` for local files. The service sets
the USB source and default job UUID. It requires the exact shared frame
format and never retries this as an ordinary `JOB`.
For a saved microSD file the service also takes the queue lock when it
dispatches the command. If a job waits in the queue or another process
holds the lock, such as a Web USB copy, the start returns
`print queue busy`, even when the touchscreen already gave up waiting
for the reply. The touchscreen does not hold the lock during the call.

For a queued `JOB`, the uploader or Continue dispatcher includes
`deneb_start` as 40 lowercase hex digits. The first eight encode the
nonnegative queue tracker. The final 32 encode a fresh 128-bit random
value with a nonzero high word. If the kernel cannot supply randomness,
the sender does not dispatch. Upgrade the service and both senders
together. The earlier 24-digit development format is rejected.

The sender holds the queue lock through dispatch. It stores a SHA-256
digest binding the random value to the tracker, UUID and spool path in
the lock file. The local RPC carries the random value. Keep it private.
The single service command loop checks the live start claim and digest,
then records the consumed digest separately before launching a worker.
A missing, cancelled, mismatched or replayed claim returns
`invalid or expired queue start`. A failure to open, read or update
the claim returns `queue storage unavailable`. Both refusals occur
before the file check starts. An ordinary `JOB` without this field
has no authority to clear a queue record.

The [review token](../common/print/print_job_review.c) is SHA-256 over
the decimal device, inode, size, modification seconds and nanoseconds,
and change seconds and nanoseconds, each followed by an ASCII colon,
then the first 131,073 bytes or the entire file if shorter. This covers
the metadata scanner's 128 KiB and its one-byte lookahead. Each side
checks the regular file's identity before and after reading it. The
service reads metadata directly from the checked stream descriptor with
`pread`. It uses the leased file or its sealed RAM copy for both metadata
and parsing. It recomputes the token from the original file identity and
the bytes read by the parser. A mismatch closes the stream before job
preparation. The token is a change detector. It
does not authenticate senders, cover later bytes of large files, or
prevent writes to the opened file after admission.

### Available Macro Files

Deneb packages original native macro defaults under
`/etc/deneb/marlindriver/gcode/`. Native macro execution fails closed when a
macro is missing and does not fall back to stock
`/home/cygnus/marlindriver/gcode/` files.
- init.gcode                    - Printer initialization
- home_and_center_head.gcode    - Home all axes and center head
- home_release.gcode            - Home and release motors
- print_finish.gcode            - Post-print finalization
- move_buildplate_up.gcode      - Move buildplate up
- move_buildplate_down.gcode    - Move buildplate down
- buildplate_level_step1-4.gcode - Bed leveling steps
- buildplate_level_finish.gcode - Finish bed leveling
- framelight_on.gcode           - Turn frame light on
- framelight_off.gcode          - Turn frame light off

## Menu Communication Architecture (from executor.py)

The stock menu uses TWO communication paths:
1. Raw ZMQ REQ on port 5566 - for GCODE/MACRO/JOB/ABORT/PAUSE/RESUME
2. Gershwin IPC - for higher-level coordinator calls (prefixed with ::, ??, __)

For Deneb's LVGL UI, the native print path uses raw ZMQ commands on port `5556`
directly. Deneb print-control clients do not select the stock coordinator proxy
on port `5566`.

Digital Factory control is separate from the print-service route. Some Digital
Factory protocol targets still use stock-compatible names such as
`coordinator::digitalfactory::status`, but the 2026-06-22 connected, remote
print, abort, and CLI-connect evidence proved that the active DF route can run
with native `deneb-dfsvc` and no live Python `coordinator.py`, `connector.py`,
or `print_service.py` process. Treat those labels as protocol compatibility
names unless a live process sample proves a coordinator dependency for the
specific workflow under test.

On a fresh installed image, Digital Factory starts disabled. The
touchscreen delegates an explicit **Connect** to `deneb-api digital-factory
connect`. The API creates the pairing request and enables and starts
`/etc/init.d/deneb-dfsvc`. Status queries leave the service state alone.
After a successful disconnect the touchscreen stops and disables the
connector. The RAM preview keeps pairing disabled.

## Deneb Compatibility Layers

Current Deneb clients of this native print IPC include:

- `ui/src/backend_comm.c` for the native touchscreen UI.
- `web/src/backend_zmq.c` for `deneb-api`.
- `web/src/api_print_job.c` for UM API v1-shaped upload/start/state handling.
- `web/src/api_cluster.c` for Cura local cluster API discovery, materials,
  upload/start, pending-job visibility, and pause/resume/abort/print actions.

The Cura cluster compatibility path also stores temporary pending-job metadata
at `/tmp/deneb-cluster-print-job.json` so Cura-started jobs remain visible while
Deneb validates metadata, waits for conflict confirmation, prepares, and
preheats.

The `checking job file` reply reserves the job while the full service
checks the remaining commands. If the worker cannot start, Continue
releases its claim so the operator can try again. Once the worker starts,
even a file rejection before the reply counts as a checked job. On
rejection, completion or Stop the service clears the record and action
claims only if the UUID, spool path, tracker and dispatch digest still
match under the queue lock. Idle polls retry lock contention and I/O
errors until cleanup succeeds or the record is absent or replaced.

The API status subscriber records history and never removes queue entries.
Restarting the subscriber or missing an idle interval does not affect
cleanup. If the print service itself restarts, its in-memory cleanup key
is lost. The new service goes by the print record instead. If that says that
a print was interrupted, it removes the queue entry with the same UUID, but
only one whose start was claimed. A job that waits for the operator stays, and
so does a newer entry. A service that stopped before the job had a record
leaves the entry, and the surviving claim blocks automatic retries. Use the
[operator recovery procedure](../website/content/docs/cura-technical.md#when-a-job-still-appears-pending-after-continue-or-cancel)
after verifying the outcome and confirming idle.

The uploader can roll back an immediate refusal under its original
dispatch lock. A late rejection leaves the spool file in place. The
cluster Stop endpoint still matches the UUID for its own cleanup.

`ui/src/backend_comm.c` and `web/src/backend_zmq.c` select native
`deneb-printsvc` directly on status `5555` and command `5556` for
print-service traffic. `common/print/print_backend_route.*` owns this
native-only endpoint mapping for Deneb clients.
The same helper publishes route diagnostics for native clients: web status JSON
includes `print_backend`, `print_backend_status_url`, and
`print_backend_command_url`, plus `native_only_route`, and both LCD and web/API
backends expose accessors for the selected route so lab checks can confirm the
process is talking to the expected native service endpoint. The Deneb API also exposes
`GET /api/v1/deneb/print_backend` for the same selected-route contract without
requiring clients to parse the full status payload; that response includes
`native_only_route` so lab checks can assert that no stock coordinator route is
selectable.

Shared native print-file helpers also own the temporary metadata file and print
history file contracts used by compatibility APIs. Pending-job metadata lives at
`/tmp/deneb-cluster-print-job.json`, print history lives at
`/home/3D/deneb-print-history.json`, and API reads use a shared JSON-array
fallback helper so missing, invalid, or truncated files return `[]` consistently.
The native pending-job module owns serialization and atomic temp-write/rename
for pending-job metadata so Cura upload registration and future print-service
entry points persist the same JSON shape.
`common/print/print_profile.*` owns the UM2C/Cura machine family and variant,
default material/nozzle identity, loaded material/nozzle UCI reads, and nozzle
size/ID normalization used by pending-job metadata, touchscreen settings, and
Cura/UM API responses.
`common/print/print_job_file.*` owns the Deneb upload spool path
`/home/3D/deneb-uploads` and the lightweight metadata hints read from uploaded
G-code/UFP-expanded files, including `material_guid`, `nozzle_size`, and
`print_core_id`. The same helper validates uploaded model bounds before the
web/API path spools a file or registers a pending native job, and before
`deneb-dfsvc` posts a downloaded or UFP-extracted Digital Factory print to
the local cluster upload API. Invalid, incomplete, or out-of-volume bounds
produce a non-overridable validation failure instead of falling back to stock
coordinator file handling.
`common/print/saved_job.*` owns deleting a saved job from the microSD card, for
the Web API and the touchscreen. Its caller first reserves the empty print
queue and sends `CHECK_IDLE`, and keeps the reservation until the result is
known.
`common/print/printer_identity.*` owns the fallback hostname and system GUID
reads shared by Cura cluster printer/job responses and UM system endpoints. It
also owns renaming the printer, for a USB network import and Digital Factory. It
saves the name together with the other settings of an import and makes it the
running hostname. When one settings file cannot be saved, it keeps the old
hostname and writes back the files that it already saved.
`common/print/printer_name_watch.*` tells the Home screen and `deneb-mdns` when
to read the name again.
`common/print/material_catalog.*` owns Cura/touchscreen material XML
parsing (GUID, version, names, print temperature and filament diameter), safe
catalog record storage, and dynamic built-in-plus-uploaded material response
assembly. `common/print/builtin_materials.h` holds the built-in materials.
`common/print/print_profile.*` answers the name and the print temperature of a
material, built in or saved, for the service, the API and the touchscreen.

Upload registration, conflict continue/cancel, and pending-job cancel now use
native Deneb code paths. Pending-job file handling, command-frame formatting,
print-state classification, JSON file fallback reads, JSON field parsing,
JSON string escaping, machine/material/nozzle profile defaults, stock-status
truthy value parsing, stock/native status payload parsing, web/API uploaded
print-file metadata parsing, printer identity reads, and web/API status labels
are shared native helpers so touchscreen, web/API, and
`deneb-printsvc` clients agree on escaping,
preheat, paused, abort, active-print, offline, finished-job state, and
Cura/pending job identity defaults. UM API and Cura cluster print-job action
bodies now share the same native parser for plain or JSON pause/resume/print,
continue/force/start, abort/cancel, and stop requests before commands are sent.
Touchscreen/web macro, multi-line G-code, and job-start callers now use backend
helper functions that own stock frame formatting. Touchscreen and web/API ZMQ
status consumers now also share `common/print/status_state.*` for applying
parsed payload fields, resolving retained filenames, clearing stop guards after
idle cleanup, normalizing timing, and deriving active/preparing/stoppable
context flags. Host tests cover this shared state owner through active/preheat,
transient macro, and idle cleanup transitions so LCD and web/API clients do not
drift separately. The native `deneb-printsvc`
milestone should keep collapsing remaining direct clients toward shared Deneb
print-control helpers or a single native service API.

## Native command and manual-operation results

A received RPC frame is successful only when the complete native JSON reply
contains `"status":"ok"`. Rejection, malformed/truncated replies and transport
failures return failure to both clients. Job display context and pending-job
handoff advance only after acceptance.

`MACRO` and queued `GCODE` replies acknowledge admission, not completed motion.
They include an `operation` decimal string containing a positive 64-bit
monotonic-clock token, so service restarts do not restart the counter at one.
The service publishes the same decimal string as `manualId` and a numeric
`manualState` in status. State values are
0 (none), 1 (running), 2 (complete), 3 (cancelled), 4 (cancelling), and 5 (error).
A terminal result remains until the next operation is accepted, even if a
later ABORT cleans up standalone heater activity. Clients must
handle a superseding operation or service restart instead of waiting forever
for a lost result.

Leveling and material requests use the local monotonic clock shared by
the touchscreen and print service. Generate a fresh request ID from
`CLOCK_MONOTONIC` nanoseconds with bit 63 set. Encode it as a decimal
string. Keep that exact ID before sending. The service rejects IDs at
or before its startup watermark or last consumed request, future IDs and
ages of five seconds or more. It consumes the ID even if a subsequent
admission check refuses the action. A lost reply leaves the outcome
unknown. Never resend the move. Its ID is already available for status
and scoped cancellation. Other manual operation IDs have bit 63 clear.

Keep the compact field order below. Replace the example values with
current request IDs and the last completed predecessor where applicable.

- `MACRO<{"macro":"buildplate_level_step1.gcode","request":"9223373036854775808"}`
- `MACRO<{"macro":"buildplate_level_step2.gcode","previous":"9223373036854775808","request":"9223373038854775808"}`
- `MACRO<{"macro":"deneb_material","action":"load","target":210,"previous":210,"request":"9223373039854775808"}`

Wait for each leveling operation to report complete. Use the same
predecessor field for Step 3, Step 4 and `buildplate_level_finish.gcode`.
Every step, including the initial home, requires a clear plate record.
Cancellation remains available with a pending removal. During manual cleanup
`MANUAL_STOPPING` keeps the printer busy without reporting a print job.
The final cleanup acknowledgment retires the saved leveling step.
Restart at Step 1 after cancellation, expiry, interruption or service
restart.

Every material action that heats or moves filament first brings the head to
the front center: `G28 Z`, which lowers the plate, `G28 X Y`, X105 Y0 and
`M400`. The service skips this only while the nozzle has a target and the
position that it follows, as described below for manual commands, is that place.
While `plateId` is present, or the plate record cannot be read, it refuses all
of these actions. The only exception is a
[change during a pause](#material-change-during-a-pause).

Material `set` names the requested temperature and previous setpoint. A
`set` above 0 is an operation with its own `manualId`: it completes when the
head is at the front and the controller has taken the target. Heating starts
only then, so a cancellation during the homing leaves the nozzle cold. `set`
with target 0 is acknowledged at once and moves nothing. For `load` or
`unload` both temperatures must equal the current setpoint and the service
requires fresh controller feedback. Both also need settings that no longer
count the selected material as loaded: a client first records it as
`nozzle_material_guid`, as `deneb_settings_unconfirm_material` does. The service
refuses the action if that record is missing or the settings cannot be read
within 1.5 seconds.
Raw manual extrusion is refused, also in
a macro file: a `G` command with an `E`. The exact line `G92 E0` is accepted
there because it only resets the coordinate; `init.gcode` uses it. The service removes comments from manual
G-code, because the controller would act on their letters.

After the planned time a load ends with `G92 E0`, `G1 E-2`, `M400` and
`M104 S0`, so its completion also means that the nozzle is off. `finish` ends
a running load early in the same way, with `M401` in place of the first
`M400`. It keeps the `manualId` of the load. It is refused before the feeder
moves, after the planned time and for other actions.

While a material action runs, the optional status number `materialPhase` is 1
as long as the head homes and moves to the front, and 2 while the feeder moves
for `load` or `unload`. It is absent between the two and once the end of a load
has begun. `finish` is accepted only during phase 2 of a load, so a client
offers it only then.

During standalone heating and a pause, `materialSampleMs` is the decimal string
of the local monotonic time in milliseconds when the service requested
a fresh, in-range T0 reading confirmed by the matching numbered M105 ACK.
The touchscreen requires a probe newer than the last accepted Set and
less than five seconds old at the tap. A missing field (including an older
service or a full frame) clears readiness. Stop remains available. The
service independently rechecks admission and movement at dispatch.

The interactive Web API may request `feed` or `retract` with the same
material fields, using the service host clock. Each moves only 1 mm
at the existing material load rate, at the front center like the others. The
Web server retains the request ID across its confirmation step. Both actions
require the same live temperature and admission checks as Load and Unload.

Macros use the same bounded 64-command manual queue as G-code, reserving a slot
for a final `M400`. Load and Unload send theirs only when the planned time of
the move is over: the controller takes no command during `M400`, so `M401` from
Stop would wait until the move ends. Material moves first restore the feeder
limit (`M203 E45`) and flow (`M221 S100`) that the controller starts with,
because a print can leave others behind. Dispatch remains available while the poll loop executes
commands. Completion requires the final barrier and all outstanding ACKs. After homing
or a move of the head or the plate it also requires an `M114` report, asked for after
that, which shows that the motors have
[made the moves](FAULT_POLICY.md#faults-and-transport-recovery). Until then the operation
is running. It is not independent sensor proof of physical stability.
Manual execution is bounded to ten minutes from admission. The touchscreen
follows operation results for leveling and material movement instead of an RPC
return or estimated movement duration.

Standalone heater activity publishes `req=MANUAL_HEATING`,
`denebState=heating`, `denebActive=false` and `denebStopAllowed=true`.
Temperature targets remain visible. Job start and manual motion controls
stay unavailable in the Web and LCD clients, and Stop remains available.
Thirty minutes after the last use the service sends `M104 S0` and `M140 S0`.
A new `M104` or `M140`, also with the same target, and a material action that
moves filament count as use. Such an action is never cut short: the time starts
again at its end. Nothing else counts, so fan and light commands leave the time
as it is, also in a manual queue. The heaters wait for the end of such a queue.
The limit does not apply during a job, a pause or their cleanup, except to the
nozzle in a [material change](#material-change-during-a-pause).
The targets stay in the status until the controller reports both as 0. Only
then `heatOffId` appears. If a heater is still on after 3 seconds, the service
sends both commands again. After eight tries without that report it latches a
`serial` error instead.

A full print service that starts owns no work, so heaters that are on were left
on by the process before it. It sends the same two commands first, and `M401`:
the controller finishes the moves that it has, and a load would push filament
into the cooling nozzle for minutes. No other motion command follows. The service
keeps trying until the controller reports both targets as 0. Silence is no error
here, because the controller can still be starting. Until then
`JOB`, `GCODE`, `MACRO` and `RESUME` return `switching off heaters after a
restart, try again`, so the shutdown cannot undo a newer target. `ABORT`, with or
without a UUID, adds nothing and returns `ok` with `"nothingStopped":"yes"`. Clients
take that as success, leave a waiting job in the queue and do not wait for the
status to confirm a Stop. `PAUSE` returns `no active print to pause` and not
`preparing`, because there is no print, and `pauseUnavailable` is absent.
`CHECK_IDLE`,
`CHECK_COLD` and `PLATE_CLEAR` are refused as during active work, because cold
heaters do not show that the old moves have ended. No `heatOffId` appears. The
status-only build keeps to its queries.

The status says so too: `req` is `STARTING` until then, also while the controller
still reports a target, and `Idle` right after it. `denebActive` is false, so
nothing shows or records a print. The shared client rules take `STARTING` as busy
for a print, a manual action, a new target, formatting the card and the removal
prompt. `GET /api/v1/printer/status` returns `pre_print`, which the touchscreen
and the Web show as Preparing. For Digital Factory and Cura the printer is then
neither idle nor printing. `denebStopAllowed` stays true while a target is on.

If the controller starts again later, the same four commands return `controller is
starting, try again` until it has taken the first request. Usually that takes less
than a second.

While Stop drains, `MANUAL_STOPPING` reports `aborting` with both active
and stop flags false so no print is recorded.
The normal job preparation state and active job flags are unchanged.

The controller does not report whether it is homed. The service therefore
follows the position through the manual commands that it sends. It knows no
position after its own start, a controller restart, a fault, a job, Stop or an
unknown packet number, and `M18` or `M84` ends it for the axes that they release. The
next queue that homes or moves then starts with `G90` and `M206 X0 Y0 Z0`,
because a job can leave relative moves or a home offset in the controller. A
`G91` that an earlier request set since then stays in force: the service
repeats it right behind these two. The installed macros that move and the start
of a job therefore set their own mode. A job also clears the home offset of the
job before it, before it homes. Before a queued `G0` or `G1` moves an axis
without a known position, the service adds `G28` for it. X and Y home only
after `G28 Z` has lowered the plate, unless it is already down, and they do not
move while the position of the plate is unknown. A queued `G28` that does not
name Z gets the same `G28 Z` in front, also one without an axis, because the
controller then starts all three axes together. If `G28` names Z, the
controller itself homes Z first. The macros and the start of a job therefore
send `G28 X Y Z`. A move that would leave X 0 to 223, Y 0 to 220 or Z 0 to 207
mm ends at the end of that axis instead. These rules also hold for macros, but
the leveling macros start with their own homing. A controller restart while a
manual queue or a print runs latches a `serial` error. The acceptance reply has
`"homesFirst":"yes"` if the service added homing and `"shortened":"yes"` if it
shortened a move. `PUT` and `POST /api/v1/printer/heads/0/position` pass them
on as the booleans `homes_first` and `shortened`. The service refuses a manual
queue or macro with a command that this cannot follow: arcs (`G2`, `G3`), `G92`
with X, Y or Z, `G28` with a number other than 0, `M206`, `M12000`, `M12001`,
`M12004`, and G codes that Connect does not have, except `G4` and `G21`, which
do nothing.

Manual motion and macros are rejected while a print or its lifecycle cleanup
owns execution. Single heater, fan and light adjustments remain available
outside manual queues and pause/resume/cleanup transitions. A heater held by a
print heat wait, including a wait saved across Pause, rejects target changes
until that wait is satisfied. Pause also holds the nozzle off while paused,
except for a [material change](#material-change-during-a-pause).
Pause and Resume require an active print. Pause also needs a nozzle target that
Resume can return to. A file that homes or waits for the plate first has none
yet, and Resume counts as preparing until the print goes on. Pause then returns `"status":"preparing"` and changes nothing. The same
request works later, so both HTTP routes answer it with 409 and a message. A
lost reply is not a refusal, the print may pause. The REST route then answers
as for any other failure, with 503 and `Failed to pause print`, and the
Cura-compatible route
[with 200 and a warning](CURA_INTEGRATION.md#upload-and-start-flow). After
either, look at the job status before another request. Once the job has had a
nozzle target, Pause also works
in a later wait for the plate with the nozzle off. The optional status flag
`pauseUnavailable=true` reports a refusal in advance, so that clients can disable
Pause. A missing flag gives no assurance that Pause
will be accepted. Pause has a 60-second deadline
for pending work, `M400` and a fresh `M114` report and ACK. If that report
matches the homed position the service has followed, the head
[lifts and parks](evidence/PAUSE_PARK_2026-12-23.md) within another
60 seconds. Otherwise it stays where it is, and turning the nozzle off there
has its own 60 seconds after a report that does not match. The nozzle is off
in both cases before the state is Paused.
Resume requires a matching position and a valid positive saved nozzle target.
A missing, zero or invalid target returns `no valid saved nozzle target. Use Stop.`
and leaves the job paused with position monitoring active. Only Stop can end
that pause. While paused, the optional status flag `resumeNeedsStop=true`
reports this condition. The live nozzle target is zero in both kinds of
pause. A missing flag gives no assurance that Resume will be accepted.
A changed position faults the job, including when detected by
Resume itself. An accepted Resume enters Preparing. Reheating must be
confirmed within ten minutes. If the nozzle is still too cold then, the job
ends like a Stop with the error `nozzle_timeout`. If it is hot but the
controller did not confirm it, the job ends with a fault. After the reheat a
parked head has 60 seconds to return and confirm the saved position before the
job continues.
Preparation and in-file heater prerequisites survive Pause, and a pause
during either holds in place.

If Pause interrupted a plate wait, Resume's ten minutes start when the plate is
ready. Until then the plate has what is left of its
[own limit](FAULT_POLICY.md#heating-time-limits).

The touchscreen and API each suppress duplicate Stop requests for up to
three seconds. Web Stop and cluster PUT Stop share the API window. Expiry
allows another explicit request even if the print still appears active.
It sends nothing automatically. If abort cleanup is already pending,
printsvc acknowledges the repeat without restarting cleanup or its deadline.

Print ABORT stops host submission, retires outstanding packets without
replay, then queues Connect's `M401`, heater/fan shutdown, drain, default
modes and motor release. During the moves at the end of a job, `G1 E0` before
the motor release feeds back what those moves have retracted and not yet
returned. Each command waits for the previous ACK. The
60-second deadline respects an earlier pending Pause deadline. Timeout
or loss of sequence during cleanup leaves the service in error. Physical
stop and cooling require separate observation.

Leveling and material send `CANCEL_MANUAL<{"operation":"<id>"}` to cancel
the operation they admitted. The print service checks the token against the
active operation before stopping work. General print controls still use ABORT.
Manual cancellation stops further submission and queues Connect's `M401`, restores
coordinate/extruder modes, turns heaters off and drains. It keeps the motors enabled. A new leveling run starts with its homing step.
Manual cancellation reaches CANCELLED only after the cleanup drains within the
operation deadline. If serial is unavailable, recovery discards outstanding work,
the controller requests a resend of commands submitted before the cancel, or the
deadline expires, host work stops and the service reports an error.
`M401` is an ordinary queued Connect command, so cancellation acceptance is not
an immediate physical-stop guarantee.

### Material change during a pause

While a job is Paused, the service takes the material actions `set`, `load`,
`unload` and `finish`. It refuses `feed`, `retract`, raw G-code and other
macros as before. The optional status number `changeTarget` tells that a change
is possible, and it is the lowest nozzle target for one: the saved target of the
job, because its material is still in the nozzle. Without this field the service
refuses the change:

| Reply | Reason |
| --- | --- |
| `print head is not parked` | Pause held in place, so the nozzle can be over the part. |
| `no valid saved nozzle target. Use Stop.` | Resume would be refused too. |
| `target below the one of the print` | The `set` is lower than `changeTarget`. |

The first `set` opens the change. The part is on the plate, so nothing homes.
From the park position the plate goes straight down to Z205, then the head goes
to the front center, X105 Y0. `M114` has to confirm that place before the nozzle
heats. It stays there, and all filament moves happen there. The plate keeps its
target. `load` and `unload` run as described above, but a load does not end with
its own 2 mm retract.

A finished or shortened load, `set` with target 0, `CANCEL_MANUAL`, a lost
temperature and the heat limit all end the change with the same commands.
`CANCEL_MANUAL` with the ID of the last operation also does so if that operation has
just completed, because the nozzle is hot then:

1. `M401`, if a filament move could still run.
2. `M221` with the flow of the job.
3. After a load, `G1 E-…` with the distance that the filament was pulled back at
   the end of Pause. That is 16.5 mm, plus what the job itself had retracted.
4. `M104 S0`, `M203 E` with the feeder limit of the job, `G92 E` with the
   extruder position at the end of Pause, and `M400`.

`M114` then has to match. So the controller is in the state in which Pause left
it, and the new filament is as far from the tip of the nozzle as the old one was.
Resume is the same with and without a change: it heats to the target of the job
and feeds back what Pause retracted.

The print stays Paused all the time. `manualState` becomes complete, cancelled or
failed when the end is confirmed. Resume waits for the end of the change, and then for
the person at the printer:

| `status` | `message` | Reason |
| --- | --- | --- |
| `changing` | `material change in progress` | The change is still open, or its end is not confirmed yet. |
| `changing` | `no material loaded` | An unload, or a load that did not end. `needsLoad=true` reports it from the first move until a load is complete. |
| `material` | `loaded material not confirmed` | A change was opened in this pause, and the settings do not count the selected material as loaded. |

The last rule also applies if the feeder has not moved, because somebody can have
changed the filament by hand at the hot nozzle. The service reads the settings again
at each Resume, within 1.5 seconds, and a failed read confirms nothing. A client
confirms the material as after any other load, with `deneb_settings_confirm_load`.
Only `material` asks for that. The touchscreen then opens its question about the loaded
material. In all three cases nothing has changed, and both HTTP routes answer with 409
and a message.

Stop ends the print at any time. A command that gets lost goes out again, and the
change goes on. If a command of the change is not
confirmed within 60 seconds, or the head is not where it should be, the job ends
with a `serial` fault, as in Pause. If the service restarts, the job is lost. The new
one first turns the heaters off and ends a running move, as at every start. The plate
is still occupied, so no material action moves or heats after that.

Thirty minutes after the last filament move the change ends by itself, with a
`heatOffId`. The print stays Paused.

UI/Web readiness expires after five seconds without a status publication.
Expiration retains the last observation for display but marks it disconnected;
it never manufactures a print-completed event or a manual-operation result. An
awaited operation stays cancellable by its token until status returns or the
operation deadline passes. Fault handling is described in
[FAULT_POLICY.md](FAULT_POLICY.md).
