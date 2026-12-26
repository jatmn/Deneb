# Deneb Cura Integration

Operator Cura setup: https://deneb3d.dev/docs/cura/

Deneb now has a Cura local-network compatibility layer for the UltiMaker 2+
Connect. It is implemented as a small Deneb web/API runtime on the printer plus
a Cura plugin that teaches Cura how to map Deneb's advertised network machine
id back to Cura's stock UM2+ Connect profile.

For controller-command differences and non-Cura profile requirements, see
[SLICER_COMPATIBILITY.md](SLICER_COMPATIBILITY.md).

## Components

- `deneb-mdns` advertises `_ultimaker._tcp.local.` with Cura-compatible TXT
  fields.
- `deneb-api` serves the UltiMaker REST API v1-shaped endpoints and the
  single-printer `/cluster-api/v1/` endpoints Cura polls.
- `cura/plugins/DenebUM2CNetworkPrinting` is the Cura plugin package source.
- `tools/build-cura-plugin.sh` builds `dist/DenebUM2CNetworkPrinting.curapackage`.
- The rolling [`cura-plugin` release](https://github.com/jatmn/Deneb/releases/tag/cura-plugin) publishes that built package.

## Discovery Model

Deneb advertises the printer with `type=printer`, `machine=deneb_um2c`, a
`name` formatted as `<configured printer name> (Deneb UM2C)`, and a
Cura-compatible `firmware_version`. Cura rejects local-network devices whose
advertised firmware version is older than `4.0.0`, so Deneb defaults the mDNS
firmware TXT value to `4.0.0`.

Discovery needs multicast, which guest networks, VPNs and some access points
block. **Add printer by IP** in Cura then reads `GET /api/v1/system` over plain
HTTP. That answer carries the default machine and version, from
[`cura_identity.h`](../web/src/cura_identity.h). Discovery announces the same two
unless [`deneb.mdns` settings](WEB_UI.md#configuration) replace them. Cura expects
`firmware` as text there and stops with a crash report if it is an object. The
Deneb plugin is needed for both ways.

Cura keeps the first address it finds for a printer until the printer leaves its
list. After the printer loses an announced address, `deneb-mdns` stays silent for
40 seconds. By then Cura has dropped the dead connection. The service then sends
an mDNS goodbye for the old address, announces the new one two seconds later, and
Cura connects again by itself. An earlier goodbye would leave the dead connection
in place. While the printer still has the old address, for example when Ethernet
joins Wi-Fi, the new one is announced at once and no goodbye follows.

Cura has to be restarted in two cases. The printer restarted with another
address, so the service no longer knows the old one. Or Cura used an address that
went away after a second one was announced: a goodbye would then close the
connection of every Cura that uses the second one. A printer that was added by IP
keeps its old address in Cura.

The real Deneb build version remains available from:

- `GET /api/v1/deneb/version`
- `GET /api/v1/system/firmware`

Cura maps local-network machines by advertised machine/BOM metadata. The stock
UM2+ Connect Cura definition is network-capable but does not currently expose a
BOM value that Deneb can advertise directly. The Deneb plugin maps
`deneb_um2c` to Cura's stock `ultimaker2_plus_connect` machine so existing UM2+
Connect materials, variants, quality profiles, and printer presets are reused.

Do not patch Cura's bundled resources or copy definition files into Cura's user
profile directly.

## Printer API Surface

Deneb implements the cluster endpoints that Cura uses for monitor, upload and
print-job actions. [Desktop Cura 5.14.1](evidence/CURA_DESKTOP_2026-12-25.md) was tested with an
emulated printer, and 5.13 with a printer:

- `GET /cluster-api/v1/materials` returns the 83 built-in materials and the
  profiles on the card, so only materials that the printer knows by name and
  can offer in Set Material. A saved profile that is newer than a built-in one
  reports its own version, and its print temperature counts. On a write-protected
  card the answer is built-ins only, with `X-Deneb-Material-Catalog: stock-only`. A missing
  card leaves built-ins available. An unapproved, busy or unusable card
  or a failed catalog read returns HTTP 503.
- `POST /cluster-api/v1/materials` accepts stock Cura uploads without a
  Web session, including over HTTP on a password-protected printer. The
  full image saves the validated profile to an already approved microSD
  card. Cura sends its other profiles once, about 200 at the first
  connection. The printer keeps the print temperature of each. A profile for
  1.75 mm filament is kept by its GUID only, so that Cura does not send it
  again, and cannot be selected. A missing, changed or read-only card returns HTTP 503. Providing
  an invalid Bearer token still fails. The RAM preview stays read-only.
- `GET /cluster-api/v1/printers`
- `GET /cluster-api/v1/print_jobs`
- `POST /cluster-api/v1/print_jobs`
- `POST /cluster-api/v1/print_jobs/`
- `PUT /cluster-api/v1/print_jobs/{uuid}/action`
- `PUT /cluster-api/v1/print_jobs/{uuid}` with `{"force": true}`, Cura's **Override**
- `DELETE /cluster-api/v1/print_jobs/{uuid}`
- `GET /cluster-api/v1/print_jobs/{uuid}/preview_image` (also `/preview`)
  returns the current local Cura UFP thumbnail as a 116×116 RGB565 bitmap.
  The API keeps one preview in memory. A missing image, stale UUID or API
  restart gives HTTP 404. The read is public like the cluster job list.

The UM API v1-shaped web endpoints also include:

- `POST /api/v1/print_job`
- `PUT /api/v1/print_job/state`
- `GET /api/v1/print_job`
- `GET /api/v1/materials`

The printer root, extruder list, single extruder and
`GET /api/v1/printer/heads/0/extruders/0/active_material` report the same
configured material as the cluster snapshot. The `GUID` and `guid` fields
are empty for an unknown identifier. A missing setting defaults to
Generic PLA. Remaining length is unknown (`length_remaining` is `-1`).

Cluster material uploads, print-job uploads and job control remain unauthenticated for stock Cura
compatibility because current Cura does not send Deneb web-session credentials
on these cluster write requests. The Deneb web UI and UM API v1 write endpoints
remain protected by Open Access or Deneb auth.

**Manage in browser** and **Manage printer** on Cura's Monitor page open
`/print_jobs` and `/printers` on the printer. The installed image leads them to
**Jobs** and **Status** in the Web UI. Both buttons open `/print_jobs` if the
[`deneb.mdns.firmware` setting](WEB_UI.md#configuration) announces `7.0.2` or later.

## Upload And Start Flow

For Cura cluster uploads, Deneb streams the multipart upload through `deneb-api`
instead of buffering whole jobs in RAM. A pending-job metadata file at
`/tmp/deneb-cluster-print-job.json` keeps the job visible while Deneb validates
metadata, waits for conflict confirmation, prepares, and preheats.

An active job is `pre_print` in the cluster job list for as long as Pause is not
possible. That is so at the start, until the file has set a nozzle temperature,
and after Resume, until the print goes on. A later wait for the bed can be
paused, so it stays `printing`. While the head parks, the job is `pausing`. Cura
then shows **Preparing...** or **Pausing...** and offers no Pause. It would offer
it for `printing` and not show the refusal. The `/api/v1/` job routes answer
`printing` during both.

Current Cura sends UM2+ Connect jobs as `.ufp` archives. Deneb extracts
`3D/model.gcode` before native registration so material/nozzle headers and
model build-volume bounds are validated before the upload is copied into
Deneb spool storage, written as pending metadata, or allowed to start motion.
The size comes from the `PRINT.SIZE` lines of the header and must stay within
223 x 220 x 205 mm, the same limits as in UltiMaker's software. Cura counts moves
too: a Z hop, or the 5 mm raise at the end of a one-at-a-time print, can put a
part of almost full height over the limit. A 2026-06-14 Cura 5.13 local-network test on
package `ff49e86b` proved this path for material-mismatch prompt, Cancel,
Continue/start, completion, pause/resume, cancel/abort back to idle, and pending
mismatch recovery after UI/API/print-service restarts. The first pre-fix
Cura-local `.ufp` upload is retained as negative evidence: the raw archive
reached native print registration and produced a Marlin payload ASCII error.

An upload name must end in `.gcode` (at most 127 bytes) or `.ufp` (at most 125
bytes), must not start with a dot and can only have visible UTF-8 text. The API
answers HTTP `400` to any other name: the saved file lists would not show the
file, so nobody could print it again or delete it.

When the new job has the same G-code filename as a saved print, the API
exchanges the two files atomically. The old copy stays in private staging
until registration returns. A definite rejection restores it. If storage
prevents restoration, the API reports a cleanup failure and keeps the old
copy as `previous` in its hidden staging folder, which later cleanup leaves
alone. If the card refuses that rename too, a later upload can remove the
copy, and the complete new file keeps the name. An accepted or unconfirmed
start keeps the new file in place because the print service may still need
to open it. A duplicate pending upload never reaches the exchange.

The new file is synced before the exchange. If the API or the power stops
at any step, the name keeps the old or the new file, complete, and the
[next upload removes the leftover](WEB_UI.md#first-class-product-requirements).
A FAT card has no atomic exchange, so neither holds there: a power cut in
that moment can damage the saved print, and the leftover stays.

Upload registration, conflict continue/cancel, and pending-job cancel now use
native Deneb code paths. `deneb-api` assigns a native pending-job tracker,
writes Cura-visible pending metadata from UCI/file hints, leaves material/nozzle
conflicts waiting for user confirmation, and starts no-conflict jobs with a
native `JOB` command. The native `deneb-printsvc` milestone still owns the final
driver-side replacement and live validation of this flow.

A material selected in Set Material is what `printers` reports, so that Cura
can match a job with the printer before the filament is changed. It does not
count for the start of a print until a person confirms that it is loaded:
with **Done** after a load, with **Already in the nozzle**, or by continuing a
job that needs it. **Load** and **Unload** on the touchscreen end that
confirmation before the filament moves, and the print service refuses both
without that record. If nothing else was selected before a load, **Done** counts
only as the answer to a question that names the selected material. A job that
names no material starts as before. Without a confirmation the job waits and
names the loaded material as unknown, with an empty `origin_id` in the material change. Nothing counts as
loaded while the settings cannot be read.
`deneb_print_profile_read_materials` owns this rule for uploads, saved jobs, USB
files and `validate_header`. It takes the selection and its confirmation from
one read, and a save that depends on them reads them under the lock of all
writers. A GUID matches in upper or lower case.

**Override** in Cura's **Configuration Changes** dialog is the same choice as
Continue. On the local network Cura puts `{"force": true}` on the job, the cloud
sends the action `force`. The local form starts a job that waits for this choice
and nothing else: it never resumes a paused print. Cura does not show a refusal.

When the backend accepts Continue or confirms idle for Cancel but the queue file
cannot be updated, the action endpoint returns HTTP 200 with the message
`Command accepted. Check job status. Do not retry.` This acknowledges
receipt only. The API and touchscreen share a nonblocking claim on a
pending record. A previously accepted Continue blocks another start but
still permits Cancel. An accepted Cancel blocks both actions. Clearing the
queue or registering a new job resets the guard. It survives a client
restart while the queue and its lock file remain. An accepted active Stop
with a queue cleanup failure also returns HTTP 200 with a warning. Check
the actual printer state before taking further action.

A missing or invalid reply after Continue, or an existing claim,
returns HTTP 200 with `Command unconfirmed. Check job status. Do not retry.`
The service may already have acted. The same guard prevents duplicate
actions. A pre-send failure or explicit rejection releases the claim.

If Continue is unconfirmed and no print starts, verify the outcome before
using Cancel. The touchscreen matches the displayed mismatch and Cura
matches the UUID under the queue lock. Both ask the service to confirm
idle with `CHECK_IDLE` before clearing the record. A busy reply returns
HTTP 409 and a lost confirmation returns HTTP 503. Either leaves the
record and any previous start claim intact. Check the printer and refresh
the job list before trying Cancel again.

An answer from one client counts for all of them. The touchscreen closes its
**Print mismatch** page within about a second when Cura, the Web UI or Digital
Factory has answered, or when another job has taken the place of this one.

`DELETE /cluster-api/v1/print_jobs/{uuid}` also checks idle for queued
jobs and returns an empty HTTP 204 on success. **Both cluster Cancel
and DELETE abort a matching active print.** Never automate a retry or
use either while the outcome is uncertain.

The Web API and cluster PUT share a three-second window for suppressing
duplicate Stop requests for the same job. A different UUID gets its own
Stop immediately. After the window ends, an explicit Stop reaches the
service even if the job still appears active. DELETE for a matching
active job sends a separate UUID-checked abort.

Use the job UUID from the upload reply or the cluster job list for both PUT
and DELETE. The API keeps a valid nonzero job instance UUID or assigns a
fresh UUID when one is missing or invalid. Clients must never reuse a job
instance UUID for a different job. A placeholder or mismatched UUID returns
HTTP 409. The API checks queue identity under the metadata lock. For active
commands, the print service rechecks the UUID before acting. Digital Factory
forwards its cluster job ID and reports failure if it cannot identify the job.

If the API cannot read a tracker from an existing queue file, including
an empty or truncated file, the cluster action endpoint returns HTTP 503
`Missing queue tracker` for Resume, Continue, Print, Force and Start,
even with a paused print. These actions share a route,
so the API cannot safely infer which job the caller meant. After verifying
the active job, use Resume in the Web UI. It uses the separate
`PUT /api/v1/print_job/state` endpoint and leaves the queue intact.
With no queue file, cluster Resume still targets the active job.

Digital Factory receives a failed action response for an unconfirmed
result. The bridge reports success only for an explicit local OK and
does not automatically repeat an action. Check the printer even when the
remote client reports failure, since the command may have been accepted.

## Cura Plugin Build

The published package is
[`DenebUM2CNetworkPrinting.curapackage`](https://github.com/jatmn/Deneb/releases/tag/cura-plugin),
with `DenebUM2CNetworkPrinting.curapackage.sha256` beside it. Rebuild that
same file from source:



```sh
bash tools/build-cura-plugin.sh
```

Install `dist/DenebUM2CNetworkPrinting.curapackage` through Cura's package
install flow, then restart Cura before testing discovery.

## Open Work

These are not the release blockers of the Deneb image; those are listed in
[PROJECT_STATUS.md](PROJECT_STATUS.md#known-defects-and-safety-blocks). This
is open work on printing from Cura. The roadmap places it in
[Phase 6, Part B](PLATFORM_MODERNIZATION_ROADMAP.md#part-b---denebs-own-features),
after the image rollout.

- Repeat the failure cases with desktop Cura on a printer: a refused upload, a
  full card and an upload aborted half way. [Cura 5.14.1 with an emulated
  printer](evidence/CURA_DESKTOP_2026-12-25.md) covers them (**HOST**), and
  [upload tests](../web/tests/test_storage_upload.c) cover free space and storage
  faults. Discovery, upload, material-mismatch prompt, Cancel, Continue/start,
  completion, pause/resume, cancel/abort back to idle, pending mismatch recovery
  after UI/API/print-service restarts, and package `9cdb5d6f` progress/time
  reporting are covered by the 2026-06-14 Cura 5.13 local-network runs.
- Native progress/time reporting is target-proven for package `9cdb5d6f`.
  Stock/S5 review found Griffin `TimeEstimator` reads G-code `TIME_ELAPSED`
  layer markers against metadata total time; native parses `TIME` /
  `PRINT.TIME`, starts active timing at the model layer boundary, compensates
  total time from `TIME_ELAPSED`, and publishes `Tleft` for UI/API progress.
  User-supervised target proof observed print start at 0% with reasonable
  progress and timer behavior.
- Pull out the USB drive during a print from it, and take out the microSD card
  during a print of an uploaded job, on a printer. Emulated runs cover the
  [USB drive](evidence/INSTALLED_IMAGE_EMULATION_2026-12-24.md) and the
  [card](evidence/CURA_DESKTOP_2026-12-25.md) (**HOST**).
- Keep client adapters (`ui/`, `web/`) aligned with the shared `common/print/`
  and `deneb-printsvc` ownership boundaries enforced in
  [PRINTSVC_INTEGRATION_AUDIT.md](PRINTSVC_INTEGRATION_AUDIT.md) and retire
  remaining pending-job file shims once a single native state API replaces them.
- Keep cluster API compatibility tests in sync with Cura behavior rather than
  only with static endpoint assumptions.
