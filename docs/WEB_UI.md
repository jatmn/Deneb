# Deneb Web UI

Deneb serves a local dashboard, an UltiMaker REST API v1 compatibility
interface and the [Cura cluster API](CURA_INTEGRATION.md) on the UltiMaker
2+ Connect. The dashboard uses plain HTML, CSS and JavaScript, system fonts
and the browser's color scheme. See the [operator guide](https://deneb3d.dev/docs/web-ui/)
for setup, [project status](PROJECT_STATUS.md) for target proof and blockers,
and the [roadmap](PLATFORM_MODERNIZATION_ROADMAP.md) for acceptance gates.

## Architecture

The [image package](../image/packages/deneb-web/Makefile) selects the Web
configuration by build profile.

| Profile | Web access |
| --- | --- |
| Standard RAM monitor | Web, API and mDNS services are off at boot. |
| [Interactive RAM preview](../image/README.md#interactive-ram-preview) | **Settings → Access and storage** starts or stops a [read-only HTTPS dashboard](../image/packages/deneb-web/files/preview.conf). It starts off at each boot. Anyone who can reach it can read status, events, version and locale data. No pairing, Cura, uploads or controls. |
| [Installed service filesystem](../image/README.md#installed-service-filesystem) | Startup enables the [full Web service](../image/packages/deneb-web/files/lighttpd.conf) and Cura discovery. This developer archive cannot be installed on its own. |

**TARGET · Partial.** On one printer the [interactive RAM preview](evidence/INTERACTIVE_RAM_2026-12-13.md#target--attempt-18-reached-the-preview)
reached setup, live readings and local HTTPS over loopback. A TLS 1.3 test
client succeeded, but the built-in downloader failed the handshake.
Access from another device, installation and recovery remain unverified.
Use the [wired RAM preview](../image/README.md#ethernet-ram-preview)
for Ethernet testing. The full interface below has **SOURCE + HOST**
coverage and still needs installed-image verification. The retired two-file
install uses a separate [HTTP-only configuration](../web/lighttpd.conf).

### Local network control

Use a trusted, isolated LAN. The first Web service start creates a self-signed
certificate. Verify its fingerprint locally before entering a password: the
touchscreen shows it at the bottom of **Settings → Network**.
RAM previews lose that identity at reboot. A RAM preview with no network
time makes no certificate: its clock reads 1970, the switch does not start
the service and the touchscreen says that the clock is not set.

- Use [HTTPS on port 443](evidence/WEB_HTTPS_2026-12-11.md) for pages and
  Web actions. The full proxy redirects plain HTTP page GET and HEAD requests
  and denies plain Web API requests, except `GET /api/v1/system` for Cura.
  The bundled client sends the required
  `X-Deneb-Request: 1` on writes to `/api/`. Cross-origin access is disabled.
- Native Cura clients can upload and control jobs without Web credentials
  over `/cluster-api/v1/`, including on HTTP port 80. Hiding Web pages leaves
  both APIs reachable. Stopping the full Web service stops the proxy and API.
  The proxy accepts material uploads up to 128 KiB and print uploads up to
  50 MiB. The [route audit](evidence/WEB_HTTPS_ROUTES_2026-12-14.md) tests
  every route over both ports and records why there is no HSTS.
- For initial setup or credential changes from Open Access, create a
  pairing code on the touchscreen under **Settings → Access and storage →
  Web UI pairing code**, or run `deneb-api --pair` on a private printer
  terminal. Enter the one-use code within five minutes, with or without the
  spaces, even when choosing Open Access. Keep the code private.
  A new code invalidates the last one. An existing Web password protects
  later changes.
- Web setup and Cura pairing replace the access file only after syncing a
  complete record. A storage error returns HTTP 503 without a session or
  pairing credentials. An `outcome` of `rejected` leaves prior access
  unchanged. With `unknown`, the replacement is active but the directory
  sync failed. Check access after restart. A consumed code stays spent.
- In Open Access, anyone on the LAN can change Wi-Fi, switch on SSH or
  submit a print. Set a Web password before sharing the network. The
  [activity record](evidence/PRODUCT_PARITY_2026-12-12.md) and Status badge
  report attempts without identifying the user or confirming execution.

### Installed-image controls

The full interactive build exposes these controls over HTTPS after setup
with [administration enabled](evidence/IMAGE_ADMIN_SETTINGS_2026-12-12.md).

Use **Settings → Wi-Fi** over Ethernet. Enter the network name and
WPA2 or WPA3 password. Saving can interrupt the current connection.
Check the printer to confirm it joined the network. USB setup remains
available. **Download redacted diagnostics** saves a local JSON file with
the versions, connection and print state, temperatures, controller
counters, the last fault and recent events from the print service log on
the accepted microSD card. It holds
[no file names, network details or passwords](evidence/DIAGNOSTIC_SUMMARY_2026-12-12.md#last-fault-and-recent-events).

When installed Web pages are visible, `GET /api/v1/deneb/admin` reports
`touch_sound` as a boolean. A missing setting means off. `null` means
the setting could not be read. PUT exactly `on` or `off` as plain text
to `/api/v1/deneb/admin/touch-sound` over HTTPS to save the preference.
The reply contains `saved: true` and the new `touch_sound` value. If the
reply is lost or `unknown`, read settings again. The API never plays a tone.

In **Jobs**, select a G-code or UFP file. Confirm **Upload and print**
only after checking the build plate. The printer may start immediately.
The 50 MiB request limit includes multipart headers. The card shows the
phase and the MiB sent. You can cancel during reservation or file transfer.
A cancel after the transfer starts closes the connection, and the printer
deletes the partial file and frees the card. A file that arrived just before
the cancel can still start. Once the whole file is sent, the card says the
printer is checking it and Cancel is no longer offered. If another job is
pending, wait for the queue to clear before submitting the same file again.
If the result is uncertain, check Jobs and the printer before retrying.
Stopping a transfer does not stop a print.
The card shows the free print storage on the microSD card and reads it again
before asking. If the printer cannot use the card, that line says what is
wrong and what to do instead, and nothing is asked or sent. The browser
cannot approve or prepare a card, so the text sends the user to the
touchscreen for that. It refuses a G-code file larger than the free
storage before sending anything. A UFP file unpacks on the printer, so the
card only warns when the archive alone is larger. The printer checks again
when it stages the file
([free-space record](evidence/WEB_UPLOAD_SPACE_2026-12-14.md)).
See the [host evidence and remaining target checks](evidence/WEB_WIFI_2026-12-12.md).

**Control** can request one 1 mm feed or retraction. With the bed target
off, the plate confirmed clear and the nozzle already at temperature, POST
`feed` or `retract` as plain text to `/api/v1/deneb/admin/jog`. Unless the
head already stands at the front center, the printer homes and goes there
before it moves the filament. Confirm by sending the returned
decimal string as a plain-text PUT to the same path within five seconds.
The one outstanding confirmation is replaced by the next preparation.
Inspect the printer after an uncertain response. Never replay a move.

**USB print files** use the visible installed HTTPS interface after setup.
`GET /api/v1/deneb/config` sets `usb_jobs` for an authorized client when
the media helper is available. Both requests use plain text at
`/api/v1/deneb/admin/usb` with exactly one LF between the two fields.

- POST a decimal offset in steps of eight from 0 through 99992 and a
  relative folder, empty for the root. The `files` array holds up to eight
  entries with a leaf `name` and either `folder: true` or `bytes` and `id`.
  Files and folders with a leading dot or the FAT hidden attribute are
  excluded before pagination and cannot be selected by path.
  `more` indicates another page. Paths are at most 127 UTF-8 bytes.
- PUT the file's 64-character lowercase hex `id` and its relative path to
  save it to the approved microSD card. This requires a live idle check
  made while holding the print queue, which stays held through the copy,
  so a saved print cannot start in between. The media owner rechecks the
  selection and refuses overwrites. A successful response has
  `saved: true` and the published G-code `name`.
  Importing never starts a print.

Known media refusals return 409 with outcome `rejected` and reason
`absent`, `busy`, `changed`, `exists`, `space` or `size` (the size in the
file header is incomplete, unreadable or outside the build volume). On a
lost reply or `unknown` outcome, check saved uploads before taking further
action.
The worker waits up to seven seconds to list or 25 seconds to save,
limits the reply to 4095 bytes and never retries. A copy stopped
before publication can leave its staging file in `.deneb-usb-import`
beside `deneb-uploads` on the card, outside every job name. The next
USB copy, from Web Jobs or the touchscreen, removes it first.

**USB firmware preflight** uses the same HTTPS and setup requirements.
When `GET /api/v1/deneb/config` includes `usb_updates: true`, POST exactly
`updates` as plain text without a newline to `/api/v1/deneb/admin/usb`.
The installed media owner checks up to 128 root entries on a private
read-only mount and releases it before reporting counts. The six fields
are `signed`, `bad_signature`, `wrong_board` (includes wrong layout),
`stock` (recognized UltiMaker archive or payload), `raw` (OpenWrt) and
`legacy`. Unrecognized files do not count. A signed file still requires
version and controller checks on the printer. No file is selected or
installed. An absent or busy drive returns 409. A failed or incomplete
scan, including the 25-second timeout, returns 503 without any counts.

When the same configuration reports `usb_versions: true`, POST exactly
`versions` instead to compare signed images with the installed release.
The reply keeps the six counters above and adds `newer`, `same`, `older`
and `unordered`. Their sum equals `signed`. A test version on either
side or a missing installed release identity counts as `unordered`.
The comparison is read-only. It cannot authorize a reinstall or rollback.

**Settings → Restart printer** requires visible installed Web pages and
completed setup. Over HTTPS, POST `prepare` as plain text to
`/api/v1/deneb/admin/restart`, then PUT the exact `confirm` string to
the same path with the same credentials. The 15 seconds start when the
API issues the offer after the initial checks. The offer expires on use
or replacement. Both steps check cold idle at the
print service under the maintenance and queue locks. The final step seals
maintenance until a new boot before it requests a restart. An `accepted`
reply means the request reached the system helper. If the reply is lost
or `unknown`, check the printer in person and do not retry.

**Settings → microSD** says what is wrong with the card when the printer
cannot use it. `GET /api/v1/deneb/admin` reports it as `card_problem`:
`missing`, `too_small`, `changed`, `read_only`, `no_volume` (blank, full,
not set up, or put back while the printer was on) or `unavailable`
(maintenance holds the card, or its state cannot be read). It is `null`
when nothing is known to be wrong. Reading it never accepts, mounts or
writes to a card. **Print from USB** on the touchscreen mounts a card that
was put back.

**Settings → microSD** can also reformat the card. Its red warning says the
whole card is erased: print files, print history, the material catalog,
logs and every other file on it. POST `prepare` as plain text to
`/api/v1/deneb/admin/format`. The reply holds a random 32-character
`confirm` value and the new layout. PUT exactly that value as plain text
to the same path within 60 seconds to format. Any PUT spends the value,
and the next preparation replaces it. A wrong, spent or expired value gets
409 with outcome `expired`; prepare again. Both requests need HTTPS, a
finished Web setup and, with a Web password, a signed-in session. Plain
HTTP gets 403. The printer refuses with 409 and outcome `rejected`
during a print, pause, error or pending Stop, while an upload or other
card work holds the card, and when no card can be formatted. Under the
maintenance lock, PUT also requires a successful reply to
`CHECK_IDLE<{"format":true}` from the print service. Pending manual work,
including an unacknowledged adjustment, or a missing reply causes a 409
and spends the confirmation. A 503 reply means the format failed
and the card may be unusable. In builds without the optional formatter,
the settings read reports `format: false` and every
preparation gets 409. See the [reformat record](evidence/SD_CARD_REFORMAT_2026-12-14.md).

## Resource Evidence

Compare total memory, CPU, storage, sockets, descriptors and recovery for
each Web-stack change. [Earlier target measurements](evidence/TARGET_AUTOMATION_2026-07-10.md)
apply only to the named package. Source file sizes do not measure flash
allocation or runtime memory. The [wired preview procedure](../image/README.md#checking-four-live-connections)
covers idle and four-client sampling.

## First-Class Experience And HTTP/Application Boundary

lighttpd owns HTTP transport. Printer state, authorization, safety policy,
Cura semantics and command execution stay in `deneb-api` and native services.

### Responsibility decision

| Component | Responsibility |
| --- | --- |
| lighttpd | TLS, connections, headers, limits, sensitive-path denial, static files and the maintenance page. Digest-named JS and CSS use immutable caching. Pages and API responses use `no-store`. |
| `deneb-api` | HTTP over a private Unix socket, request framing, setup, bearer sessions, Digest compatibility, Open Access, printer and Cura JSON, server-sent events (SSE), upload validation, pending jobs and Digital Factory commands. |
| `deneb-printsvc` and [shared native helpers](PRINTSVC_INTEGRATION_AUDIT.md) | Print state and commands. The API subscribes to status on loopback ZeroMQ port 5555 and sends requests on 5556. |
| `deneb-mdns` | Cura discovery via `_ultimaker._tcp.local.` on UDP port 5353. |

The full proxy uses built-in `mod_redirect`, `mod_access` and `mod_setenv`
with loadable `mod_proxy` and `mod_mbedtls`. Access logging stays off.
[Roadmap Phase 2](PLATFORM_MODERNIZATION_ROADMAP.md#phase-2---webapi-hardening-and-productization)
defines the measurements required before changing transport or adopting
FastCGI or SCGI. Measure TLS costs on the printer before release
([Phase 4 item 12](PLATFORM_MODERNIZATION_ROADMAP.md#phase-4---independent-firmware-product)).

### Current transport findings

| Boundary | Limits and behavior |
| --- | --- |
| Proxy | Eight connections, 30-second read and write idle limits, 4 KiB ordinary request limit. Only multipart POSTs to print upload routes allow 50 MiB per request including form overhead. Known-length bodies stream. lighttpd decodes chunked requests before forwarding. |
| API socket | Eight pending requests or blocked responses, separate from streams and uploads. Requests have 30 seconds from acceptance. Ordinary headers and body together fit in 8,191 bytes, body at most 4,095 bytes. Blocked responses resume on write readiness and expire after 30 seconds without progress. These limits also cover local peers outside the proxy. |
| Uploads | The API streams multipart bodies after complete headers, writing up to 8 KiB per ready upload per pass. Pending bodies share 50 MiB. Disconnect or 30 seconds without progress releases an incomplete upload. One worker extracts and stages files while REST and SSE continue. The API checks pending jobs and publishes the file before native registration. |
| SSE | Four streams. A fifth receives HTTP 503. The proxy streams events and the API releases the slot on disconnect. |

On stream loss, the browser clears live readings while it requests status.
When the API reports the printer offline, Status, Jobs and Control still
open. The dashboard hides the current job and disables heating, motion,
Pause and Resume. Cancel and cooldown remain available on Control. If the
status request also fails, the browser hides these three pages and links
to `/maintenance.html`. This page needs the proxy and Web pages enabled.
It cannot confirm job state. Check the printer before retrying.

**HOST** checks cover [concurrent uploads and cancellation](../web/tests/test_proxy_upload.cjs),
[stalled requests and restart](evidence/WEB_API_LIFECYCLE_2026-12-11.md)
and [HTTPS recovery and descriptor cleanup](evidence/WEB_RECOVERY_2026-12-12.md).
The stub build includes `deneb-proxy-upload-tests` with Node.js, lighttpd
and unzip. Repeat the four-client starvation and descriptor checks on the
installed image.

## API Compatibility

The [route table](../web/src/api_http.c) lists all endpoints. These are the
main status and job routes.

- `GET /api/v1/printer/status` — printer status string
- `GET /api/v1/printer` — full printer state, including Deneb-native
  `native_active` and `native_stop_allowed` flags from `deneb-printsvc` and
  `manual_action_allowed`, which is false whenever the API would reject manual
  motion, including while a manual operation is still running (also published on
  the SSE status stream). Both status views report `time_total` and `time_left`
  in seconds. The optional `job_material` string names the material requested by
  the active file. It is independent of the loaded spool. Clear it when absent.
  The controller's `M115` reply is the only source of
  `firmware`, `machine_type`, `pcb_id` and `pcb_id_valid`; `controller_identity`
  says whether that reply is `unknown`, `partial` or `complete`. Unreported
  fields are empty, never invented. An optional `job_warning` string reports
  the first command flagged by the [slicer check](SLICER_COMPATIBILITY.md)
  for an active job. It can be absent when the status frame is full.
  While `has_error` is true, `diagnostics` also names the touchscreen's
  advice for the fault in `error_advice` and, if the fault has one, its
  UltiMaker ER code in `error_code`. The browser has its own text for each
  advice and shows general advice for a name it does not know.
  The SSE stream carries the same fields
- `GET /api/v1/printer/network` — `ethernet` and `wifi`, each with the
  booleans `connected` and `enabled`, in the format of UltiMaker's API.
  `connected` means the link is up and has an IPv4 address.
  `ethernet.enabled` means the interface is up. `wifi.enabled` is the saved
  switch the touchscreen shows, also when Wi-Fi could not start. `wifi.mode`
  names what is enabled: `AUTO` (both), `CABLE`, `WIRELESS` or `OFFLINE`.
  `wifi.ssid` is always empty, because this route needs no sign-in. There is
  no `wifi_networks` list: Deneb does not scan. If a state cannot be read,
  the reply is HTTP 503 with a `message`, never "not connected". Only the
  installed image can read the switch, so other builds always answer 503
- `GET /api/v1/print_job` — current print job
- `GET /api/v1/system` — system information, also over plain HTTP. Cura reads it
  when a person [adds the printer by address](CURA_INTEGRATION.md#discovery-model),
  so `firmware` is the version for Cura and `hardware.typeid` the machine that
  mDNS announces by default. `/api/v1/system/firmware` returns the version of
  Deneb and `/api/v1/system/hardware` UltiMaker's machine number, `9065`
- `POST /api/v1/deneb/admin/upload` — interactive HTTPS clients send
  `reserve` as plain text to obtain a key for one submission.
- `GET /api/v1/deneb/admin/activity` — installed HTTPS administration after
  setup, with the same access as diagnostics. Returns `{"events":[]}` when
  no usable [LAN records](SECURITY_MODEL.md#activity-record-and-lan-badge)
  are available. Otherwise `events` holds up to five attempts, newest first.
  Each has `age_seconds` (nonnegative integer), `group` (`printer`, `cluster`,
  `settings` or `job`), `method` (`PUT`, `POST` or `DELETE`) and `denied`
  (boolean). A false value means the request reached its handler. It
  gives no result or client identity. Reading the record adds no entry.
- `GET /api/v1/deneb/admin/storage` — `{"free_bytes":N}`, the bytes a
  staged print file may use now: available space less 1 MiB, by the
  stager's own rule. HTTPS only, after setup; 503 if the card cannot be read,
  with the `card_problem` value of `GET /api/v1/deneb/admin` as `reason` when
  the printer knows it.
- `POST` and `PUT /api/v1/deneb/admin/format` — HTTPS-only two-step
  microSD reformat (see [installed-image controls](#installed-image-controls)).
- `POST /api/v1/print_job` — multipart upload and start handler. The
  interactive browser includes the reserved `Idempotency-Key` on each
  attempt. [Duplicate protection](evidence/UPLOAD_RECEIPTS_2026-12-12.md)
  depends on reusing that key and retaining the card's receipt. The browser
  never retries automatically.
- `PUT /api/v1/print_job/state` — pause/resume/cancel

For the single-printer `/cluster-api/v1/` routes, see the
[Cura endpoint list](CURA_INTEGRATION.md#printer-api-surface) and
[upload, job identity and retry rules](CURA_INTEGRATION.md#upload-and-start-flow).
These cover materials, printers, job status, upload, actions, deletion and
preview. **DELETE can abort a matching active print.** Never use it as an
automatic fallback.

The [discovery mapping](CURA_INTEGRATION.md#discovery-model) uses
`machine=deneb_um2c` and `firmware_version=4.0.0` for Cura compatibility.
The [published plugin](https://github.com/jatmn/Deneb/releases/tag/cura-plugin)
maps this machine to Cura's stock `ultimaker2_plus_connect` profile.
See [Cura integration](CURA_INTEGRATION.md#cura-plugin-build) for source builds.

## First-Class Product Requirements

[Roadmap Phase 6, Part B](PLATFORM_MODERNIZATION_ROADMAP.md#part-b---denebs-own-features)
defines the product goal. [Release blockers](PROJECT_STATUS.md#known-defects-and-safety-blocks)
must be resolved before rollout. The following requirements apply across
the full interface. States use the [status vocabulary](README.md).
"Partial" means only part of the requirement exists. No row has **TARGET**
proof yet.

| Requirement | State |
| --- | --- |
| Bounded concurrent SSE, polling, upload, reconnect and restart behavior | **SOURCE + HOST.** [Four clients and restarts](evidence/WEB_RECOVERY_2026-12-12.md), [stalled peers](evidence/WEB_API_LIFECYCLE_2026-12-11.md) and [silent disconnects](../web/tests/test_api_sse.cjs). |
| Accurate print controls and stale-state recovery across failure paths | **SOURCE + HOST, partial.** [Dashboard tests](../web/tests/test_ui_motion.cjs) cover offline readings and controls, delayed job replies and recovery. [Stream tests](../web/tests/test_api_sse.cjs) cover silence and REST fallback. |
| Upload progress and cancel | **SOURCE + HOST.** A progress bar with MiB sent, an announced phase, and **Cancel upload** until the body is sent. A cancel removes the partial file and frees the card lease. A disconnect while the file is staged commits nothing and frees both ([record](evidence/WEB_UPLOAD_PROGRESS_HISTORY_2026-12-15.md), [browser test](../web/tests/test_network.cjs), [proxy cancellation](../web/tests/test_proxy_upload.cjs)). |
| Free-space handling | **SOURCE + HOST.** Jobs shows free print storage. A G-code file that will not fit is refused before sending, and a UFP archive larger than the free space gets a warning. The printer checks again when it stages. Target proof is **BLOCKED** ([record](evidence/WEB_UPLOAD_SPACE_2026-12-14.md#open)). |
| Upload cleanup | **SOURCE + HOST.** The API unlinks the empty receive file before writing. A disconnect, 30 seconds without progress or an abrupt API exit releases an incomplete body. An exit or power loss while a file is being saved can leave a hidden `.upload-XXXXXX` folder in `deneb-uploads`. The next upload removes it before it checks free space, and so does the free-space reading in Jobs. Both need the upload lock and only remove a private folder that holds nothing but the staged file. A print that was being replaced keeps its name with the old or the new file, complete ([interruption tests](../web/tests/test_storage_upload.c)). Neither holds on a FAT card: a power cut during the swap can leave both names sharing data, so the folder stays. Published files stay. Jobs can remove a confirmed G-code upload from an approved card while the printer is idle. |
| Job history | **SOURCE + HOST.** Jobs lists print history, newest first, with each result in the browser language, its local end time and the save warnings ([record](evidence/WEB_UPLOAD_PROGRESS_HISTORY_2026-12-15.md), [history test](../web/tests/test_print_history.cjs)). A print cut short by a restart or power loss is listed as **Interrupted**, with a warning style. One that a slow heater ended names the plate or the nozzle, and one whose file could no longer be read says so. It is never added twice, but in rare cases it is missing, for example after a crash just as it is saved, or when the card was unavailable or refused the write. The [interrupted-print limits](evidence/RECOVERED_PRINT_UPDATE_NOTICE_2026-12-14.md#limits) list every case. |
| Local and USB file management | **SOURCE + HOST, partial.** Jobs lists, reprints and deletes saved microSD uploads. When the installed service advertises `usb_jobs`, [Browse USB](../web/tests/test_network.cjs) lists folders and print files eight at a time. Save to microSD requests a copy. Printing needs a separate confirmation. |
| Trusted-LAN security model with session, origin, rate and audit behavior | **SOURCE + HOST, partial.** The [written model](SECURITY_MODEL.md) has a host check against the sources. Expiring bearer sessions, [sign-in cooldown and revocation on an access change](../web/tests/test_image_https.cjs), the [browser countdown](../web/tests/test_ui_motion.cjs), the `X-Deneb-Request` header, cross-origin refusal and the anonymous [activity record](evidence/PRODUCT_PARITY_2026-12-12.md) have host tests. The activity record names no user. |
| Redacted diagnostics, update, reboot, rollback and degraded-state UX | **SOURCE + HOST, partial.** Diagnostics download and [confirmed restart](../web/tests/check_restart.cjs) exist. The host test substitutes a recorder for reboot. Installed developer builds can opt in with `--release-check`. The manual button requests `https://deneb3d.dev/firmware/stable.txt` only when pressed, verifies the TLS certificate and hostname and displays the result. It defaults off and never downloads firmware. The Web UI has no update install or rollback. |
| Authoritative printer identity and safe motion controls | **SOURCE + HOST, partial.** Identity comes only from `M115`. Motion follows `manual_action_allowed`, and the [jog guard](evidence/PRODUCT_PARITY_2026-12-12.md) checks temperature. The print service homes an axis without a known position before it moves and [ends each move inside the machine](../printsvc/tests/test_manual_range.c). |
| Responsive, keyboard-usable, accessible presentation with readable errors across the supported browser matrix | **SOURCE + HOST, partial.** The [browser smoke test](#optional-browser-smoke-test) checks keyboard navigation, focus, layout, error messages and translated error history in Chromium, Firefox and WebKit. A [scan of every page and state](evidence/WEB_ACCESSIBILITY_2026-12-25.md) finds no WCAG 2.2 A or AA failure. Use with a real screen reader and verification on a printer remain open. |

### Optional browser smoke test

Run from the repository root on Linux with the Web host build tools, Node.js
22, lighttpd with `mod_proxy` and `mod_openssl`, OpenSSL and the browser
system libraries. Install the optional browsers once on the host. Normal
CTest and CI runs do not need Playwright.

```sh
mkdir -p build/browser-tools
npm install --prefix build/browser-tools --no-save --no-package-lock --ignore-scripts playwright@1.66.1
build/browser-tools/node_modules/.bin/playwright install chromium firefox webkit
```

The [check](../web/tests/check_browsers.cjs) runs offline. It serves the
generated image assets over loopback HTTPS with the host API stub, a
temporary certificate and a saved error in the fixture's print history.
It allows only GET requests to this server. The check answers the
Settings preference writes itself and sets the preference values that
Settings reads back.
In German and French it also follows Shift+Tab from the step field back
to Cancel Print at 360×740, 320×740 and 320×568. It rotates to 740×320
with a button focused and checks that each control stays in view below
the navigation bar. No printer button is activated.

```sh
cmake -S web -B build/ci-web -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-web --target deneb-api-upload-fixture
NODE_PATH="$PWD/build/browser-tools/node_modules" node web/tests/test_image_routes.cjs --browsers build/ci-web
```

Expect six `PASS` lines, each giving the engine version, viewport and five
languages. At 360×740 and 1280×800 the check reads idle status, tabs to
Settings, opens it with Enter, confirms reformatting is disabled and changes
the language. It opens Jobs in each language and checks the saved error
and empty current job. On Control it checks the build plate button names
and jog distances, then uses Tab, Space and Enter to select local step
sizes without requesting motion. It also checks for one page heading
and translated section headings on all five pages. In English it turns
on **Touch sounds** and **Reject jobs with G-code warnings** three
times each. It checks that the status stays busy until the read-back,
then shows “Saved” for a matching value, the changed message and the
current value for a different one, and no result after Retry follows a
failed read-back. It causes errors without sending a request and checks
that the message moves nothing, that it covers neither the navigation,
**Cancel Print**, the last button of the page nor the help link during an
outage, and that **Dismiss** returns the focus. In Chromium and Firefox it
also checks the navigation and the switches in a contrast theme. A failed
check exits nonzero.

## Browser languages and locale compatibility

The browser remembers its own selection of English, Dutch, German, French
or Simplified Chinese independently of the touchscreen. The locale API
keeps the browser keys, including the pairing prompt and heating label.
Clients using additional touchscreen labels must bundle the matching
[touchscreen catalog](../ui/locales).

## Deneb Extensions

- `GET /api/v1/deneb/events` — SSE stream. Changed status is sent at
  most four times a second. After 500 ms without a change the server
  sends a named `ping` event (18 bytes per idle heartbeat, up to 144
  bytes per second across four clients).
  A ping extends the browser's five-second deadline only after the
  first valid status. A missing server snapshot closes the stream.
  A status event carries `"print_interrupted":true` only while the
  print service holds an interrupted-print notice.
- `GET /api/v1/deneb/notices` (authenticated) — `{"print_interrupted":
  null | {...}, "update": null | {"version","previous","review"}}`. The print
  object has `name`, `uuid`, `source`, `progress`, `time_elapsed`,
  `time_total`, `started_at` and `last_saved_at` (UTC, ISO 8601), or is
  `{}` when the print service reports the notice but the card record
  cannot be read. When the service confirms dismissal of a reviewed
  interruption, the API returns `null` for status sampled before that
  confirmation, even if it arrives later or the record has disappeared.
  A different review or a later sample ends this suppression. For status
  without a sample time, suppression lasts only until the next frame.
  `last_saved_at` is the last save of the job record, also
  used as the history entry's `finished_at`. The record is saved only
  when progress moves, so after a pause it can be much older than the
  interruption. `update` is reported by the installed image only, for
  the running version in `/etc/deneb/version`. Both readable notices
  include a 64-character hexadecimal `review` value for dismissal.
- `POST /api/v1/deneb/notices/dismiss` (authenticated) — body
  `{"notice":"print_interrupted"}` or, on the installed image,
  `{"notice":"update"}`. Jobs also sends the selected notice's `review`
  in the same object. Existing clients can still omit it. A missing or
  changed record fails the review with 409 and `"outcome":"rejected"`.
  The print service checks the interruption again when applying the
  request. Replies 200 `Dismissed`, 400 for an invalid request, 409 when
  the service is unreachable or refuses, and 500 on an update removal error.
  Jobs refreshes the list after a reply and never retries a dismissal.
  Dismissal never resumes a print, moves the printer or heats it. The
  touchscreen closes an open notice when the service confirms the
  interruption has cleared or the update record disappears from an
  accessible settings directory. It keeps the notice open while the
  service reconnects or checks the card. See
  [RECOVERED_PRINT_UPDATE_NOTICE_2026-12-14](evidence/RECOVERED_PRINT_UPDATE_NOTICE_2026-12-14.md).
- `GET /api/v1/deneb/locale/{lang}` — browser labels (`web.*` and `status.heating`).
- `GET /api/v1/deneb/version` — actual Deneb build version
- `GET /api/v1/deneb/print_backend` — backend name, status and command
  endpoint URLs, `native_printsvc` and `native_only_route`
- `POST /api/v1/deneb/setup` — First-connect setup
- `POST /api/v1/deneb/auth` — Sign in. Five failed Web passwords in
  60 seconds pause new sign-ins for 15 seconds. The fifth failure and
  attempts during the pause return HTTP 429 with `Retry-After` and JSON
  `retry_after` in whole seconds, rounded up. Retrying does not extend
  the pause. The browser counts down without resending the password.

## Configuration

The [mDNS service](../web/init/deneb-mdns.init) reads these UCI options
at startup. The [image defaults](../image/packages/deneb-ui/files/deneb.config)
omit the `mdns` section, so the service uses the values below. To override
them, create the section with `uci set deneb.mdns=mdns` if absent, set the
desired options, run `uci commit deneb` and restart `deneb-mdns`. They change the
announcement only: `GET /api/v1/system` always returns the defaults.

| UCI option | Default |
| --- | --- |
| `deneb.mdns.enabled` | `1` (advertise) |
| `deneb.mdns.machine` | `deneb_um2c` |
| `deneb.mdns.firmware` | `4.0.0` |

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
