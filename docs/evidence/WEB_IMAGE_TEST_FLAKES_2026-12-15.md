# Image route and HTTPS tests under parallel load

2026-12-15, with [CI load runs](#ci-load-runs) on 2026-12-17 · Issue #340 ·
**HOST**, with one **FAILED** reproduction. There was no printer access.
Nothing here changes the image or the API.

The [route test](../../web/tests/test_image_routes.cjs) and the
[HTTPS test](../../web/tests/test_image_https.cjs) start the API fixture
and lighttpd with the shared
[startup helper](../../web/tests/image_server.cjs). Both failed now and
then when other tests ran beside them.

## Method

**HOST.** Builds came from `cmake -S web -B build/ci-web
-DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug`. The tests ran with Debian
lighttpd 1.4.79 and with the Ubuntu 24.04 lighttpd 1.4.74-1ubuntu3 package
that CI installs, under Node 24 and Node 22. The packages were unpacked
into a scratch directory and never installed. Load came from 6 to 16
copies of the tests in parallel, often pinned to two cores with `taskset`,
and from the rest of the Web suite (`ctest -j8`) running beside them.

## Causes found

**HOST.**

1. **Port race.** `unusedPort()` closes its probe socket before lighttpd
   binds the port, so a test running in parallel can take the port first.
   lighttpd then stops with `bind() ... Address already in use`. Seen once
   in 300 route runs on two cores. Both tests were exposed.
2. **HTTPS descriptor baseline.** lighttpd logs `server started` before it
   creates its epoll descriptor and its splice pipe (`server.c` in
   1.4.74). The HTTPS test counted lighttpd's descriptors right after that
   line. Under load it sometimes counted 5 instead of 8, and the later
   drain checks waited for a count lighttpd never returns to. Every drain
   failure that was captured showed `proxy 8/5` with no extra connection
   open. Each drain also waited about 3 s for lighttpd's stat cache to
   close the static files it had served (3015 ms, 3011 ms and 3013 ms in
   one run with no load).
3. **Free-space bracket.** The HTTPS test read `statfs` once before and
   once after the storage request. When parallel tests wrote to the same
   volume, the space sometimes went down and back up during the request,
   and the API's correct answer fell outside the two readings, for example
   `9285255168 9285246976 9285255168`.
4. **Refused fifth stream.** Found in the [CI load runs](#ci-load-runs).
   The HTTPS test opens four event streams, checks that a fifth is
   refused with `503`, then counts the API's descriptors. The refusal
   reaches the client before the API closes that connection, so the
   count was sometimes one too high (`14 !== 13`).

### Startup time

The 2 s startup wait was measured, not assumed, under the heaviest
parallel load used. Time from spawn to the ready line, in milliseconds:

| Server | Runs | Median | 99th percentile | Max |
| --- | --- | --- | --- | --- |
| API fixture | 234 | 21 | 29 | 32 |
| lighttpd 1.4.74 | 160 | 21 | 46 | 47 |

The wait was left as it was.

## Changes

**HOST.**

- `startProxy()` in the helper picks the ports, writes `test.conf` and
  starts lighttpd. It starts again on new ports only when lighttpd reports
  the bind failure, at most three times. Any other startup failure is
  reported at once. A forced check held the first port: lighttpd started
  on the second set of ports, three held ports failed with the bind
  message, and a bad configuration failed on the first try.
- The helper waits for the child's `close` event, so a startup failure
  report always includes lighttpd's last stderr lines. It also keeps each
  child's stderr for failure reports.
- The HTTPS test counts only lighttpd's sockets. Those exist before
  `server started`, and the stat cache does not hold any. The API, which
  logs its ready line after its setup, still has all its descriptors
  counted. The HTTPS test now takes about 3.1 s instead of 12.1 s.
- The free-space check repeats the bracketed reading up to 20 times. A
  reading counts when the answer lies between the readings before and
  after it. The exact 1 MiB reserve is checked against a fixed volume in
  [the storage test](../../web/tests/test_storage_upload.c). Requiring
  a volume that did not change during the request failed 2 of 150 runs
  under the parallel load below, so it was not used.
- On failure, the route test names the reply it got (status line and
  headers) or says that the connection ended with no bytes. Both tests
  then print the API and lighttpd stderr.
- After the refused fifth stream, the HTTPS test waits up to 6 s for the
  API's descriptor count to return to four streams before it goes on.

## Loops before and after

**HOST.** Before means origin/main at 9a5f4913.

| Load | Test | Before | After |
| --- | --- | --- | --- |
| 8 copies on two cores, lighttpd 1.4.74 | HTTPS | 4 of 160 failed (drain) | 0 of 160 |
| 6 HTTPS and 6 route copies together on two cores, lighttpd 1.4.74 | HTTPS | 22 of 150 failed (20 drain, 2 free space) | 0 of 150 |
| Same run | Routes | 0 of 300 | 0 of 300 |
| 8 HTTPS and 8 route copies on four cores, lighttpd 1.4.79, Web suite `-j8` six times beside them | HTTPS / Routes | not run | 0 of 120 / 0 of 240 |
| Earlier loop, two cores, lighttpd 1.4.79 | Routes | 1 of 300 failed (port) | covered by the retry |

## The CI route failure

**FAILED.** The CI failure was not reproduced. The test got no
`Content-Type` on `HTTP GET /cluster-api/v1/materials` right after it
dropped an HTTPS event stream. About 18,000 host runs tried to reproduce
it: the full route test and a reduced copy of the failing sequence
(stream dropped with FIN or RST, the HTTPS setup POST, then the plain-HTTP
Cura request). They used both lighttpd versions and Node 22 and 24, with
CPU starvation of the API or lighttpd and an ASan and UBSan API build.
None failed that way.

What was ruled out on the host:

- **The dropped stream.** After a FIN, lighttpd keeps the API stream open
  until a write fails. The stream holds one of the API's four event-stream
  slots. That does not block a REST request. The API's bare `503` with no
  body needs 8 pending connections, which a test sending one request at a
  time cannot reach.
- **lighttpd backend errors.** A backend that closes, resets or sends
  garbage gets an HTML 500, 502 or 503 from both 1.4.74 and 1.4.79, never
  an empty reply. A full backend backlog leaves the request waiting until
  the test's 3 s deadline, which reports a different error.

**HOST.** A loopback relay exposed a separate gap in the test's reader
with Node 24 and lighttpd 1.4.79. It cut the first HTTP materials reply
short after the last header line, after the blank line, or one byte
before the end of the declared body. The route test passed all three
truncated replies because it had already received the expected headers.
It now requires the blank line and checks the body byte count against
`Content-Length` when a body is allowed and the length is given. All three
cuts now fail with the request, reply headers and both server logs.
The complete reply passes.

The cause of the missing Content-Type is still open. The route fixture
uses a Node `EventEmitter` to simulate a reset after headers and a close
without data. It checks the error message and never retries the request.

## Validation

**HOST · 2026-12-15.** All 22 Web tests passed on Node 24.22.2. On each
of lighttpd 1.4.74 and 1.4.79, six pairs of route and HTTPS tests passed
with up to three pairs running concurrently. Version 1.4.74 skips the
TLS 1.2 refusal check because it predates the TLS 1.3 default.

A separate temporary loopback server sent headers and a marked body to
the route test's reply reader. After the client received the bytes, the
server reset the TCP connection in one run and held it open past the
three-second deadline in another. Both failures printed the request
line, reply headers and API and lighttpd logs. Neither printed the body
marker. The [CI load runs](#ci-load-runs) repeated both under parallel
load on CI runners.

```sh
cmake --build build/ci-web --parallel
ctest --test-dir build/ci-web --output-on-failure -R 'image-(routes|https)|proxy-upload'
bash tools/check-security-model.sh
```

## CI load runs

**HOST · 2026-12-17.** GitHub-hosted runners with 4 CPUs, Node 22.23.5
and lighttpd 1.4.74. No printer was used.

The ordinary CI lanes ran by manual dispatch with every validation job
enabled. All five runs passed, including the 27 Web tests:
[`5fad69c`](https://github.com/jatmn/Deneb/actions/runs/50208873981)
[three](https://github.com/jatmn/Deneb/actions/runs/50209324666)
[times](https://github.com/jatmn/Deneb/actions/runs/50209597699),
the [shared test revision `422e8d4`](https://github.com/jatmn/Deneb/actions/runs/50208876769)
once and [`084161a`](https://github.com/jatmn/Deneb/actions/runs/50212544861)
once.

A temporary harness on a throwaway branch then loaded three runners at
once. It built the Web tests and both Digital Factory configurations as
CI does. The branch was not merged. It carried one extra test hook, a
loopback relay in the route test that resets or stalls the first HTTP
`GET /cluster-api/v1/materials` reply after its headers.
[Run 1](https://github.com/jatmn/Deneb/actions/runs/50209290027) used
`5fad69c`. [Run 2](https://github.com/jatmn/Deneb/actions/runs/50210802935)
added the fifth-stream wait and doubled the HTTPS loops. Each job is
marked successful because it only collected results. The counts below
come from each runner's summary.

| Phase | Load on each runner | Run 1 | Run 2 |
| --- | --- | --- | --- |
| A | Ten rounds shaped like CI: the Web suite in random order with CI's parallel setting, beside both Digital Factory suites | 0 of 30 rounds failed | 0 of 30 |
| B, routes | Four copies of the route test, 300 runs each, four HTTPS copies and a looping Web suite beside them | **FAILED** 25 of 3,600 | **FAILED** 41 of 3,600 |
| B, HTTPS | Four copies of the HTTPS test beside the above, 40 runs each in run 1 and 80 in run 2 | **FAILED** 2 of 480 | **FAILED** 2 of 960 |
| C | Five forced resets and five forced stalls of the materials reply under the phase B load | 30 of 30 reports complete | 30 of 30 |

A complete phase C report names the request line and the reply headers,
prints both server logs and leaves out the body.

Phase B runs eight copies of the two tests and a third suite on four
CPUs, well beyond what CI does. Its failures were:

- **Routes.** All 66 failed the same way: a request `replied nothing
  before the connection ended (response deadline exceeded)`, with nothing
  in the API or lighttpd log. The requests were mixed: static files,
  refused methods on `/`, and API routes over HTTP and HTTPS. On a runner
  the failures came in bursts at the same loop count in all four copies,
  for example runs 169 to 176 of 300. Each run starts its own servers, so
  the bursts fit a short pause of the whole runner longer than the test's
  3 s reply deadline. The deadline was left at 3 s. No run in phase A or
  in the ordinary lanes came near it.
- **HTTPS, run 1.** Both failures, and one of 42 in the looping Web
  suite, were `14 !== 13` at the descriptor count after the refused fifth
  stream. This is cause 4 above.
- **HTTPS, run 2.** With the wait in place there was no `14 !== 13` in
  960 runs. Two runs on one runner hit the 35 s limit of the whole test at
  the same moment.
- **Other Web tests in the looping suite.** `deneb-proxy-upload-tests`,
  `deneb-preview-dashboard-tests` and `deneb-preview-client-tests` each
  failed at least once in phase B. They are not part of this change. The
  suite's own copy of the route test failed once in run 2.

The first symptom of #340, a materials reply without `Content-Type`, did
not appear in any run.

Every passing HTTPS run also counted the calls to the mock release
lookup: none at startup or for a refused request, one for each permitted
check, and a new one after a failed or timed-out lookup.

## Remaining

- If the route test fails again in CI, read the reply head and the two
  logs it prints. Then fix the product or the test.
- Under the phase B overload the route test's 3 s reply deadline and
  three other Web tests still fail now and then. CI does not load a
  runner that way.
