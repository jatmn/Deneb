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
the native writer's single-job format, where the final field is a list of
flat change objects for extruder zero. It keeps each pair of values with its
type and refuses to present a partial list if a second change is malformed.
An empty name in a complete pair displays as Unknown. For a tracked job with
a malformed change list, or a job awaiting user action with no list, the
reader discards both pairs. The page shows Unknown in all four cells,
warns that the details are invalid and offers Cancel only. The shared
action planner also rejects a start. Destroying the page clears its job
snapshot and LVGL object pointers.

The touchscreen rechecks the queued job identity, path and displayed changes
before sending Continue Anyway or Cancel. If the job has changed, Close
dismisses the expired prompt. Registration, clear and action completion
use the same persistent sibling lock. Both touchscreen and Web dispatch
release the lock before calling the backend. After a successful reply,
the dispatcher takes the lock again, compares the current job with the
original snapshot and only marks or clears a match. A replacement can
arrive during the call and the call itself cannot be recalled.

The lock is advisory and nonblocking. It covers Deneb writers that share
the lock file. External edits bypass it. Contention leaves the file alone.
If cleanup fails after the backend accepted a command, the touchscreen
asks the operator to check job status and offers Close instead of retry.
The [cluster endpoint](../CURA_INTEGRATION.md) acknowledges the accepted
command with HTTP 200 and a warning. When cleanup fails after either
Continue or Cancel, the API keeps one snapshot in memory. A matching
Continue returns the warning without sending a start. Registration resets the
snapshot. This protection is local to the running API process and does
not survive restart or coordinate retries from another client process
that dispatches directly to the print service.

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
actions. The LVGL test also held the lock during the reply and verified that
Close sent no second command. Proxy tests check for the job and its lock
after registration and for no leaked upload files or descriptors.

The cluster HTTP test held the lock after a simulated backend acceptance.
Before the fix, Continue returned 503. With the fix, Continue and Cancel
both returned 200 with a warning. Invalid job details still returned 503
before dispatch. Continue after an accepted Cancel originally returned
OK for the stale job. It now returns the warning even with idle status.
A different tracker could proceed normally. Callback tests counted one
start for two Continue requests and zero starts for Cancel followed by
Continue. Both cases left Cancel available.

## Remaining target checks

On an image with the full UI, verify the installed values against the
configured profile, including a nondefault nozzle. Check legibility, long
names and touch selection for each combination. Verify cancellation and
job replacement using an isolated backend before any live print workflow.
The status-only RAM test has no decision controls. USB print preparation,
thumbnail preview, error pages and the broader stock comparison remain
separate work.
