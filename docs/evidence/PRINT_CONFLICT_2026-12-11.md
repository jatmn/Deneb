# Network print mismatch page

2026-12-11 · Step 7, Phase 6 Part A · **SOURCE + HOST**. The printer was off.

## SOURCE

Network job registration compares the configured nozzle and material with
the sliced file. Normalizing the installed nozzle in place previously cleared
the input first, so the comparison could see the default 0.4 mm even with
a different size configured. The normalizer now keeps the supplied size.
The existing registration policy still allows immediate start when there are
no reported changes.

The full touchscreen displays one row per required change, with separate
columns for the installed and requested values. The shared reader accepts
the native writer's single-job format. It reads identity and change fields
only from that object, in any order. A nested field or a name that matches
a field cannot supply requirements. It rejects duplicate change lists,
additional jobs, unterminated strings and incomplete escape sequences. It keeps each pair of values with its
type and refuses to present a partial list if a second change is malformed.
An empty name in a complete pair displays as Unknown. For a tracked job with
a malformed change list, or a job awaiting user action with no list, the
reader discards both pairs. The page shows Unknown in all four cells,
warns that the details are invalid and offers Cancel only. The shared
action planner also rejects a start. Destroying the page clears its job
snapshot and LVGL object pointers.

Since 2026-12-24 a page with a material row also offers Change Material. It
opens the Material pages and leaves the queue as it is. If one of them is still
open below, because the job arrived during a filament change, it returns to that
page instead. The question comes back when the person leaves these pages. Its
Installed column then shows the confirmed material of that moment, not the one
at the time of the upload
([record](MATERIAL_FLOW_2026-12-12.md#a-selected-material-before-a-print)).

Before sending Continue Anyway or Cancel, the touchscreen rechecks the
queued job identity, path and displayed changes. Close dismisses an expired
prompt. Both clients hold the same nonblocking advisory lock from validation
through the backend call and cleanup. Competing Deneb registration, clear
and dispatch attempts fail immediately. Only a matching record is updated.
An external writer can bypass the lock. A valid replacement or absent queue
needs no cleanup. Unreadable or malformed metadata produces a warning.

The existing lock file holds three tracker slots for Continue, Cancel and
active Stop. Dispatch records a claim before sending, and releases that
claim on a failure before sending or an explicit service refusal. A timeout,
receive error or malformed reply after sending leaves the claim in place.
A start blocks another start while allowing cancellation. A cancellation
blocks both commands. These rules also apply to an unconfirmed action.
A record without a tracker cannot claim a slot. After failed
cleanup the guard survives reopening a prompt and restarting either client
while the lock file remains. Successful registration or clearing the queue
resets it. It provides no guarantee across loss of the temporary filesystem.

The [cluster endpoint](../CURA_INTEGRATION.md) returns HTTP 200 with a
warning on accepted actions with failed cleanup. A lost reply or an existing
claim produces a separate unconfirmed warning. A claim alone cannot establish
acceptance. The Web cleanup warning distinguishes Cancel from Stop.
An active Stop bypasses
queue arbitration so a busy metadata lock cannot delay the abort. If the
queue cannot be cleared, the touchscreen and Web client report the failure.
A separate tracker slot guards that job against Continue during lock
contention. As with other metadata on the temporary filesystem, this
protection depends on the lock file remaining writable.

## HOST

The original isolated test used Linux sources based on `e035522`, with the pinned
LVGL submodule. The UI, print-service and Web suites passed 11, 13 and 8
tests respectively. The UI also linked against host libzmq and passed
`--smoke-test`.

```sh
cmake -S ui -B /tmp/deneb-conflict-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake -S printsvc -B /tmp/deneb-conflict-print -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake -S web -B /tmp/deneb-conflict-web -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
for dir in /tmp/deneb-conflict-ui /tmp/deneb-conflict-print /tmp/deneb-conflict-web
do
    cmake --build "$dir" && ctest --test-dir "$dir" --output-on-failure || exit 1
done
```

- With a fake configuration reader reporting a 0.6 mm nozzle, a 0.4 mm job
  required one nozzle change. A 0.6 mm job required none. Neither was sent
  to a printer.
- A native pending file with both changes round-tripped both pairs, including
  quotes and delimiters in a material name.
- The 320 × 240 LVGL test exercised material only, nozzle only and both in
  reverse order. It checked column placement, button bounds, blocked start,
  retry, cancellation, stale choices, replacement during a simulated reply,
  and a missing file. Dispatch used test callbacks.
- For duplicate or incomplete changes, an empty list, truncation, an embedded
  NUL, a wrong field type, a missing colon and a missing list while awaiting
  user action, the test reopened the page and checked all four placeholders.
  It verified that Continue stayed disabled, a synthetic click sent no
  command, direct start planning failed and Cancel cleared the fixture.
  A valid prompt opened again after the invalid ones.
- The [catalog capture](../touchscreen-screens/print-conflict.png) uses
  synthetic values from the stub build. Regenerate it with
  `deneb-ui --screenshot-dir DIR --screenshot-screen print-conflict` and
  `sh tools/convert-ui-screenshots.sh DIR docs/touchscreen-screens` using a
  fresh output directory.

The combined source including storage, setup, Pause, HTTPS, manual heat
and the [offline slicer checker](SLICER_PREFLIGHT_2026-12-11.md) passed
14 UI, 16 print-service and 10 Web tests on the host. The Web run used
Node.js 24.22.2, lighttpd 1.4.79 with mod_openssl, OpenSSL 3.5.7 and
UnZip 6.00. With the same configuration and `-DLIGHTTPD_EXECUTABLE=OFF`,
all eight registered Web tests passed. CMake skips `deneb-image-https-tests`
without lighttpd or OpenSSL and `deneb-proxy-upload-tests` without lighttpd
or unzip. Run `ctest --test-dir /tmp/deneb-conflict-web -N` to check coverage.

The metadata test held the lock while attempting registration, direct clear,
mark and cancel. All four refused the update. After release, a replacement
with the same path and tracker but a different material survived both stale
actions. Proxy tests check for the job and its lock after registration
and for no leaked upload files or descriptors.

The 2026-12-12 host tests started a second process during each backend
callback. Registration, clearing and both concurrent actions failed with
no second backend invocation. A malformed external edit produced a cleanup
warning. After restoring the old record, the opposite client could not
restart it. A new registration with the same tracker proceeded normally.
The LVGL test forced a cleanup failure, reopened the prompt and verified
that neither Continue nor Cancel sent a second command. The status screen
kept the Stop cleanup warning visible after a refresh.

The cluster HTTP fixture counted accepted jobs and aborts directly.
Continuing twice sent one start. Repeating Cancel or continuing after
Cancel sent no further command. Missing trackers were refused. A lock held
during active Cancel or Stop cleanup produced the corresponding warning and
blocked Continue even though the stub reported idle. A simulated missing
reply after sending either action prevented a duplicate command. The LVGL
fixture also reopened a prompt after a lost reply.

With `BUILD_HOST_STUB=ON` and Node.js, the Web suite starts at eight tests.
The host ZeroMQ headers and library add the UI RPC, Web RPC and Digital
Factory bridge tests, bringing the count to 11. Reproducing the full 13
also requires lighttpd with TLS support, OpenSSL for the HTTPS fixture
and unzip for the proxy upload fixture. All 13 passed on the branch and
on the combined stack.

Both RPC tests passed three consecutive runs. They distinguish a complete
error reply from a truncated, empty or malformed reply and confirm that a
silent peer received the request despite the client reporting an unconfirmed
outcome.

The HTTP fixture simulated a lost Continue and a refused idle Cancel.
Continue stayed blocked. Idle DELETE cleared the entry and claims without
another backend command. Before the fix, the client rejected the extra JSON
body after HTTP 204. The test now checks for an empty response with no
Content-Length.

With a simulated paused print, Continue previously sent RESUME if the
queue file ended before the tracker value. The fixture now checks an
empty file, a truncated tracker and a complete entry without a tracker.
All five cluster start and resume verbs returned 503 for each file with
no backend command. Web Resume sent one RESUME and left the untracked
entry in place. After the fixture removed the queue, cluster Resume
sent one RESUME.

Both [RPC tests](../../web/tests/test_backend_rpc.c) exercise the production
queue dispatchers with private in-process ZeroMQ peers. Each peer sends its
reply after the one-second client timeout. A second Continue against the
same record returns unconfirmed. Each peer receives exactly one JOB.
With the ZeroMQ development files installed, run the Web build above and
repeat these tests with the following command. No printer was connected.

```sh
ctest --test-dir /tmp/deneb-conflict-web -R 'deneb-(ui|web)-rpc-tests' --no-tests=error --repeat until-fail:3 --output-on-failure
```

The connector fixture passed all four host tests. With a local socket
and captured WebSocket frames, the action test verified success for the
confirmed OK response and failure for both queue warnings
and for an empty response. No request was automatically repeated.

### Job identity and queue replacement

The cluster HTTP fixture submitted stale action and DELETE requests
against a different pending job and a paused print. Both returned 409
without a backend command or queue change. A matching active Cancel left
a different queued job intact. The upload fixture checked that a retry
returned the same generated job UUID. The connector fixture required the
cluster job ID in its local action path. Live cloud ID mapping remains
unverified.

Registration and completion now replace the record by rename under the
same queue lock. A host reader holding the old descriptor retained the
complete original record while a new reader saw the completed one.

The HTTP fixture held the Web status at idle and simulated a busy print
service. Before the fix DELETE returned 204. The fixture now checks that
the queue is locked during the service query and that a busy reply (409)
or lost reply (503) leaves the record and claims byte-for-byte unchanged.
An idle confirmation allowed the deletion. The service fixture refused
idle confirmation during preparation, cleanup and a fault.

After a refused Stop, a retry was sent. Immediate repeats for the same
job sent one abort. A replacement UUID received a separate abort even
without an intervening idle update. Active DELETE sent its own scoped
abort during the Stop window. The API logged refusal and lost-reply
outcomes separately.

The Web RPC fixture kept a print active and checked the UUID in each
Stop frame. Before the fix, the second scoped Stop after expiry never
reached the service. After the fix it received the fixture's stale-job
reply. The shared guard test rejected a repeat at 2,999 ms and allowed
one at 3,000 ms. These are host results only.

## Remaining target checks

On an image with the full UI, verify the installed values against the
configured profile, including a nondefault nozzle. Check legibility, long
names and touch selection for each combination. Verify cancellation and
job replacement using an isolated backend before any live print workflow.
The status-only RAM test has no decision controls. USB print preparation,
thumbnail preview, error pages and the broader stock comparison remain
separate work.
