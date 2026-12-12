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
Empty names display as Unknown. An unreadable list can leave a pending job
without a touchscreen prompt and requires investigation.

The touchscreen rechecks the queued job identity, path and displayed changes
before sending Continue Anyway or Cancel. If the job has changed, Close
dismisses the expired prompt. A second check after a successful reply keeps
a replacement already present at that check from being marked handled or
deleted. The checks do not lock out concurrent writes during dispatch or
cleanup. The Web API keeps its existing instruction path.

## HOST

Tested on Linux against the sources based on `e035522`, with the pinned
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
  duplicate and incomplete changes, truncated input and a missing file.
  Dispatch used test callbacks.
- The [catalog capture](../touchscreen-screens/print-conflict.png) uses
  synthetic values from the stub build. Regenerate it with
  `deneb-ui --screenshot-dir DIR --screenshot-screen print-conflict` and
  `sh tools/convert-ui-screenshots.sh DIR docs/touchscreen-screens` using a
  fresh output directory.

## Remaining target checks

On an image with the full UI, verify the installed values against the
configured profile, including a nondefault nozzle. Check legibility, long
names and touch selection for each combination. Verify cancellation and
job replacement using an isolated backend before any live print workflow.
The status-only RAM test has no decision controls. USB print preparation,
thumbnail preview, error pages and the broader stock comparison remain
separate work.

The combined source including storage, setup, Pause, HTTPS, manual heat
and the [offline slicer checker](SLICER_PREFLIGHT_2026-12-11.md) passed
14 UI, 16 print-service and 10 Web tests on the host.
