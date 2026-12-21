---
title: Cura technical guide
kicker: "05 // Technical Reference"
subtitle: "mDNS advertisement, cluster REST endpoints, streaming .ufp extraction, plugin packaging, and open work for UltiMaker Cura 5.13 integration."
badge: "REST · mDNS · UFP"
badgeType: info
audience: "Developers & integrators"
artifact: "deneb-mdns + deneb-api"
weight: 150
---

For plugin installation and adding your printer in Cura, start with
[Cura plugin setup](/docs/cura/). This article covers package building,
network discovery, API behavior, and development limitations.

Deneb now has a Cura local-network compatibility layer for the UltiMaker 2+
Connect. It is implemented as a small Deneb web/API runtime on the printer plus
a Cura plugin that teaches Cura how to map Deneb's advertised network machine
id back to Cura's stock UM2+ Connect profile.

For controller-command differences and non-Cura profile requirements, see
[slicer compatibility](/docs/slicer-compatibility/).

<div class="deneb-arch-flow" aria-label="Cura discovery and print upload pipeline">
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">01 · Announce</span>
    <span class="deneb-arch-node-title">deneb-mdns</span>
    <span class="deneb-arch-node-desc">Broadcasts <code>_ultimaker._tcp.local.</code> with <code>machine=deneb_um2c</code> and <code>firmware_version=4.0.0</code>.</span>
  </div>
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">02 · Map Profile</span>
    <span class="deneb-arch-node-title">Cura Plugin</span>
    <span class="deneb-arch-node-desc">Maps <code>deneb_um2c</code> back to Cura's stock <code>ultimaker2_plus_connect</code> materials and presets.</span>
  </div>
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">03 · Stream &amp; Extract</span>
    <span class="deneb-arch-node-title">deneb-api</span>
    <span class="deneb-arch-node-desc">Streams multipart <code>.ufp</code> uploads and validates <code>3D/model.gcode</code> headers and bounds.</span>
  </div>
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">04 · Print</span>
    <span class="deneb-arch-node-title">deneb-printsvc</span>
    <span class="deneb-arch-node-desc">Holds material/nozzle conflicts for confirmation or starts jobs via native <code>JOB</code> command.</span>
  </div>
</div>

## Components

<div class="deneb-mini-grid">
  <div class="deneb-mini-card">
    <h3><code>deneb-mdns</code></h3>
    <p>Advertises <code>_ultimaker._tcp.local.</code> with Cura-compatible TXT fields for LAN discovery.</p>
  </div>
  <div class="deneb-mini-card">
    <h3><code>deneb-api</code></h3>
    <p>Serves UltiMaker REST API v1 and single-printer <code>/cluster-api/v1/</code> endpoints that Cura polls.</p>
  </div>
  <div class="deneb-mini-card">
    <h3>Desktop Cura plugin</h3>
    <p>Source under <code>cura/plugins/DenebUM2CNetworkPrinting</code>, packaged with <code>tools/build-cura-plugin.sh</code>.</p>
  </div>
  <div class="deneb-mini-card">
    <h3><code>cura-plugin</code> release</h3>
    <p>Rolling <a href="https://github.com/jatmn/Deneb/releases/tag/cura-plugin" target="_blank" rel="noopener noreferrer">GitHub release</a> publishing the <code>.curapackage</code> and its SHA-256 checksum file. It is the only current Deneb download. The retired get-started image is kept only as a developer pre-release and is not rebuilt.</p>
  </div>
</div>

## Discovery Model

<div class="deneb-cred-strip" aria-label="Advertised mDNS TXT metadata">
  <div class="deneb-cred-cell">
    <span class="deneb-cred-label">Service</span>
    <span class="deneb-cred-val">_ultimaker._tcp.local.</span>
  </div>
  <div class="deneb-cred-cell">
    <span class="deneb-cred-label">Machine ID</span>
    <span class="deneb-cred-val">deneb_um2c</span>
  </div>
  <div class="deneb-cred-cell">
    <span class="deneb-cred-label">Advertised FW</span>
    <span class="deneb-cred-val">4.0.0 (Cura floor)</span>
  </div>
  <div class="deneb-cred-cell">
    <span class="deneb-cred-label">Real version API</span>
    <span class="deneb-cred-val">/api/v1/deneb/version</span>
  </div>
</div>

Deneb advertises the printer with `type=printer`, `machine=deneb_um2c`, a
`name` formatted as `<configured printer name> (Deneb UM2C)`, and a
Cura-compatible `firmware_version`. Cura rejects local-network devices whose
advertised firmware version is older than `4.0.0`, so Deneb defaults the mDNS
firmware TXT value to `4.0.0`. The real Deneb build version remains available
from `GET /api/v1/deneb/version`. Current builds are test builds and
report `0.0.0-test+` and the first 12 digits of the commit, with `.dirty`
for a build from a checkout with changes. A release will report
`MAJOR.MINOR.PATCH`, such as `1.2.3`. The
touchscreen About screen, `GET /api/v1/system/firmware` and the image file
`/etc/deneb/version` show the same string.

Cura maps local-network machines by advertised machine/BOM metadata. The stock
UM2+ Connect Cura definition is network-capable but does not currently expose a
BOM value that Deneb can advertise directly. The Deneb plugin maps
`deneb_um2c` to Cura's stock `ultimaker2_plus_connect` machine so existing UM2+
Connect materials, variants, quality profiles, and printer presets are reused.

Do not patch Cura's bundled resources or copy definition files into Cura's user
profile directly.

## Printer API Surface

### Cluster API v1 (polled by Cura 5.13)

The printer snapshot includes the current recognized controller fault
(ER201–ER211) for Cura and Digital Factory. The code, short description
and severity identify the stop without sending the controller log. The
timestamp counts seconds since boot when Deneb first observed the fault.
The ID stays the same while that fault remains active. A lost connection
also clears the report, so an empty list alone does not mean the printer
is ready.

| Method | Endpoint | Purpose |
| --- | --- | --- |
| <span class="deneb-method deneb-method-get">GET</span> | `/cluster-api/v1/materials` | List built-in and available saved profiles. A write-protected microSD card shows only built-ins. |
| <span class="deneb-method deneb-method-post">POST</span> | `/cluster-api/v1/materials` | Save a validated material profile to the approved microSD card on the full development image. |
| <span class="deneb-method deneb-method-get">GET</span> | `/cluster-api/v1/printers` | Single-printer status snapshot for Cura Monitor |
| <span class="deneb-method deneb-method-get">GET</span> | `/cluster-api/v1/print_jobs` | Active and pending cluster print jobs |
| <span class="deneb-method deneb-method-post">POST</span> | `/cluster-api/v1/print_jobs` | Stream `.ufp` upload and register print job |
| <span class="deneb-method deneb-method-post">POST</span> | `/cluster-api/v1/print_jobs/` | Trailing-slash alias for job submission |
| <span class="deneb-method deneb-method-put">PUT</span> | `/cluster-api/v1/print_jobs/{uuid}/action` | Continue or cancel the matching queued job, or pause, resume, or abort the matching active job |
| <span class="deneb-method deneb-method-delete">DELETE</span> | `/cluster-api/v1/print_jobs/{uuid}` | Abort the matching active job or, when idle, clear the matching queue entry |
| <span class="deneb-method deneb-method-get">GET</span> | `/cluster-api/v1/print_jobs/{uuid}/preview_image` | Cura Monitor thumbnail for the matching queued or active local Cura upload. Also available as `/preview`. Returns a 116×116 BMP or HTTP 404 when unavailable. |

When Deneb asks you to remove a print, Cura and Digital Factory continue to
show the printer as `printing`. The cluster job shows `wait_cleanup` if Deneb
observed that job and can still identify it. After a restart, the job list
can be empty while the plate still needs inspection. Remove the print and
confirm on the touchscreen. Remote job controls cannot clear the plate.

Cura 5.13 uses the timer to distinguish **Aborted** from **Finished** while
it asks you to remove the print. For a stopped job with no estimate or an
expired estimate, the cluster response shows one second left so Cura
displays **Aborted**. No printing time remains. Check the plate before
confirming removal.

### UM API v1-shaped Web Endpoints

| Method | Endpoint | Purpose |
| --- | --- | --- |
| <span class="deneb-method deneb-method-get">GET</span> | `/api/v1/deneb/version` | Real Deneb firmware build version |
| <span class="deneb-method deneb-method-get">GET</span> | `/api/v1/print_job` | Current print job metadata |
| <span class="deneb-method deneb-method-post">POST</span> | `/api/v1/printer/validate_header` | Check G-code header fields, build volume and loaded profile |
| <span class="deneb-method deneb-method-post">POST</span> | `/api/v1/print_job` | Upload and start a local job |
| <span class="deneb-method deneb-method-put">PUT</span> | `/api/v1/print_job/state` | Pause, resume, or abort via Web UI |
| <span class="deneb-method deneb-method-get">GET</span> | `/api/v1/materials` | Installed/catalog material metadata |

On the full developer image, `GET /api/v1/printer` and
`GET /api/v1/printer/heads/0/extruders/0/active_material` report the
material selected on the printer. The default is Generic PLA. Both
`GUID` and `guid` are empty if the identifier is unknown. Check the
spool yourself. Deneb cannot measure how much filament is left
(`length_remaining` is `-1`).

<div class="deneb-callout deneb-callout-warn">
  <p class="deneb-callout-title">Authentication boundary</p>
  <p>Stock Cura sends print jobs and job controls without Deneb credentials. The Deneb Web UI and UM API v1 write endpoints follow the printer's access settings.</p>
  <p>Stock Cura can save material profiles over HTTP without signing in. Anyone who can reach the printer can add or update profiles, even with a Web UI password. Use a trusted local network. Uploads cannot approve a card. The RAM preview stays read-only.</p>
</div>

For a header check, send one `file` field as `application/x-www-form-urlencoded`
over HTTPS with the usual `X-Deneb-Request: 1` header. Send only the plain
UTF-8 G-code header, up to 100 lines and 4095 bytes for the encoded form.
Include the Griffin 0.1 or UltiGCode flavor and all six print bounds.
Multipart uploads, compressed files and UFP archives are unsupported here.

An empty JSON array means the declared header passed. Check each returned
`ERROR` before printing and compare any `WARNING` with the loaded material
and nozzle. This check does not inspect toolpath moves, queue a job or start
the printer.

Uploads require an approved writable card. A missing, changed or
write-protected card returns HTTP 503 on upload.

When listing profiles on a write-protected card, the development image returns
`X-Deneb-Material-Catalog: stock-only`. Saved profiles stay on the card
and reappear once Deneb can use the approved volume again. A missing card
also leaves built-ins available. If an inserted card is awaiting approval,
too small, busy or lacks a usable volume, the request returns HTTP 503.
Catalog read errors also return HTTP 503.

An interrupted import can leave a hidden `.import-<pid>-<slot>` file in
`deneb-materials`. Deneb keeps these files because the name alone cannot
prove who created them. They use card space but do not count toward the
256-entry catalog limit. If all 64 temporary names for a process are in
use, imports fail. With the printer off, back up the card before removing
any files you have identified as abandoned imports.

## Upload And Start Flow

For Cura cluster uploads, Deneb streams the multipart upload through `deneb-api`
instead of buffering whole jobs in RAM. A pending-job metadata file at
`/tmp/deneb-cluster-print-job.json` keeps the job visible while Deneb validates
metadata, waits for conflict confirmation, prepares, and preheats.

Current Cura sends UM2+ Connect jobs as `.ufp` archives. The installed
image includes BusyBox `unzip` with ZIP central-directory support. Deneb
streams only `3D/model.gcode` before native registration so material/nozzle headers and
model build-volume bounds are validated before the upload is copied into
Deneb spool storage, written as pending metadata, or allowed to start motion. A 2026-06-14 Cura 5.13 local-network test on
package `ff49e86b` proved this path for material-mismatch prompt, Cancel,
Continue/start, completion, pause/resume, cancel/abort back to idle, and pending
mismatch recovery after UI/API/print-service restarts. The first pre-fix
Cura-local `.ufp` upload is retained as negative evidence: the raw archive
reached native print registration and produced a Marlin payload ASCII error.

Upload registration, conflict continue/cancel, and pending-job cancel now use
native Deneb code paths. `deneb-api` assigns a native pending-job tracker,
writes Cura-visible pending metadata from UCI/file hints, leaves material/nozzle
conflicts waiting for user confirmation, and starts no-conflict jobs with a
native `JOB` command. The native `deneb-printsvc` milestone still owns the final
driver-side replacement and live validation of this flow.

In the full print service under development, Cura can report a successful
upload while Deneb is still checking the file. If the file fails the
check, the printer returns to idle and removes that job from the queue.
Check the reported error, correct the file and upload it again. The print
service also clears completed jobs even if the Web UI misses the end of
the print.

### When a job still appears pending after Continue or Cancel

The print service can accept **Continue** or confirm idle for **Cancel**
even if the cluster API cannot update the queue file. In that case the
action endpoint returns HTTP 200 with
`Command accepted. Check job status. Do not retry.` Check the printer’s
actual state before taking further action. Acceptance alone does not confirm
that printing has started or stopped.

If the reply to **Continue** is lost or the action was already claimed, the
API returns HTTP 200 with `Command unconfirmed. Check job status. Do not retry.`
The touchscreen shows **Unconfirmed. Check job status.** The printer may
already have acted. Check its actual state before making another choice.

The touchscreen and API block a second **Continue** for the same job,
even when the printer appears idle. If **Cancel** passed the idle check
but cleanup failed, both actions stay blocked. An explicit refusal
because a previous check is still stopping leaves
**Continue** available once that check exits. A file that fails validation
must be corrected and uploaded again.

If the print service itself restarts during a print, a queued entry may
remain even after the service reports idle. Deneb keeps the claim to
avoid starting the job twice. Check the printer and the job outcome
before using the same recovery steps as for an unconfirmed **Continue**.

If no print starts, wait for the original request to settle and verify
that the printer is idle. You can then choose **Cancel** on the matching
touchscreen prompt or in Cura. Deneb asks the print service to confirm
idle before removing the queued job. A busy reply returns HTTP 409.
A missing reply returns HTTP 503. Both leave the entry queued. Check
the printer and refresh the job list before trying again.

A local client can also clear a queued job with
`DELETE /cluster-api/v1/print_jobs/{uuid}`. **Both Cura Cancel and DELETE
abort a matching active print.** Never automate a retry or use either
while the job status is uncertain.

Use the UUID from the upload reply or the cluster job list. Deneb assigns
one if the upload has no usable job ID. Give each new job a distinct ID.
Both routes return HTTP 409 for a placeholder or a different job's UUID.
Refresh the job list and verify the intended job before acting again.

If Cura reports `Missing queue tracker`, Deneb could not read the job
tracker from the queue file. This can happen with an empty or truncated
file. The cluster API blocks **Resume** along with **Continue**, **Print**,
**Force** and **Start**. For a paused print, verify the active job and
use **Resume** in the Web UI. This leaves the damaged queue entry in place.

If an active **Cancel** or **Stop** is accepted but the queue cannot be cleared, the
touchscreen and Web UI warn that the job is still queued. Check the
printer and queue before taking further action. Do not retry the command
just because the queue entry remains visible.

Web and cluster **Stop** share a three-second window in which Deneb
suppresses duplicate requests for the same job. After that, another
**Stop** can reach the print service even if the job still appears active.
Deneb does not retry automatically. An accepted request does not confirm
that shutdown has finished. Do not use DELETE to retry **Stop**.

Digital Factory receives a failed action response for an unconfirmed
result. The bridge reports success only for an explicit local OK and
does not automatically repeat an action. Check the printer even when the
remote client reports failure, since the command may have been accepted.

## Cura Plugin Build

Operators download the built package from the
[Cura plugin release](https://github.com/jatmn/Deneb/releases/tag/cura-plugin):
`DenebUM2CNetworkPrinting.curapackage` and
`DenebUM2CNetworkPrinting.curapackage.sha256`. That release updates on `main`
when the plugin sources, `tools/build-cura-plugin.sh`, or
`.github/workflows/cura-plugin.yml` change. It is a desktop plugin, not printer firmware.

The steps below rebuild the same package from source. No printer firmware
build is needed.

On a computer with Git, `bash`, and `zip` installed (Linux, macOS, or WSL on
Windows), clone the repository if you do not already have it:

```sh
git clone https://github.com/jatmn/Deneb.git
cd Deneb
```

If you already have a checkout, open a terminal in that folder instead.
Build the plugin package from the repository root:

```sh
bash tools/build-cura-plugin.sh
```

The output is `dist/DenebUM2CNetworkPrinting.curapackage`. Copy that file to
the computer running Cura, then follow
[Install the plugin](/docs/cura/#2-install-the-plugin). No printer firmware
build is needed to create this Cura package.

## Open work

Known gaps in printing from Cura. They are finished after the Deneb image
rollout; see [progress](/docs/quick-start/#progress).

- Validate broader failure modes against current Cura builds on real hardware.
  Discovery, upload, material-mismatch prompt, Cancel, Continue/start,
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
- Confirm local-storage and USB-removal-safe behavior for uploaded jobs.
- Add free-space and failure-mode validation around uploads.
- Keep client adapters (`ui/`, `web/`) aligned with the shared `common/print/`
  and `deneb-printsvc` ownership boundaries enforced by
  `deneb-printsvc-integration-audit`, and retire remaining pending-job file
  shims once a single native state API replaces them.
- Keep cluster API compatibility tests in sync with Cura behavior rather than
  only with static endpoint assumptions.
