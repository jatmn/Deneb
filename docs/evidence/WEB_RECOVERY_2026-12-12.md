# Deneb Web recovery, 2026-12-12

**SOURCE + HOST.** Step 6 used a temporary Unix socket, a stub backend,
loopback clients and fake settings helpers. The printer was off. The
[image proxy](../../image/packages/deneb-web/files/lighttpd.conf) ran
with the host OpenSSL adapter and temporary ports. This extends the
[HTTP lifecycle check](WEB_API_LIFECYCLE_2026-12-11.md) to the image
HTTPS configuration.

## Results

The Web Debug host build with `BUILD_HOST_STUB`, `DENEB_IMAGE_STORAGE`
and `DENEB_IMAGE_ADMIN` enabled passed ten CTests. A second build with the regular
host stub and local ZeroMQ headers passed all thirteen CTests. The
[image HTTPS test](../../web/tests/test_image_https.cjs)
used the following checks.

- Four live HTTPS status streams occupied four additional descriptors in
  the API. The fifth request received HTTP 503 before any event. The
  eight-connection proxy ceiling and four-stream API ceiling stayed fixed.
- A fake password helper waited for the client to release it. During the
  wait, a concurrent administration request received 503, an HTTPS
  printer request and HTTP Cura poll succeeded, and each live stream
  delivered a keepalive. The original settings operation then succeeded.
  In the image, the event loop checks authorization. One worker runs
  the accepted operation independently of the upload worker.
- Both the API and proxy returned to their starting descriptor counts
  after the clients disconnected. With four streams open again, stopping
  the API closed the streams and left the proxy serving the standalone
  [connection help page](../../web/www/maintenance.html). After the API
  restarted, four streams and Cura worked again. Both processes returned
  to their original descriptor counts. No system restart was needed.
- All five served CSS and JavaScript filenames matched SHA-256 hashes of
  their bytes. HEAD returned a validator and an empty body. A conditional
  GET with that validator returned 304. The assets were immutable.
  The entry page, recovery page, REST and event responses were no-store.
  A temporary staged image install contained the five assets and two pages.
- The proxy denied a multipart request above 4 KiB outside print upload
  routes. The two Cura job paths passed a larger malformed body to the
  API and rejected declared bodies above 50 MiB at the proxy. Known-length
  uploads still stream. The existing upload lifecycle suite also passed.

The browser tests covered a failed REST fallback after losing live events,
a late failure after reconnection, and suppressing stale controls until
status recovers. The recovery page has no scripts, API dependencies or
actions. It requires a working proxy with Web pages enabled.

## Decisions and remaining checks

Keep the current Unix socket proxy. The API owns its socket while holding
the existing process lock. The procd init script no longer independently
unlinks it or stops processes by executable name. Access logging stays off
to avoid recording session URLs and generating unbounded writes. Idle
keepalive connections have a two-second limit. The existing 30-second
read and write idle limits still apply during transfers.

**TARGET pending.** Repeat the lifecycle matrix on the installed image
with its TLS module and service manager. Compare idle, streaming, polling,
upload and recovery memory, CPU and descriptor costs against a measured
baseline. The host test cannot establish the zero-regression budget.
A smaller FastCGI or SCGI adapter remains an unmeasured alternative.
No transport migration or installed-service restart was tested.
