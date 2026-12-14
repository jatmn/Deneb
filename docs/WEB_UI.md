# Deneb Web UI

A lightweight web interface for the UltiMaker 2+ Connect running Deneb firmware. It provides local status and controls plus UltiMaker REST API v1-shaped and Cura local cluster API compatibility surfaces.

Current completion, target proof, and blockers are authoritative in
[PROJECT_STATUS.md](PROJECT_STATUS.md). This document describes the supported
HTTP/application boundary, external behavior, configuration, and capabilities
required for a first-class Web experience.

## Architecture

The RAM image keeps Web services off at boot. Its [HTTPS service](evidence/WEB_HTTPS_2026-12-11.md)
uses port 443 for pages and Web actions. Plain HTTP page requests redirect
to HTTPS, and the server denies plain Web API requests. Only the Cura
`/cluster-api/v1/` interface remains available over plain HTTP. The first
explicit service start creates a self-signed certificate. Browsers warn
because they do not already trust that identity. Verify the fingerprint
locally before entering a password. This is **SOURCE + HOST** evidence.

The image proxy requires `X-Deneb-Request: 1` for writes to `/api/`.
The bundled client supplies it. Cross-origin browser API access is disabled.
Native Cura clients retain their unauthenticated cluster interface.

In this development build, run `deneb-api --pair` from a private printer
terminal and enter its one-use code within five minutes when choosing
a password or Open Access for the first time, or changing credentials
from Open Access. A new code invalidates the last one. Keep the terminal
and code private. The existing password still protects later changes.

### Installed-image controls

These controls require an interactive image with administration enabled.
The status-only RAM build leaves them disabled. The browser shows them
after setup over HTTPS. With Open Access, anyone on the trusted network
can change the Wi-Fi connection or submit a print. Set a Web password
before sharing that network.

Use **Settings → Wi-Fi** over Ethernet. Enter the network name and
WPA2 or WPA3 password. Saving can interrupt the current connection.
Check the printer to confirm it joined the network. USB setup remains
available. **Download redacted diagnostics** saves a local JSON file with
connection and print state, temperatures and controller counters.

In **Jobs**, select a G-code or UFP file. Confirm **Upload and print**
only after checking the build plate. The printer may start immediately.
The 50 MiB request limit includes multipart headers. You can cancel during
reservation or file transfer. If another job is pending, wait for the queue
to clear before submitting the same file again. If the result is uncertain, check Jobs
and the printer before retrying. Stopping a transfer does not stop a print.
See the [host evidence and remaining target checks](evidence/WEB_WIFI_2026-12-12.md).

The following diagram describes the stock-based update.

```
Browser/Cura  --->  lighttpd (:80)  --->  deneb-api (Unix socket)
     |                 |                         |
     |            static files              ZMQ SUB :5555
     |            /www/deneb/              ZMQ REQ :5556
     |
     +-------->  deneb-mdns (:5353 UDP, _ultimaker._tcp.local.)
```

- **lighttpd** serves static files and reverse-proxies `/api/v1/*` and `/cluster-api/v1/*` to deneb-api
- **deneb-api** implements the UltiMaker REST API v1, connecting to native `deneb-printsvc` via ZeroMQ by default
- **deneb-mdns** advertises the printer on `_ultimaker._tcp.local.` for Cura's local discovery browser
- **Static web UI** uses plain HTML, CSS and JavaScript. It follows the browser’s color scheme and uses system fonts.

For the Cura-specific discovery, plugin, and upload/start behavior, see
[Cura integration](CURA_INTEGRATION.md). Operator setup is at
https://deneb3d.dev/docs/web-ui/

### Local network control

Use a trusted, isolated LAN. A Web password protects administrative
actions. Cura compatibility traffic remains open. Hiding Web pages leaves
the API reachable. In Open Access, any LAN client can change Wi-Fi and
exercise the enabled controls. The [temporary activity record](evidence/PRODUCT_PARITY_2026-12-12.md)
and the Status badge report attempts. They do not establish who acted
or whether the printer executed a request.

**Control** can request one 1 mm feed or retraction. With the bed target
off and nozzle already at temperature, POST `feed` or `retract` as
plain text to `/api/v1/deneb/admin/jog`. Confirm by sending the returned
decimal string as a plain-text PUT to the same path within five seconds.
The one outstanding confirmation is replaced by the next preparation.
Inspect the printer after an uncertain response. Never replay a move.

## Resource Evidence

The files under `web/www` total 104.7 KiB (107,187 bytes). The index, stylesheet,
scripts and the English locale total 74,411 bytes on a cold load, excluding headers
and printer data. These are source file sizes. They do not measure flash
allocation or runtime memory. Status events update the active page and the
header. Unchanged status readings keep their text nodes.

Dated target RSS, concurrency, and descriptor
measurements live in
[TARGET_AUTOMATION_2026-07-10.md](evidence/TARGET_AUTOMATION_2026-07-10.md).
They are observations, not fixed per-component budgets. Every Web-stack change
still requires total memory, CPU, storage, socket, descriptor, and recovery
comparison because the target is severely constrained.

## First-Class Experience And HTTP/Application Boundary

lighttpd is part of Deneb's added Web stack; the original firmware did not have
this Web UI. It remains the supported HTTP front end because it is small,
mature, and isolates network-facing HTTP behavior from printer-control logic.
Direct static serving from `deneb-api` and removal of lighttpd are not project
goals.

> **Boundary:** lighttpd owns HTTP transport and edge behavior. `deneb-api` owns
> printer/application behavior. Printer state, safety policy, Cura semantics,
> job decisions, and command execution must never move into lighttpd.

The current `deneb-api` is both a small custom HTTP application server and the
printer API implementation. Its route table contains about 80 UM API, Deneb,
and Cura endpoints. It also owns printer-state translation, safety validation,
print actions, ZMQ communication, upload registration, session/auth behavior,
SSE event generation, system data, and Digital Factory commands. lighttpd
cannot replace those application responsibilities without another dynamic
backend.

### Responsibility decision

| Responsibility | Direction |
| --- | --- |
| Static files, MIME types, index handling | **lighttpd** serves static responses with cache validators. The image caches digest-named JS and CSS as immutable |
| HTTP connection handling, keep-alive, headers, limits, timeouts, slow clients | **lighttpd** wherever supported and measured |
| Security headers and sensitive-path denial | **lighttpd** |
| Maintenance/degraded page while the API restarts | **lighttpd** |
| TLS termination and bounded access logging | **lighttpd**. The image selects `mod_mbedtls`. Measure flash, RAM and CPU on the printer before release ([roadmap Phase 4 item 12](PLATFORM_MODERNIZATION_ROADMAP.md#phase-4---independent-firmware-product)). Access logging stays to be evaluated. |
| Static locale/version assets | **Candidate for lighttpd** when responses can be generated at install/build time without becoming stale |
| Raw HTTP parsing and response framing inside `deneb-api` | **Evaluate FastCGI/SCGI-style offload** so lighttpd owns transport lifecycle; current build includes only the proxy path |
| SSE transport | **Shared boundary**: lighttpd owns the client/proxy connection; `deneb-api` generates printer events and must close disconnected backend sockets correctly |
| Upload ingress | **Shared boundary**: lighttpd enforces HTTP limits/timeouts and streams; `deneb-api` validates multipart content, storage, job conflicts, and print registration |
| Authentication | **Application-owned by default** because setup, bearer sessions, Digest compatibility, Open Access, and intentionally unauthenticated Cura routes are policy-sensitive; optional edge authentication can only be defense in depth |
| Printer/Cura JSON, safety rules, print actions, ZMQ, pending jobs | **Keep in `deneb-api` or shared native print libraries** |

The image uses built-in `mod_redirect`, `mod_access` and `mod_setenv`
with `mod_proxy` and `mod_mbedtls` as loadable modules. The maintenance
service controls the whole proxy and its API. Stopping both is distinct
from the interactive browser-only switch, which leaves Cura available.

The stock-based lighttpd 1.4.85 build includes only `mod_access`,
`mod_alias`, `mod_indexfile`, `mod_staticfile`, `mod_setenv`, and `mod_proxy`.
Adding authentication, access logging, TLS, FastCGI/SCGI, compression, or other
modules is an explicit resource and security decision, not a free capability.

The largest plausible offload is replacing the custom raw-HTTP Unix-socket
transport in `deneb-api` with a lighttpd application protocol such as FastCGI or
SCGI. This could remove custom accept/keep-alive/body/response lifecycle code,
but it would not remove the API application process. Adopt it only if a focused
prototype shows lower total complexity and stable RSS while preserving
streaming uploads, SSE, Cura compatibility, and recovery behavior.

### Current transport findings

| Finding | Implication |
| --- | --- |
| The image's lighttpd configuration sets 30-second network read and write idle limits and caps ordinary bodies at 4 KiB | Only multipart POSTs to the print upload routes allow 50 MiB including form overhead. Both HTTP and HTTPS reject larger declared bodies at the proxy. |
| lighttpd `server.max-connections` is 8 and the API `MAX_SSE_CLIENTS` is 4 | The limits and proxy/backend connection accounting must be tested together; do not merely raise limits without resource and denial-of-service bounds. |
| lighttpd streams SSE responses and `deneb-api` releases the client slot when the proxy disconnects | The host proxy test verifies that all four connections return to the descriptor baseline after disconnect. |
| lighttpd streams multipart bodies with a known length. The API writes one chunk of up to 8 KiB per ready upload, limits pending bodies to 50 MiB in total, and closes an upload after 30 seconds without progress | REST and SSE can continue while an upload is waiting on the client. The API releases incomplete bodies when the proxy disconnects. Lighttpd decodes chunked requests before forwarding them. |
| One transient API worker extracts and stages a completed print upload | REST and SSE continue during file preparation. The API loop checks pending-job state and publishes the staged file before native registration. |
| `deneb-api` allows eight sockets waiting for a request or a blocked response, separate from streams and uploads | A request has 30 seconds from acceptance. Ordinary headers and bodies together must fit in 8,191 bytes, and the ordinary body limit is 4,095 bytes. Multipart POST bodies stream separately once the complete headers arrive. A blocked response resumes on write readiness and expires after 30 seconds without progress. |
| Approximately 80 routes still perform dynamic printer/Cura work | The application service remains necessary even if all generic HTTP transport moves to lighttpd. |

The API limits apply to its private Unix socket, which also accepts local
service requests. Lighttpd cannot reclaim descriptors held by those peers.
The API checks message framing before routing and reserves a terminating
byte in the 4 KiB application buffer. Its 50 MiB upload budget is shared
across outstanding bodies, while the proxy checks each request individually.

The Web host suite includes `deneb-proxy-upload-tests` when the stub build has
Node.js, lighttpd, and unzip available. It checks two-second REST replies and
fresh updates on all four live status streams during an incomplete Cura UFP
upload, during delayed UFP extraction, and after cancellation. It also checks
byte-exact locale responses through 64 KiB, the Digest challenge response,
stored G-code, descriptor recovery, and extraction cleanup when the API
shuts down. The [lifecycle regression](evidence/WEB_API_LIFECYCLE_2026-12-11.md)
covers split requests, idle peers, a second API owner and four streams
reconnecting through the running proxy after an API restart. The installed
starvation and descriptor behavior still require a current-image retest.

The [image HTTPS recovery test](evidence/WEB_RECOVERY_2026-12-12.md)
keeps four live streams open during a delayed settings operation. A fifth
receives HTTP 503. When both live delivery and REST polling fail, the
browser hides stale print controls and links to `/maintenance.html`. That
page works while the proxy is up and the Web pages are enabled. It cannot
report whether a job is still running. Check the printer before retrying.

The frontend should remain framework-free. Product work
should focus on lifecycle accuracy, storage/upload UX, security, diagnostics,
updates/rollback, accessibility, and hardware-backed browser workflows. See
[PROJECT_STATUS.md](PROJECT_STATUS.md) and
[PLATFORM_MODERNIZATION_ROADMAP.md](PLATFORM_MODERNIZATION_ROADMAP.md).

## API Compatibility

Implemented local API surface:
- `GET /api/v1/printer/status` — printer status string
- `GET /api/v1/printer` — full printer state, including Deneb-native
  `native_active` and `native_stop_allowed` flags from `deneb-printsvc` and
  `manual_action_allowed`, which is false whenever the API would reject manual
  motion, including while a manual operation is still running (also published on
  the SSE status stream)
- `GET /api/v1/print_job` — current print job
- `GET /api/v1/system` — system information
- `POST /api/v1/deneb/admin/upload` — interactive HTTPS clients send
  `reserve` as plain text to obtain a single-use upload key.
- `POST /api/v1/print_job` — multipart upload and start handler. The
  interactive browser includes the reserved `Idempotency-Key` on each
  attempt. [Retry tests](evidence/UPLOAD_RECEIPTS_2026-12-12.md) cover
  refusals before registration and lost replies after acceptance.
- `PUT /api/v1/print_job/state` — pause/resume/cancel
- `GET /cluster-api/v1/materials` and `POST /cluster-api/v1/materials` — Cura material compatibility data/import
- `GET /cluster-api/v1/printers` — Cura local-network single-printer status
- `GET /cluster-api/v1/print_jobs` — Cura local-network active or pending print job status
- `POST /cluster-api/v1/print_jobs` and `POST /cluster-api/v1/print_jobs/` — Cura local-network multipart upload/start handler; intentionally unauthenticated for stock Cura compatibility
- `PUT /cluster-api/v1/print_jobs/{uuid}/action` — Cura pause/resume/abort/print bridge; intentionally unauthenticated for stock Cura compatibility
- `DELETE /cluster-api/v1/print_jobs/{uuid}` — Cura abort/delete bridge
- `GET /cluster-api/v1/print_jobs/{uuid}/preview` — preview placeholder endpoint

`deneb-mdns` advertises `_ultimaker._tcp.local.` with `type=printer`, the
printer name/address, a configurable `machine` TXT value, and a Cura Connect
compatibility `firmware_version`. Cura rejects local-network devices whose
advertised firmware version is older than `4.0.0`, so Deneb defaults the mDNS
`firmware_version` to `4.0.0` instead of the Deneb git build version. The real
Deneb build version remains available from `/api/v1/deneb/version`.
The selected print backend route is available from
`/api/v1/deneb/print_backend`; it returns the shared native route helper's
backend name, status and command endpoint URLs, `native_printsvc`, and
`native_only_route` for lab validation.

Current Cura derives the displayed network printer model by matching the mDNS
`machine` value against BOM numbers in its bundled machine definitions. The
UM2+ Connect definition is network-capable but does not currently publish a BOM
number. Deneb therefore advertises `deneb_um2c`. Cura support for that id must
come from the Deneb Cura plugin in `cura/plugins/DenebUM2CNetworkPrinting`,
which patches Cura's local network discovery mapping so `deneb_um2c` resolves
to the stock `ultimaker2_plus_connect` machine id. This preserves stock UM2+
Connect materials, variants, quality profiles, and printer presets. Do not
patch Cura's bundled resources or copy definition files into Cura's user
profile directly.

Install the published `DenebUM2CNetworkPrinting.curapackage` from
https://github.com/jatmn/Deneb/releases/tag/cura-plugin through Cura's package
install flow, then restart Cura so the plugin can register its resources before
network discovery loads machine metadata. Source builds of that same package
stay in [CURA_INTEGRATION.md](CURA_INTEGRATION.md#cura-plugin-build).

The Cura local-network path implements the single-printer cluster endpoints that
Cura 5.13 polls for monitor, upload, materials, and basic print-job actions.
Stock Cura does not send Deneb session credentials on these cluster write
requests, so Deneb accepts cluster upload/control without Deneb auth to preserve
stock Cura LAN behavior. The UM API v1 write endpoints and Deneb web UI remain
protected by Open Access or Deneb auth. Cura 5.13 discovery, upload, conflict,
print, monitor, pause/resume, cancel, and restart-recovery slices have target
proof; broader versions and failure cleanup remain open.

## First-Class Product Requirements

These requirements are scheduled after the image rollout, in
[roadmap Phase 6, Part B](PLATFORM_MODERNIZATION_ROADMAP.md#part-b---denebs-own-features).
The connection and lifecycle defects in
[PROJECT_STATUS.md](PROJECT_STATUS.md#known-defects-and-safety-blocks) are
closed before that, on the image.

Before the Web UI is first-class, it must provide:

- bounded concurrent SSE, polling, upload, reconnect, and restart behavior;
- accurate print controls and stale-state recovery across failure paths;
- upload progress/cancel, free-space handling, cleanup, history, and local/USB
  file management;
- an explicit trusted-LAN security model with complete session, origin, rate,
  and audit behavior;
- redacted diagnostics plus update, reboot, rollback, and degraded-state UX;
- authoritative printer identity and safe motion controls;
- responsive, keyboard-usable, accessible presentation with readable errors
  across the supported browser matrix.

Shared state, pending-job, formatting, macro, and command ownership is tracked in
[PRINTSVC_INTEGRATION_AUDIT.md](PRINTSVC_INTEGRATION_AUDIT.md). Do not repeat
implementation-by-implementation migration logs here; this file should describe
the current external behavior and remaining product gaps.

## Browser languages and locale compatibility

The compact dashboard remembers the selected language in this browser.
The selector offers English, Dutch, German, French and Simplified Chinese.
The touchscreen language is independent.

The locale endpoint previously included extra touchscreen labels. Clients
that use those keys should bundle the matching [touchscreen catalog](../ui/locales)
with their application before updating. All previously returned browser keys
remain available, including the pairing prompt and standalone heating label.
The browser no longer downloads the other touchscreen strings.

## Deneb Extensions

- `GET /api/v1/deneb/events` — SSE stream. Changed status is sent at
  most four times a second. After 500 ms without a change the server
  sends a named `ping` event instead of a comment. This adds 18 bytes
  per idle heartbeat, up to 144 bytes per second across four clients.
  A ping extends the browser's five-second deadline only after the
  first valid status. A missing server snapshot closes the stream.
- `GET /api/v1/deneb/locale/{lang}` — browser labels (`web.*` and `status.heating`).
- `GET /api/v1/deneb/version` — Deneb version info
- `POST /api/v1/deneb/setup` — First-connect setup
- `POST /api/v1/deneb/auth` — Session authentication

## Configuration

On a printer that runs the retired update package, that package installs,
enables, and restarts the web UI. In the Deneb image it is a package of the
image build.
Cura/mDNS advertisement remains configurable:
```sh
uci set deneb.mdns.enabled=1 # Enable Cura/mDNS advertisement
uci set deneb.mdns.machine=deneb_um2c
uci set deneb.mdns.firmware=4.0.0
uci commit deneb
```

## Files

| Path | Description |
|------|-------------|
| `/usr/bin/deneb-api` | API server binary |
| `/usr/bin/deneb-mdns` | Cura/mDNS advertiser binary |
| `/usr/sbin/lighttpd` | Web server binary |
| `/etc/deneb/lighttpd.conf` | lighttpd configuration |
| `/etc/deneb/web-auth.conf` | Auth configuration |
| `/www/deneb/` | Static web assets |
| `/var/run/deneb-api.sock` | Unix domain socket |
