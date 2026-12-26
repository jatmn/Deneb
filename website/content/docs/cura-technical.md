---
title: Cura technical guide
kicker: "05 // Technical Reference"
subtitle: "mDNS advertisement, cluster REST endpoints, streaming .ufp extraction, and building the Cura 5.13 plugin from source."
badge: "REST · mDNS · UFP"
badgeType: info
audience: "Developers & integrators"
artifact: "deneb-mdns + deneb-api"
weight: 150
---

Looking to install the plugin and add your printer? Start with [Cura plugin setup](/docs/cura/). For controller G-code rules and third-party slicers, see [Slicer compatibility](/docs/slicer-compatibility/).

<div class="deneb-arch-flow" aria-label="Cura discovery and print upload pipeline">
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">01 · Announce</span>
    <span class="deneb-arch-node-title">deneb-mdns</span>
    <span class="deneb-arch-node-desc">Broadcasts <code>_ultimaker._tcp.local.</code> with <code>machine=deneb_um2c</code> and <code>firmware_version=4.0.0</code>.</span>
  </div>
  <div class="deneb-arch-node">
    <span class="deneb-arch-node-step">02 · Map Profile</span>
    <span class="deneb-arch-node-title">Cura Plugin</span>
    <span class="deneb-arch-node-desc">Maps <code>deneb_um2c</code> to Cura's stock <code>ultimaker2_plus_connect</code> materials and presets.</span>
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
    <p>Rolling <a href="https://github.com/jatmn/Deneb/releases/tag/cura-plugin" target="_blank" rel="noopener noreferrer">GitHub release</a> publishing the <code>.curapackage</code> and SHA-256 checksum—the only current Deneb download.</p>
  </div>
</div>

## Discovery model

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

- Deneb advertises `type=printer`, `machine=deneb_um2c`, `name=<printer name> (Deneb UM2C)`, and `firmware_version=4.0.0` (Cura rejects local printers reporting firmware older than `4.0.0`).
- **Add printer by IP** reads `GET /api/v1/system` instead, over plain HTTP. It returns the same machine ID (`hardware.typeid`) and version (`firmware`), unless you changed the announced values in the `deneb.mdns` settings.
- The Deneb plugin maps `deneb_um2c` to Cura's built-in `ultimaker2_plus_connect` definition—do not patch Cura's bundled files directly.
- The real Deneb version is returned by `GET /api/v1/deneb/version`, `GET /api/v1/system/firmware`, `/etc/deneb/version`, and **About Deneb** (`0.0.0-test+<12-char-commit>` on test builds; `MAJOR.MINOR.PATCH` on releases).

## Printer API surface

### Cluster API v1 (polled by Cura 5.13)

| Method | Endpoint | Purpose |
| --- | --- | --- |
| <span class="deneb-method deneb-method-get">GET</span> | `/cluster-api/v1/materials` | List the materials that the printer knows: 83 built in, plus the saved profiles (`X-Deneb-Material-Catalog: stock-only` on a write-protected card; HTTP 503 if card is unapproved, busy, or unreadable) |
| <span class="deneb-method deneb-method-post">POST</span> | `/cluster-api/v1/materials` | Save a validated material profile (up to 128 KiB) with its print temperature to an approved writable microSD card; Cura sends each profile that the list lacks, about 200 at its first connection |
| <span class="deneb-method deneb-method-get">GET</span> | `/cluster-api/v1/printers` | Single-printer status snapshot (includes recognized ER201–ER211 faults; clears if link drops) |
| <span class="deneb-method deneb-method-get">GET</span> | `/cluster-api/v1/print_jobs` | Active and pending cluster print jobs |
| <span class="deneb-method deneb-method-post">POST</span> | `/cluster-api/v1/print_jobs` | Stream `.ufp` upload and register print job (trailing-slash `/print_jobs/` alias also accepted; HTTP `400` unless the name ends in `.gcode` (≤ 127 bytes) or `.ufp` (≤ 125 bytes), does not start with a dot and is visible UTF-8 text) |
| <span class="deneb-method deneb-method-put">PUT</span> | `/cluster-api/v1/print_jobs/{uuid}/action` | Continue/cancel matching queued job, or pause/resume/abort matching active job |
| <span class="deneb-method deneb-method-put">PUT</span> | `/cluster-api/v1/print_jobs/{uuid}` | Cura's **Override** (`{"force": true}`): start the matching queued job despite a nozzle or material mismatch |
| <span class="deneb-method deneb-method-delete">DELETE</span> | `/cluster-api/v1/print_jobs/{uuid}` | Clear matching queued job when idle, or **abort matching active print** |
| <span class="deneb-method deneb-method-get">GET</span> | `/cluster-api/v1/print_jobs/{uuid}/preview_image` | 116×116 BMP thumbnail for the matching queued/active Cura upload (alias: `/preview`; HTTP 404 when absent) |

- **Preparing and pausing:** Cura shows **Preparing...** (`pre_print`) and offers no **Pause** in two cases: at the start, until the file has set a nozzle temperature (most files warm the bed first), and after **Resume**, until the print goes on. During a later wait for the bed, the job is `printing` and can pause. While the head parks, it is `pausing`.
- **Build-plate clearance:** while waiting for print removal, Cura sees the printer as `printing` and the job as `wait_cleanup` (stopped jobs report 1 second remaining so Cura 5.13 displays **Aborted** rather than **Finished**). Clear the plate and confirm on the touchscreen—remote actions cannot dismiss it.
- **Interrupted uploads:** if power is lost while a job is being saved, the next upload removes the hidden `.upload-*` folder left in `deneb-uploads`. A saved job of the same name is still there as the old or the new file. On a FAT card the folder stays, and a job that was being replaced at that moment can be damaged; check the card on a computer before deleting it. If an upload fails with **Print file cleanup failed. Check storage.**, the job it was replacing may be in such a folder as `previous`; with the printer off, copy it from the card.
- **Abandoned material imports:** an interrupted import can leave hidden `.import-<pid>-<slot>` files in `deneb-materials` (up to 64 per process); back up the card with the printer off before removing abandoned temp files.

### UM API v1-shaped Web endpoints

| Method | Endpoint | Purpose |
| --- | --- | --- |
| <span class="deneb-method deneb-method-get">GET</span> | `/api/v1/deneb/version` | Real Deneb firmware build version |
| <span class="deneb-method deneb-method-get">GET</span> | `/api/v1/print_job` | Current print job metadata |
| <span class="deneb-method deneb-method-post">POST</span> | `/api/v1/printer/validate_header` | Validate a plain UTF-8 G-code header with Griffin 0.1 or UltiGCode flavor and all six print bounds (HTTPS + `X-Deneb-Request: 1`, `application/x-www-form-urlencoded` `file` field, ≤ 100 lines and ≤ 4095 bytes for the encoded form body; returns JSON `ERROR`/`WARNING` array without queuing or checking toolpaths) |
| <span class="deneb-method deneb-method-post">POST</span> | `/api/v1/print_job` | Upload and start a local job |
| <span class="deneb-method deneb-method-put">PUT</span> | `/api/v1/print_job/state` | Pause, resume, or abort via Web UI |
| <span class="deneb-method deneb-method-get">GET</span> | `/api/v1/materials` | Installed/catalog material metadata |

`GET /api/v1/printer` and `GET /api/v1/printer/heads/0/extruders/0/active_material` report the configured material (default Generic PLA; `length_remaining` is always `-1`).

<div class="deneb-callout deneb-callout-warn">
  <p class="deneb-callout-title">Authentication boundary</p>
  <p>Stock Cura sends jobs, job actions, and material profiles over plain HTTP without Deneb credentials, even when a Web password is set. Keep the printer on a trusted LAN. Uploads require an approved writable microSD card (HTTP 503 otherwise).</p>
</div>

## Upload and start flow

`deneb-api` streams multipart `.ufp` uploads directly to storage instead of buffering in RAM, uses BusyBox `unzip` to inspect `3D/model.gcode` headers and build-volume bounds before spooling, and tracks pending jobs in `/tmp/deneb-cluster-print-job.json`. Jobs without conflicts start via `deneb-printsvc`; material/nozzle mismatches wait for confirmation. If whole-file validation fails after upload completes, the printer returns to idle and clears the queue entry.

### When an upload is refused

Cura shows **Could not upload the data to the printer.** for every refusal and hides the reason. The API names it in the `message` of its answer, and `logread -e deneb-api` on the printer shows the same, for example `upload answered with HTTP 507: {"message":"Insufficient print storage"}`. A job that the printer accepted has no such entry, even if the reply to Cura was lost, so check **Monitor** or the printer before you send it again. An upload of more than 50 MiB has none either, because the Web server refuses it with HTTP `413` before it reaches the API.

### When Pause is refused

A print cannot pause until its file has set a nozzle temperature, for example while it still waits for the plate, or while it resumes. Both Pause endpoints then return HTTP `409` with `Pause is not possible yet. The print has to heat the nozzle first.` Nothing has changed, and the same request works once the nozzle heats or the print goes on. A file that never heats the nozzle can only be stopped.

HTTP `503` from `/api/v1/print_job/state` means that the command failed or that its reply was lost. The print can have paused all the same, so check the job status before you send it again. The cluster endpoint returns `200` with `Command unconfirmed. Check job status. Do not retry.` for a lost reply.

### When Resume is refused

After a [material change during a pause](/docs/touchscreen/#printing-from-usb-and-saved-jobs), the person at the printer first has to finish it and confirm which material is loaded. Until then both Resume endpoints return HTTP `409` with `Resume is not possible yet. Finish the material change on the touchscreen first.` The print stays paused, and the same request works after that.

### When a job still appears pending after Continue or Cancel

- **Accepted or unconfirmed actions:** if `deneb-printsvc` accepts **Continue** or **Cancel** (or a reply is lost) while the queue file cannot be updated, the API returns HTTP `200` with `Command accepted. Check job status. Do not retry.` or `Command unconfirmed. Check job status. Do not retry.` Check the printer's live state before taking further action—Deneb blocks a second **Continue** for the same job to prevent double starts.
- **Clearing a stuck queued job:** once you verify the printer is idle and no print started, choose **Cancel** on the touchscreen or in Cura, or send `DELETE /cluster-api/v1/print_jobs/{uuid}` using the job's real UUID (HTTP `409` if busy or mismatched UUID; HTTP `503` if status is unavailable). **Warning: both Cura Cancel and `DELETE` abort a matching active print—never automate retries.**
- **After a restart during a print:** the interrupted job leaves the queue by itself. A new upload is accepted once you confirm the clear build plate with **Print removed** on the touchscreen.
- **Damaged queue tracker (`Missing queue tracker`):** blocks cluster **Continue**, **Resume**, **Start**, **Print**, and **Force**. For a paused print, verify the active job and use **Resume** in the Web UI.
- **Stop deduplication & Digital Factory:** Web and cluster **Stop** suppress duplicate stops for the same job for 3 seconds; do not use `DELETE` to retry **Stop**. Digital Factory treats unconfirmed replies as failures without retrying—check the printer before resending.

## Cura plugin build

Operators should download the prebuilt `.curapackage` from the rolling [`cura-plugin` release](https://github.com/jatmn/Deneb/releases/tag/cura-plugin). To rebuild it locally (requires Git, `bash`, and `zip` on Linux, macOS, or WSL; no firmware build needed):

```sh
git clone https://github.com/jatmn/Deneb.git
cd Deneb
bash tools/build-cura-plugin.sh
```

Copy `dist/DenebUM2CNetworkPrinting.curapackage` to the computer running Cura and follow [Install the plugin](/docs/cura/#2-install-the-plugin).

## Open work

Remaining Cura integration work follows the Deneb image rollout ([progress](/docs/quick-start/#progress)):

- Re-prove broader Cura failure modes, upload free-space handling, and local-storage persistence on the installed OpenWrt image.
- Retire the remaining pending-job file shim once a single native state API replaces it.
- Keep cluster API compatibility tests aligned with new Cura releases.
