# HTTPS route audit for the installed Web service

2026-12-14 · Step 5, Phase 4 item 12 · **SOURCE + HOST**. There was no
printer access. No resource cost on the printer is claimed. The
[HTTPS record](WEB_HTTPS_2026-12-11.md) keeps the earlier proxy, pairing
and certificate tests.

## Route matrix

**SOURCE + HOST.** The [route test](../../web/tests/test_image_routes.cjs)
runs the real installed
[`lighttpd.conf`](../../image/packages/deneb-web/files/lighttpd.conf) with
the API built for the image's administration, a certificate from
`deneb-web-certificate` and the staged Web pages. It reads every API route
from the [route table](../../web/src/api_http.c), so a new route is tested
without editing the test. It also checks that the microSD reformat route
is in the table. Over HTTPS that route reaches the API, which refuses it
before Web setup (403), without a session once a password is set (401),
and with a session because no build can format (409). Plain HTTP refuses it
even with a session.

lighttpd's own refusals are HTML. The API always answers JSON or an event
stream, so the test can tell which one replied.

| Route class | Routes | HTTP port 80 | HTTPS port 443 |
| --- | --- | --- | --- |
| Browser pages | `/`, `/index.html`, `/maintenance.html`, `/assets/*`, other static paths | GET and HEAD: 301 to the same path on `https://`, without the query. Other methods: 403. With an `Authorization` header: 403 | Served. `.conf`, `.pem`, `.sh`, `.md`, `.txt`, `.init` refused on both ports |
| Web API reads | Every `GET /api/...` route, including settings, diagnostics and saved history | 403 from lighttpd, never redirected, also with a query string | Reach the API |
| Web actions and passwords | Every `POST`, `PUT` and `DELETE` `/api/...` route: setup, sign-in, both password changes, SSH, Wi-Fi, jog, release check, upload reservation, print and printer writes, and the microSD reformat route | 403 from lighttpd, also with the Web client's headers and a forged `X-Deneb-HTTPS: 1`. No password file and no activity record is written | Need `X-Deneb-Request: 1` and a same-origin browser; the API then applies pairing or the Web password |
| Event stream | `GET /api/v1/deneb/events` | 403 | Streams |
| Cura | Every `/cluster-api/v1/` route: printers, jobs, preview, actions, deletion, materials | Reach the API without a Deneb session. Browser `Origin` or Fetch Metadata: 403. `Authorization`: 403 | Reach the API. A supplied token must be a valid Web session for a material upload, otherwise 403, and for a print preview (`/preview` and `/preview_image`), otherwise 401. The other routes ignore it |

Dot segments and encoded dots cannot reach `/api/` through the Cura prefix.
lighttpd normalizes `/cluster-api/v1/../../api/...`,
`/cluster-api/v1/%2e%2e/...` and `//api/...` before it applies the
transport rules, so each is refused over HTTP. An encoded slash stays
encoded and reaches no API route.

HTTPS pages, Web API replies and Cura replies carry `X-Content-Type-Options`,
`X-Frame-Options` and `Referrer-Policy`. No reply, the event stream
included, sets a cookie or HSTS.
The staged pages and assets contain no `http://` or `ws://` address
and no protocol-relative link, so a page loaded over HTTPS loads nothing
over plain HTTP. The only `http://` string is the SVG namespace of the
inline icon, which the browser never fetches.

### Gap found and fixed

Stock Cura sends whole material files to `/cluster-api/v1/materials/`.
UltiMaker's material files are up to about 12 KiB, and a material upload
counts its form data too. lighttpd's 4 KiB default request limit applied to
these uploads. The proxy therefore refused a typical material upload with
413 before the API saw it, over HTTP and HTTPS. The earlier test sent a
material of a few hundred bytes and passed.

The fix allows multipart `POST` bodies of up to 128 KiB on the two
material routes, the most the [catalog parser](../../common/print/material_catalog.c)
reads of a material. Other routes keep 4 KiB, and the print upload routes
keep 50 MiB. Without a Web password, the route test saves a 12 KiB and a
64 KiB material over HTTP and a 12 KiB material over HTTPS. After a
password is set, it saves a 12 KiB material over HTTP without a session.
It refuses 128 KiB plus one byte, and a body over 4 KiB on a
non-multipart material request and on other Cura routes. With the
configuration from `main`, the first 12 KiB save failed with 413.

### Choices

- **The redirect drops the query.** No page reads a query string. The Web
  UI routes with the fragment, which browsers keep across a redirect.
  A query typed into a plain HTTP address has already crossed the
  network, so the redirect does not repeat it.
- **No HSTS.** Browsers ignore HSTS on a connection with a certificate
  error, which is every first visit to a self-signed printer. A user who
  trusts the certificate would get HSTS, and after a factory reset makes
  a new certificate the browser would block the page with no way past
  it. The HTTP redirect already moves browser pages to HTTPS, and
  `.local` names are shared by every device that claims them.
- **No cookies.** The Web client keeps its session token in the HTTPS
  origin's local storage and sends it in `Authorization`. lighttpd
  refuses that header on plain HTTP. `Secure`, `HttpOnly` and `SameSite`
  do not apply.
- The API and lighttpd both send `X-Content-Type-Options: nosniff`, so
  API replies repeat the value. Browsers read a repeated `nosniff` the same
  way, so this was left as it is.

**Mutation check.** Each of these changes to `lighttpd.conf` made the route
test fail: proxying `/api/` over HTTP, adding HSTS, redirecting every page
to `/`, accepting `Authorization` over HTTP, accepting a browser `Origin`
on Cura routes and accepting non-GET page requests over HTTP. Marking
plain HTTP requests as HTTPS did not fail it: plain HTTP already refuses
every `/api/` route and every `Authorization` header, so the marker
changes nothing a client can reach. The marker stays a second guard
for the API.

## Certificate

**SOURCE + HOST.** The [generator](../../image/packages/deneb-web/files/deneb-web-certificate)
runs `px5g selfsigned` with a P-256 key, ECDSA with SHA-256, a lifetime of
3,650 days from the printer clock, `extendedKeyUsage=serverAuth` and the
single name `deneb.local` as CN and SAN. The route test checks the
lifetime, the curve and the SAN.

- **Name.** The image sets the hostname `deneb`, so `deneb.local` matches
  the default name. A Wi-Fi settings file imported from USB can set
  another hostname; the certificate keeps `deneb.local`. Deneb's
  discovery publishes only Cura's `ultimakersystem-*.local` service name
  and no address for the hostname, so users open the Web UI by IP address
  and get a name warning in any case. An IP address cannot go into the
  certificate: DHCP can change it after the certificate is made. Adding
  the hostname would not remove the warning for those users, so the name
  stays as it is. The site explains the name warning.
- **When.** The [Web service](../../image/packages/deneb-web/files/deneb-web.init)
  runs the generator on every start, before lighttpd. It makes a
  certificate only if none exists. On the installed image startup enables
  the service, so the first boot makes it. RAM previews make one each
  time the Web UI is switched on after boot. A factory reset clears the
  writable overlay, and the next start makes a new one. An update keeps it
  through the [settings list](../../image/files/lib/upgrade/keep.d/deneb).
- **Clock.** The printer has no battery-backed clock. The certificate's
  dates come from the clock at the first start, and a clock that was
  never set reads 1970, which would make a certificate that expired in
  1980. OpenWrt's `sysfixtime` raises the clock at boot to the newest
  file time under `/etc`, which comes from the build (**SOURCE**, OpenWrt
  `base-files`; not checked on the printer). The generator
  now also refuses to make a certificate while the clock reads before
  2025-01-01 and leaves no identity. The Web service start then fails
  before lighttpd starts, so the Web UI and the Cura routes on port 80
  both stay unreachable until a later start after the clock is set. With `sysfixtime` the clock is already later,
  so an offline printer, also after a factory reset, gets a certificate
  that is valid from about the build date. The route test checks 0,
  one second before the limit and the limit.
  **Later result, 2026-12-22:** on a RAM boot with no network the clock
  stayed in 1970 and the Web UI was refused, because the files in a RAM
  image carry no build time
  ([record](RAM_PREVIEW_FOLLOWUP_2026-12-22.md#target--a-boot-with-no-network-time),
  [issue 673](https://github.com/jatmn/Deneb/issues/673)). The installed
  image has not been checked. The RAM preview's touchscreen now names the
  clock as the cause (**HOST**,
  [preview test](../../ui/tests/test_ram_preview.c); **TARGET** on one
  printer,
  [record](RAM_PREVIEW_THIRD_BOOT_2026-12-22.md#target--the-web-ui-switch-when-the-clock-is-not-set-issue-673)).
- **Expiry and loss.** Nothing renews it. It ends ten years after the
  first start, or earlier by as much as the clock lagged behind the real
  time. Removing `/etc/deneb/tls/server.pem` and restarting `deneb-web`
  makes a new one; a factory reset does the same.
- **Never shipped.** The image policy already refused `/etc/deneb/tls` in
  the image. It now also fails on a Dropbear host key in
  `/etc/dropbear/` and on any PEM private key in the root filesystem: the
  `BEGIN ... PRIVATE KEY` label followed by a body line, in any file,
  programs included. Programs that parse keys contain only the label and
  pass. The [self-test](../../image/check-image-policy-selftest.sh) passes
  such a library and a label-only file, and fails a stray EC, PKCS#8,
  OpenSSH or encrypted key, a key stored inside a program and a host key.

## Site

[The Web UI page](../../website/content/docs/web-ui.md#the-first-browser-warning)
now explains the first browser warning, the name warning by IP address,
how to compare the fingerprint, when the warning returns, the HTTP
redirect and why there is no HSTS. A new section says Cura uses plain HTTP,
what it sends unencrypted and that it needs no Web password. The quick
start links to it.

## Touchscreen fingerprint

2026-12-15 · **SOURCE + HOST**. No printer access.

**Settings → Network** ends with a **Web UI certificate SHA-256** card,
in the installed image, the RAM preview and the host build. It shows the
SHA-256 of the DER of the first certificate in `/etc/deneb/tls/server.pem`
as 32 uppercase pairs, eight to a row, the same pairs and order as
`openssl x509 -noout -fingerprint -sha256`. Without the file it says
"Not created yet". Any other failure says "Cannot read the certificate".
The screen reads the file each time it opens.
[`tls_fingerprint.c`](../../ui/src/tls_fingerprint.c) owns the reading
and parsing. It has no network access and no write path.

- **Hash.** The UI already links Deneb's
  [SHA-256](../../common/print/sha256.c) for print files, so the card adds
  no dependency. The UI does not link Mbed TLS.
- **File.** The directory and the file are each opened with
  `O_NOFOLLOW`, the file also with `O_NONBLOCK` so a FIFO cannot block the
  screen. Only a regular file of 1 to 8,192 bytes is read, and the bytes
  read must equal the size `fstat` gave. The P-256 certificate and key
  together are under 1 KiB. The file also holds the private key, so the
  copy is overwritten with zeros before the file is closed.
- **PEM.** The file must start with `-----BEGIN CERTIFICATE-----` and LF
  line ends. Every body line has 64 characters except the last, which has
  1 to 64, as the Mbed TLS writer in `px5g` and OpenSSL make them. The END
  line must follow. The base64 must be canonical: padding only at the
  end, zero bits under it, nothing outside the alphabet. The DER must be
  one SEQUENCE with a minimal definite length that covers every byte, of
  at most 4,096 bytes. Nothing after the END line is parsed.
- **Cost.** **SOURCE.** `tls_fingerprint.o` is 1,504 bytes of x86-64
  code at `-Os`. The read uses at most about 18 KiB of stack while the
  screen opens, and keeps no memory afterwards. Not measured on the
  printer.

**px5g.** OpenWrt v25.12.6's `px5g-mbedtls.c` (release 11) was built on
the host against Mbed TLS 3.6.7, the version and archive hash OpenWrt
pins. The unchanged generator script then made 200 certificates with
it. All 200 parsed, with DER of 418 to 421 bytes, and each fingerprint
equalled `openssl x509 -fingerprint -sha256` of the same file. The
certificate half of one of them is a test fixture. The px5g binary is
not built in CI.

**Tests.** `deneb-tls-fingerprint-tests` checks the px5g fixture and one
made by OpenSSL with the generator's settings against the fingerprints
OpenSSL 3.5.7 printed, and against the host's `openssl` when one is
installed. It checks every DER length from 2 to 4,104 bytes against a
direct hash, and refuses those over 4,096. It refuses a missing or changed BEGIN or END line, CR
line ends, blank lines, a short line before the last, lines wrapped at
63, 65 or 76 characters, a missing line, foreign characters inside the
signature, misplaced padding, non-zero padding bits, a non-SEQUENCE,
non-minimal and indefinite lengths and every cut of the file. It reads a
missing directory and a missing file as not created, and refuses a link
to the file, a linked directory, a dangling link, a directory, a FIFO, an
empty file, 8,193 bytes, a file that ends before its size, a read error
and an unreadable directory. Wrapped `read` and `close` show that the
copy is zero when the file closes, also after interrupted reads and a
failed read. `deneb-preview-tests` opens the Network screen without a
file, with the certificate and with a damaged file.

**Mutation check.** Each of these changes made a test fail: dropping
`O_NOFOLLOW` from the file or the directory, raising the size limit,
reading a missing file or directory as damaged, accepting a short read,
skipping or shortening the wipe, giving up on `EINTR`, ignoring a read
error, skipping the BEGIN or END check, allowing 76-character lines,
allowing a short line before the last or a blank last line, skipping the
alphabet check, the padding-bit check or the double-padding check,
accepting another DER tag, a non-minimal length or a length that does
not cover the data, skipping the DER check, raising the DER limit,
accepting a `/` in the file name, and changing the row breaks or letter
case. On the screen, swapping the two messages, leaving the card out or
changing a row break made the preview test fail. Removing the bound on the collected base64 failed only under
AddressSanitizer, as a stack overflow. Three checks survived because
another check refuses the same inputs: the regular-file check (every
other file type a test can make is refused by size or by `read`), the
empty-file check (the PEM check refuses zero bytes) and the
multiple-of-four check (the alphabet and DER checks refuse the rest).
They stay as direct guards.

The touchscreen capture of Network shows the top of the screen, so the
card is not in it.

## Offline size estimate

**SOURCE.** These are file sizes before filesystem compression, not printer
measurements.

| Item | Size | Source |
| --- | --- | --- |
| `mod_mbedtls.so` | 37,494 bytes; upstream 25.12.6 package 17.9 KB | The [SDK build](WEB_HTTPS_2026-12-11.md#openwrt-package-check); OpenWrt's package index |
| `px5g` | 12,312 bytes; upstream package 5.6 KB (version 13, the image pins 11) | Same |
| Mbed TLS library | 0 added | Already selected for Wi-Fi and the HTTPS client |
| `mod_redirect` | Built into the base `lighttpd` | Same |
| Certificate generator and the HTTPS blocks of the configuration | 1,322 and 1,373 bytes | This repository |
| This change's configuration | 324 bytes | `lighttpd.conf` from 4,448 to 4,772 bytes |
| Writable storage | 885 to 889 bytes for `server.pem` | Three host runs of the generator with the OpenSSL stand-in |

The HTTPS-only packages add about 50 KB uncompressed, or about 24 KB as
packages. The [development image](https://github.com/jatmn/Deneb/actions/runs/49471496746)
on `319359d` lists the same package set. Its artifact is a RAM image and
has no per-file sizes, so the squashfs cost stays a printer measurement.

## Target measurement procedure

**PLANNED.** Steps 1, 3, 4 and 5 can run on the wired RAM preview, which
has the sampler and the same lighttpd, TLS module and generator. Repeat
all six on the installed image when it boots; the preview has no
writable overlay, uploads or Cura routes. Use a TLS 1.3 client, a
trusted network, an idle printer with no alerts and the [measurement rules](IMAGE_WORKFLOWS_2026-12-12.md#collecting-the-missing-evidence).
Record only aggregate numbers.

1. **Flash.** On the printer, record `ls -l` of `mod_mbedtls.so`, `px5g`,
   the generator and `lighttpd.conf`. On the build host, compress the same
   files from the build tree with the image's squashfs options and record
   the compressed size.
2. **Writable storage.** On the installed image only, run
   `df -k /overlay` before and after the first Web start, and `ls -l /etc/deneb/tls/server.pem`.
3. **First start.** Run
   `/usr/libexec/deneb-web-certificate /tmp/deneb-cert-test` on the console
   three times, removing the directory between runs. Read `/proc/uptime`
   before and after each run for the elapsed time.
4. **Memory and CPU.** Follow the
   [four-connection check](../../image/README.md#checking-four-live-connections)
   and take `deneb-sample-services` samples for `idle`, `sse1`, `sse4` and
   `drain`. lighttpd's private memory and CPU ticks between `idle` and
   `sse4` give the cost of four TLS streams.
5. **Handshakes.** From the host, open 50 new TLS connections in a row,
   one at a time, to `https://PRINTER_IP/maintenance.html` with the saved
   certificate. Sample lighttpd before and after with the `poll` label.
   The CPU tick difference divided by 50 is the cost of one handshake.
6. **Upload.** On the installed image only, send one 10 MiB G-code file
   through the browser and one through Cura over HTTP. Sample with
   `upload` during each and compare lighttpd's CPU ticks per MiB.

Discard a run with a restart, a missing service or an alert. Repeat each
window three times.

## Commands

```sh
cmake -S web -B build/ci-web -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-web --parallel
ctest --test-dir build/ci-web --output-on-failure -R 'image-(routes|https)|proxy-upload'
bash image/check-image-policy-selftest.sh
cmake -S ui -B build/ci-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-ui --parallel
ctest --test-dir build/ci-ui --output-on-failure -R 'tls-fingerprint|preview'
```

The route test passed with Debian lighttpd 1.4.79 and the OpenSSL module.
It also accepts the pinned `px5g` as a third argument, like the HTTPS test.

## Remaining target gates

- Run the procedure above on the printer and record the numbers.
- Retest every route class, including the reformat route, on the
  installed image, and a stock Cura material upload over HTTP.
- On the installed image and the RAM preview, check that
  **Settings → Network** shows the same fingerprint as the browser's
  certificate viewer and as the console command, and a new one after a
  factory reset.
- On the first boot of the installed image with no network, check the
  clock before the Web service starts and the certificate's dates after.
