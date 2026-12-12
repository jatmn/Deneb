# Web API request and response lifetimes

2026-12-11 · Step 6 · **SOURCE + HOST**. The printer was off.

## Reproduction

An isolated Linux build of the API fixture at `e035522` replied with HTTP
200 to a printer status GET whose first write stopped in the middle of the
Host header. A second probe connected an idle local Unix socket and a reader
that requested a 64 KiB synthetic locale then stopped reading. The fixture
limited the response socket's send buffer to 4 KiB. Neither client had a
timeout and both stayed open during the measurement.

| Observation | Before | With the change |
| --- | ---: | ---: |
| Response before the end of the headers | 200 | None |
| Idle API file descriptors | 7 | 7 |
| API descriptors with both peers connected | 9 | 9 |
| API descriptors 31 seconds later | 9 | 7 |

These observations used the production 30-second deadline on the changed
code. They isolate two upstream connection failures. They do not establish
the cause of the earlier four-client starvation on the printer.

## SOURCE

The API's event loop now accounts for sockets waiting for a request and
sockets blocked writing a response. Eight slots match the proxy connection
limit. When all eight slots are occupied, the API attempts a single
nonblocking HTTP 503 write and closes the socket. A stalled client may
receive a partial response or none. A complete first read uses the existing stack buffer. Only incomplete
requests allocate a saved 8 KiB buffer. The request deadline starts at
acceptance, so fragmented writes cannot extend it indefinitely. Blocked
responses have a separate progress deadline that resets when a write moves
bytes. Both deadlines participate in the epoll wait even at idle.

The Unix-socket protocol expects HTTP/1.0 or HTTP/1.1 with CRLF framing
and a single decimal Content-Length for a body. Lighttpd decodes chunked
input. The API waits for the declared ordinary body and rejects malformed
or oversized requests before routing. The combined ordinary request limit
is 8,191 bytes with at most 4,095 body bytes. Multipart POSTs transfer to
the existing upload owner after the headers. The first chunk no longer
determines how much of a spooled body is visible to a JSON handler.

## HOST

The earlier isolated Web suite passed 8 of 8 CTests with lighttpd 1.4.79. The proxy
test also passed with a host build of lighttpd 1.4.85 and the image's
prefix-matching configuration. The SSE and proxy tests passed again under
AddressSanitizer and UndefinedBehaviorSanitizer.

```sh
cmake -S web -B /tmp/deneb-web-gate -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build /tmp/deneb-web-gate --parallel
ctest --test-dir /tmp/deneb-web-gate -N -R '^deneb-proxy-upload-tests$' | grep -F deneb-proxy-upload-tests
ctest --test-dir /tmp/deneb-web-gate --output-on-failure
```

- The C socket test fills all eight slots, checks for 503 and EOF on a
  ninth connection, then verifies deadline ordering and closure at expiry. The proxy test shortens the HTTP deadline
  to three seconds in the fixture. It leaves an idle socket, a partial
  request and a stalled reader open and requires server-side reclamation.
- Direct Unix clients split headers and login bodies at known points while
  four live status streams and concurrent REST reads use real lighttpd.
  Tests cover malformed lengths, incomplete and canceled uploads, delayed
  extraction, and byte-exact recovery when a reader resumes.
- A second API process failed to claim the active socket. Shutting down the
  first with four streams and an active extractor released the worker and
  proxy connections. The proxy stayed up. After API restart a new session
  received fresh status on all four streams and REST remained responsive.
  The API, proxy and client descriptor counts returned to their idle values.

In the integrated build, the storage fixture also splits an upload across
two reads and checks that the HTTP slot releases before storage admission,
including the refusal and mid-upload card-change paths. All ten Web tests
passed including the HTTPS proxy check.

## 2026-12-12 · HOST — image proxy limits

The image configures lighttpd to limit ordinary request bodies to 4 KiB,
multipart POST bodies to 50 MiB and read and write idleness to 30 seconds.
The isolated image test received HTTP 413 for a declared 4,097-byte ordinary
body and a declared 50 MiB plus one byte multipart body before sending
either body. A 4,097-byte multipart request reached the API and received
the expected JSON 404 on a deliberately unregistered route. Both HTTP and
HTTPS passed on lighttpd 1.4.79 with OpenSSL and a Linux build of 1.4.85
with mod_mbedtls and px5g. The latter closed a separate loopback connection
31 seconds after its client stopped midway through a header. All ten Web
host tests passed.

## Remaining target checks

Keep the release blocker open. Repeat on the actual image with its process
supervisor, browser and Cura clients. Measure REST latency, status freshness,
socket states, descriptors, CPU and private memory through interrupted
uploads, repeated reconnects and service restarts. Include maintenance mode
and a long soak. The host fixture uses a stub printer backend and loopback
networking. It cannot establish resource headroom or recovery on the printer.
