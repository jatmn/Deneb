# Network security model

This is the security model of the Deneb image on a network: what can reach
the printer, what a Web password protects and what it does not. The
[public page](https://deneb3d.dev/docs/network-security/) states the same
model for users. The retired two-file install has its own exposure,
described in [SECURITY.md](../SECURITY.md).

**Evidence.** The inventory below is **SOURCE**: it comes from the image
recipe, the lighttpd configuration and the C sources.
[`tools/check-security-model.sh`](../tools/check-security-model.sh) compares
every table marked *checked* with those sources and fails on a difference,
a new listener or a new route. CI runs it and its self-test in
`policy-validation` (**HOST**). The request probes in the
[dated record](evidence/SECURITY_MODEL_2026-12-14.md) are **HOST**. No
part of this model has been tested on an installed printer; the
[remaining checks](#remaining-target-checks) are **TARGET** gates.

## The model

Deneb's network control is for a **trusted local network**: one you
control, where everyone who can connect may operate the printer. Do not
forward a port to the printer, put it on a guest or public network or
expose it to the internet. The image has no firewall.

- **Cura routes are open.** Anyone who can reach the printer can upload
  and start a print, pause, resume or abort it, remove a queued job and
  save material profiles on an approved microSD card. A Web password does
  not change this. Cura uses plain HTTP on port 80.
- **Reads are open.** Printer state, the current job, system information
  including the last 20 lines of the system log, materials and the Cura
  job list need no sign-in, also when a Web password is set. System
  information includes the printer ID, which contains the Ethernet address.
  The network route tells whether Ethernet and Wi-Fi are on and connected,
  never the Wi-Fi name or password. The log can contain the Wi-Fi name,
  because the system logs each attempt to join.
- **Before Web setup**, the REST API allows cancellation but refuses
  other printer controls and print uploads. Cura routes stay open.
- **Open Access** lets anyone on the network heat, move, upload
  and control prints over HTTPS. They can also change
  Wi-Fi, switch SSH on and log in as `root` with the public default
  password `deneb` until the owner changes it.
- **A Web password** protects REST writes, the event stream, saved print
  history and every administration action. It is accepted only over
  HTTPS.
- **HTTPS encrypts browser traffic. It does not decide who may use the
  printer.** The printer makes its own self-signed certificate, so the
  first visit relies on the user comparing its fingerprint.

## Owner decisions

| Decision | Date | Recorded in |
| --- | --- | --- |
| Network control is for a trusted LAN. Authentication for network control is not a condition for the first release; it stays a Phase 6, Part B feature | 2026-12-10 | [Roadmap Phase 4 item 9](PLATFORM_MODERNIZATION_ROADMAP.md#phase-4---independent-firmware-product) |
| The site must state this trust model before an image is offered | 2026-12-10 | Phase 4 item 9 |
| Stock Cura saves material profiles without a Deneb session, also when the Web UI has a password, and only to an already approved microSD card | 2026-12-14 | Phase 4 item 9 |
| SSH is a standard feature, off after an install and a factory reset. `root` has the default password `deneb`, never empty. Open Access lets anyone on the LAN switch SSH on and log in until the password changes; the owner accepts this on a trusted LAN and both switches must warn | 2026-12-10 | Phase 4 item 10 |
| The Web UI uses HTTPS with a certificate the printer makes itself. The Cura routes keep working over HTTP | 2026-12-10 | Phase 4 item 12 |
| The Web pages are on after an install. Switching them off on the touchscreen leaves the REST API and Cura working | 2026-12-10 | [Part B](PLATFORM_MODERNIZATION_ROADMAP.md#part-b---denebs-own-features) |
| Open Access would let anyone on the LAN request SD card formatting. Formatting needs confirmation and a red warning and is refused during a print. No build has a formatter yet ([open decision](PLATFORM_MODERNIZATION_ROADMAP.md#open-owner-decisions)) | 2026-12-10 | Part B |
| Networking is client only: no access point, DHCP server or DNS server | 2026-12-09 | Part A, dropped functions |

## Network listeners

*Checked.* "on" starts at boot, "off" does not, and "switch" means the
touchscreen starts it. The standard RAM monitor starts none of these.
Addresses are the configured ones: lighttpd and mDNS bind IPv4 only.
Dropbear's configuration names no interface, so it accepts every address,
IPv6 included.

<!-- check-security-model:listeners -->
| Listener | Program | Address | Installed image | RAM preview | What it serves |
| --- | --- | --- | --- | --- | --- |
| `tcp/80` | `lighttpd` | `0.0.0.0` | `on` | `off` | Plain HTTP. Proxies the Cura routes, sends page requests to HTTPS and refuses the rest of the Web API |
| `tcp/443` | `lighttpd` | `0.0.0.0` | `on` | `switch` | HTTPS pages, Web API and Cura routes. The RAM preview serves a read-only dashboard: GET only, four API routes |
| `udp/5353` | `deneb-mdns` | `0.0.0.0` | `on` | `off` | Cura discovery |
| `tcp/22` | `dropbear` | `any` | `off` | `off` | SSH. The touchscreen and Web switches start it and keep it on across a reboot |
<!-- /check-security-model -->

*Checked.* Loopback-only listeners. Any process on the printer can use
them without credentials. Every Deneb service runs as `root`.

<!-- check-security-model:loopback -->
| Listener | Program | Address | Purpose |
| --- | --- | --- | --- |
| `tcp/5555` | `deneb-printsvc` | `127.0.0.1` | Printer status publisher |
| `tcp/5556` | `deneb-printsvc` | `127.0.0.1` | Printer command replies, including motion, heating and jobs |
| `tcp/5549` | `deneb-dfsvc` | `127.0.0.1` | Digital Factory status, only while the connector runs |
| `tcp/5547` | `deneb-api` | `127.0.0.1` | Digital Factory bridge, only during a touchscreen pairing action |
<!-- /check-security-model -->

lighttpd reaches `deneb-api` through `/var/run/deneb-api.sock`. On the
image the socket mode is `0600`, so only `root` can connect. lighttpd sets
`X-Deneb-HTTPS: 1` on HTTPS requests and clears it on HTTP; the API
trusts the marker because no other user can reach the socket.

The printer also makes outgoing connections. None of them accepts a
connection from the network. The NTP client holds one random UDP port for
the replies:

- DHCP on Ethernet and the Wi-Fi station, and NTP to the OpenWrt pool.
- Only an installed developer build with `--release-check` offers **Check
  for update**. Each press requests `https://deneb3d.dev/firmware/stable.txt`
  once, with no printer identifier or credentials. The connector verifies
  the hostname and certificate chain against the system CA bundle and
  refuses redirects. The site can name a version or report `none`. This
  information is unsigned and never authorizes a download or installation.
- The Digital Factory connector, when paired (below).

## Transport rules

lighttpd applies these before the API sees a request. The
[HTTPS record](evidence/WEB_HTTPS_2026-12-11.md) and
[`test_image_https.cjs`](../web/tests/test_image_https.cjs) test them
(**HOST**). The [route matrix](../web/tests/test_image_routes.cjs) runs the
installed `lighttpd.conf` and sends every route of the same route table
over both ports ([record](evidence/WEB_HTTPS_ROUTES_2026-12-14.md)).
The check below confirms it still reads that table.

| Request | HTTP, port 80 | HTTPS, port 443 |
| --- | --- | --- |
| Pages and assets | GET and HEAD redirect to HTTPS. Other methods: refused | Served to anyone |
| `/legal/`, the license notices in `/usr/share/doc/deneb/` | Same as pages | Served to anyone, read-only, while the Web pages are on |
| `GET /api/v1/system`, which Cura reads when a person adds the printer by address | Passed to the API | Passed to the API |
| `/api/`, everything else | Refused | Passed to the API |
| `/cluster-api/v1/` | Passed to the API | Passed to the API |
| Any request with an `Authorization` header | Refused | Allowed |
| `/api/` writes without `X-Deneb-Request: 1`, or with `Origin: null` | Refused | Refused |
| `/cluster-api/v1/` with a browser `Origin` or `Sec-Fetch-Site` header | Refused | Refused |
| Cross-site browser requests and `OPTIONS` | Refused | Refused |
| `.conf`, `.pem`, `.sh`, `.md`, `.init` and, outside `/legal/`, `.txt` files | Refused | Refused |

The header and origin rules stop a web page in a LAN user's browser from
driving the printer, Cura routes included. They do not stop a program on
the network, which can send any header. lighttpd allows eight connections
and 30-second idle limits.

*Checked.* Request body limits in KiB. Only multipart POSTs get the larger
limits; every other request keeps the default. The check fails on a
limit set under any other condition than an exact URL, and on any limit
in the preview configuration other than its single default.

<!-- check-security-model:upload-limits -->
| Request | KiB | Use |
| --- | --- | --- |
| `default` | `4` | Every other request |
| `/api/v1/print_job` | `51200` | Web upload and print |
| `/cluster-api/v1/print_jobs` | `51200` | Cura upload and print |
| `/cluster-api/v1/print_jobs/` | `51200` | Same |
| `/cluster-api/v1/materials` | `128` | Cura material profile; the API reads at most 128 KiB of one |
| `/cluster-api/v1/materials/` | `128` | Same |
<!-- /check-security-model -->

## Who may do what

`deneb-api` has three states. The installed image starts **unconfigured**.
First Web setup chooses a password or Open Access and needs a one-use
pairing code. Anyone at the touchscreen can create one under **Settings →
Access and storage → Web UI pairing code** while the Web pages are on.
`deneb-api --pair` prints one on a private printer terminal: a serial
console, or SSH after it is switched on. The RAM preview creates no codes.

| Action | Unconfigured | Open Access | Web password |
| --- | --- | --- | --- |
| Cura routes, over HTTP or HTTPS | Anyone | Anyone | Anyone |
| Browser pages | Anyone | Anyone | Anyone; the page asks for the password |
| REST reads, including the log tail | Anyone | Anyone | Anyone |
| Event stream | Anyone | Anyone | Session |
| REST printer writes | Cancellation only | Anyone | Session |
| Saved print history | Refused | Anyone | Session |
| Recent LAN activity | Refused | Anyone | Session |
| Interrupted-print and update notices: read or dismiss | Anyone | Anyone | Session |
| Administration: Wi-Fi, SSH on or off, touch sound, diagnostics, free storage, saved uploads, USB print files, update check, upload reservation, extruder jog, microSD reformat, restart | Refused | Anyone | Session |
| Set the Web password or choose Open Access | Pairing code | Pairing code | Session |
| Change the SSH password | Refused | Pairing code | Session |

- A session comes from signing in with the Web password over HTTPS. It
  lasts 30 days. The API keeps the eight newest in memory, and a restart
  of the API ends them all. Changing the Web password or switching access
  mode ends previous sessions and live feeds. Setup issues a fresh token.
  The API discards Web print uploads awaiting dispatch. Already dispatched
  actions and Cura uploads continue.
- The Web password is stored as a SHA-256 crypt hash in
  `/etc/deneb/web-auth.conf` (mode `0600`). An MD5 Digest hash of the
  same password is stored for UltiMaker API compatibility. The API
  ignores the faulty hash (`digest_ha1`) that earlier builds stored and
  saves a new one at the next Web sign-in.
- HTTP Digest, over HTTPS only, accepts the same password for the user
  `operator` on every route that needs a session, except the event
  stream. `POST /api/v1/auth/request` replaces both with a random user
  name and key until the Web password is set again. A name and key that
  were given out before setup or in Open Access also end when Open Access
  does. `operator` then works again from the next Web sign-in.
- Five wrong passwords within 60 seconds pause new sign-ins for
  15 seconds across all clients. Web sign-in and Digest share this
  limit, which the API counts in memory. A successful Web sign-in, a
  change of password or access mode, or an API restart clears it. A
  correct Digest answer does not: a client that sends one with every
  request would keep clearing the count for someone who is guessing.
  During a pause both return HTTP 429, also for the correct password.
  Retries do not extend it. Existing sessions, pairing and Cura keep
  working.
- A Digest answer counts only if its user name and nonce are valid. An
  unknown or expired nonce, a malformed header and a `uri` that names
  another path are refused without checking the answer. Until its nonce
  expires after five minutes, a captured header still opens the same
  method and path, with any body.
- The Web password only has to be non-empty. The SSH password
  must be 8 to 63 printable ASCII characters.
- The browser keeps the session in the HTTPS origin's local storage. The
  event stream carries it as a query parameter. Access logging is off.
- A pairing code is 16 hexadecimal digits, lasts five minutes and is
  used once. A new code replaces the last one, whichever way it was
  created. The touchscreen removes the code from the display once it is
  used or replaced, when it expires, and when the page closes. A code is
  never logged.

*Checked.* API writes with no route authentication. Each handler applies
the rule in the last column.

<!-- check-security-model:open-writes -->
| Route | What it does | Handler rule |
| --- | --- | --- |
| `POST /api/v1/auth/request` | UltiMaker API pairing: issues Digest credentials | Unconfigured, Open Access or a session |
| `POST /api/v1/deneb/setup` | First setup and later password or Open Access changes | HTTPS, then a pairing code or a session |
| `POST /api/v1/deneb/auth` | Sign in with the Web password | HTTPS and the correct password |
| `POST /cluster-api/v1/materials` | Save a material profile | An approved, writable microSD card. Credentials, if sent, must be a valid session |
| `POST /cluster-api/v1/materials/` | Same | Same |
| `POST /cluster-api/v1/print_jobs` | Upload a job. It starts unless a material or nozzle conflict waits for confirmation | None |
| `POST /cluster-api/v1/print_jobs/` | Same | None |
| `PUT /cluster-api/v1/print_jobs/` | Pause, resume, abort, or continue or cancel a pending job | The job's UUID |
| `DELETE /cluster-api/v1/print_jobs/` | Remove a queued job. **Aborts a matching active print** | The job's UUID |
<!-- /check-security-model -->

*Checked.* Routes that need a session when a Web password is set.
Open Access accepts them from anyone over HTTPS. Before setup, the
REST API refuses saved history and returns HTTP 403 for printer writes
except `stop`, `abort` and `cancel`, and `validate_header`, which only
checks a G-code header. A Web print upload is refused as
soon as its headers arrive, before it can acquire a card or a spool file.

<!-- check-security-model:auth-routes -->
| Route | What it does |
| --- | --- |
| `GET /api/v1/auth/verify` | Tests credentials |
| `GET /api/v1/deneb/print_jobs` | Current, pending and saved jobs. Refused before setup |
| `PUT /api/v1/print_job/state` | Pause, resume or cancel |
| `POST /api/v1/print_job` | Upload and start a print |
| `PUT /api/v1/printer/bed/temperature` | Heat the bed |
| `PUT /api/v1/printer/heads/0/extruders/0/hotend/temperature` | Heat the nozzle |
| `PUT /api/v1/printer/bed/pre_heat` | Preheat the bed |
| `PUT /api/v1/printer/heads/0/position` | Move the head, within the print service's manual-motion guard |
| `POST /api/v1/printer/heads/0/position` | Same |
| `PUT /api/v1/printer/led` | Lights |
| `PUT /api/v1/printer/led/brightness` | Lights |
| `POST /api/v1/printer/validate_header` | Check a G-code header |
| `GET /api/v1/deneb/notices` | The interrupted-print and update notices |
| `POST /api/v1/deneb/notices/dismiss` | Dismiss one of those notices |
<!-- /check-security-model -->

The check reads only the route table's authentication flag. Two GET
routes also check inside their handler, which the check cannot see:

- `GET /api/v1/deneb/events`, the event stream, has no flag but needs a
  session when a Web password is set.
- `GET /api/v1/deneb/print_jobs`, listed above, is refused before setup,
  when route authentication would let it through.

*Checked.* Administration routes, built only into images with
administration. They also need HTTPS and a finished setup.

<!-- check-security-model:admin-routes -->
| Route | What it does |
| --- | --- |
| `GET /api/v1/deneb/admin` | SSH state, SD card state and layout, restart availability and touch sound |
| `PUT /api/v1/deneb/admin/touch-sound` | Save the touchscreen feedback preference on the visible installed Web UI. Never plays a tone |
| `PUT /api/v1/deneb/admin/ssh` | Switch SSH on or off |
| `PUT /api/v1/deneb/admin/password` | Change the SSH `root` password |
| `PUT /api/v1/deneb/admin/reject-job-warnings` | Reject or allow warnings on the next job check. Only available with installed Web pages enabled. Mandatory refusals always apply |
| `PUT /api/v1/deneb/admin/wifi` | Join another Wi-Fi network. Refused during a print |
| `GET /api/v1/deneb/admin/activity` | Up to five recent LAN write attempts, newest first |
| `GET /api/v1/deneb/admin/diagnostics` | Versions, status, last fault and up to 50 filtered print service log lines. No file names, network details or passwords |
| `GET /api/v1/deneb/admin/profile` | Configured nozzle size and material labels, read on the settings worker |
| `POST /api/v1/deneb/admin/upload` | Reserve an upload key |
| `GET /api/v1/deneb/admin/storage` | Free print storage on the card, or why it cannot be used |
| `POST /api/v1/deneb/admin/files` | List stored G-code uploads, eight at a time |
| `PUT /api/v1/deneb/admin/files` | Delete a selected upload while idle |
| `POST /api/v1/deneb/admin/files/inspect` | Read a selected upload's declared nozzle, material, print time and build volume status. Complete in-volume bounds include X, Y and Z spans in micrometres (`size_x_um`, `size_y_um`, `size_z_um`). |
| `POST /api/v1/deneb/admin/usb` | List up to eight USB print files and folders or count firmware verdicts on the visible installed Web UI. The firmware scan accepts no path, returns no file names and cannot install |
| `PUT /api/v1/deneb/admin/usb` | Save a selected USB print file to the approved card while idle. No overwrite or print |
| `POST /api/v1/deneb/admin/reprint` | Submit a saved G-code upload with a printer-issued reservation |
| `PUT /api/v1/deneb/admin/conflict` | Continue or cancel the displayed waiting job after a configuration mismatch |
| `POST /api/v1/deneb/admin/jog` | Prepare a 1 mm feed or retraction |
| `PUT /api/v1/deneb/admin/jog` | Confirm it within five seconds |
| `POST /api/v1/deneb/admin/ack-file-refusal` | Acknowledge the current file rejection using the exact decimal string `file_refusal_id` from live printer status. Leaves other faults and print history intact. |
| `POST /api/v1/deneb/admin/format` | Offer to reformat the microSD card: a one-use confirmation for 60 seconds. Refused during a print and in every build today, which has no formatter |
| `PUT /api/v1/deneb/admin/format` | Confirm the reformat, which erases the card |
| `POST /api/v1/deneb/admin/restart` | Prepare a restart for 15 seconds on a visible installed Web UI with completed setup and verified cold idle |
| `PUT /api/v1/deneb/admin/restart` | Spend the one-use confirmation with the same Web credentials. Recheck cold idle and exclude new work through restart |
<!-- /check-security-model -->

*Checked.* Optional administration routes also require their own build
switch. The [image policy](../image/check-image-policy.sh) requires the
release route, both clients and the connector together only with the
installed build opt-in. It rejects these features in all other profiles.

<!-- check-security-model:optional-routes -->
| Route | Switch | What it does |
| --- | --- | --- |
| `POST /api/v1/deneb/admin/release` | `DENEB_RELEASE_CHECK` | Check the stable version on demand from HTTPS Settings |
<!-- /check-security-model -->

Every other route in the [route table](../web/src/api_http.c) is a GET
with no route authentication.

## Facts the check reads

*Checked.*

<!-- check-security-model:facts -->
| Fact | Value | Meaning |
| --- | --- | --- |
| `http-proxy` | `/cluster-api/v1/ =/api/v1/system` | What lighttpd passes to the API over HTTP: one prefix, and one path (`=`) that is not a prefix |
| `https-proxy` | `/api/ /cluster-api/v1/` | Prefixes passed to the API over HTTPS |
| `write-header` | `X-Deneb-Request: 1` | Header every `/api/` write needs |
| `max-connections` | `8` | lighttpd connection limit |
| `api-socket-mode` | `0600` | Mode of the API socket on the image |
| `ssh-root-password-login` | `on` | Dropbear accepts a password for `root` |
| `ssh-default-password` | `deneb` | The shipped `root` password |
| `ssh-password-length` | `8-63` | Accepted length of a new SSH password |
| `firewall` | `none` | The image build forbids `firewall4` and `nftables` |
| `session-days` | `30` | Session lifetime |
| `sessions-kept` | `8` | Sessions the API keeps |
| `pair-code-seconds` | `300` | Pairing code lifetime |
| `badge-seconds` | `15` | How long the LAN badge stays after a request |
| `activity-records` | `128` | Records the activity file holds |
| `route-matrix-table` | `web/src/api_http.c` | The route table the HTTPS route matrix tests |
| `route-matrix-material-kib` | `128` | The material limit the route matrix tests |
| `release-check-builds` | `image/packages/interactive.mk` | Image build files that name the CMake release check switch |
| `release-check-default` | `OFF` | Manual release check before explicit installed build selection |
<!-- /check-security-model -->

## SSH

Dropbear listens on port 22 when switched on, with password login for
`root`. The image ships the default password `deneb` and no host key;
Dropbear makes one RSA key on first start. The touchscreen
(**Settings → Access and storage**) and the Web UI switch SSH on and off.
Switching it off refuses new connections. A session that is already open
stays until it ends or the printer restarts.
The setting survives a reboot and an update between Deneb images. The
roadmap requires a factory reset to clear it; no image links the reset
yet. A `root` login controls the whole printer, flash
included. [Administration record](evidence/IMAGE_ADMIN_SETTINGS_2026-12-12.md):
**HOST**.

## Digital Factory

The connector is off after an install. Pairing from the touchscreen
(**Settings → Digital Factory**) enables and starts it; disconnecting
stops and disables it. It opens one outgoing TLS WebSocket to
`api.ultimaker.com` and verifies the server against the system CA file.
It listens only on loopback. While paired, whoever controls the UltiMaker
account can start prints, pause, resume and abort them and rename the
printer, from outside the LAN. The connector sends print actions to the
API over its socket as Cura routes. It handles rename locally by updating
the printer name, system hostname and Wi-Fi DHCP hostname. It leaves
the wireless station settings alone. See the [client and reconnect
checks](evidence/DF_CLIENT_SOAK_2026-12-12.md).

The installed connector omits the firmware update capability and replies
with a failure if asked to update. The stock bridge forwards those
requests to the stock menu only while the printer is idle. The
[host response test](../dfsvc/tests/test_response.c) checks the advertised
capabilities and sends `update_firmware` in both configurations.
The image has not been tested with a real account.

## Discovery

`deneb-mdns` answers Cura's `_ultimaker._tcp.local.` queries and
announces the printer on UDP port 5353. The record carries an instance
name made from the Ethernet or Wi-Fi MAC address, the printer name, its
IPv4 address, the machine name and a firmware version, and points Cura at
port 80. Multicast DNS stays on the local link. Setting
`deneb.mdns.enabled=0` in UCI stops it; there is no touchscreen switch.

## Activity record and LAN badge

This is what exists today. It is not an audit log.

- `deneb-api` appends a record for every matched POST, PUT or DELETE
  route, including denials before Web setup. Cura material saves,
  `/api/v1/auth/` routes and sign-in are left out.
- A record holds a monotonic time, `routed` or `denied`, a group
  (`cluster`, `settings`, `job` or `printer`) and the method. It holds no
  address, user, path or request data.
- `routed` means the route matched and its authentication passed. The
  handler can still refuse, and the printer may not act.
- The file `/tmp/deneb-remote.activity` (mode `0600`) holds 128 fixed
  records and starts over when full. A reboot clears it.
- The Status screen shows **LAN request** for 15 seconds after the latest
  record. On the installed touchscreen, tap the badge or open
  **Maintenance → Diagnostics → LAN requests**. The five newest available
  records show age, group, method and routing decision. **Cura API**
  labels the cluster route group. It does not identify the client.
- Installed [Web administration](WEB_UI.md#api-compatibility) reads the
  same five most recent available records over HTTPS after setup.
  Reading them adds no record and does not extend the LAN badge.
- Not recorded: reads, requests lighttpd refuses, unknown routes, SSH
  logins and the touchscreen's own actions.

[Activity record](evidence/PRODUCT_PARITY_2026-12-12.md): **HOST**. The
Part B goal of knowing who controls the printer remotely is not met.

## What Deneb does not protect against

- Anyone on the network using the Cura routes, reading status, job
  names and the log tail, or watching and changing Cura's plain HTTP
  traffic.
- Anyone on the network cancelling through the REST API before setup,
  using all controls in Open Access and taking SSH in Open Access until the
  default password changes.
- Slow password guessing. The sign-in limit still allows about 20
  guesses a minute. Another client can trigger a pause for everyone on
  the network, also by retrying an old password.
- A first visit to a certificate the user did not compare.
- Programs on the printer: the loopback buses have no credentials.
- Anyone with the Digital Factory account while the connector is paired.
- Physical access: the touchscreen, USB setup files and the serial
  console are trusted.

## Remaining TARGET checks

The first four passed on the installed image in an
[emulated printer](evidence/INSTALLED_IMAGE_EMULATION_2026-12-24.md#network-and-access)
(**HOST**). All five remain open on a printer.

- Scan the installed image over IPv4 and IPv6 and compare the open ports
  with the listener table, with SSH off and on.
- Run the route matrix and the request probes against the installed
  image in all three states.
- Verify both SSH switches, the password change and persistence.
- Show that the badge appears for a LAN request and that the activity file
  never holds an address or request data.
- Pair Digital Factory with a real account and confirm the outgoing
  connection is the only new one.
