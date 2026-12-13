# Step 7 development checks

2026-12-12 · **SOURCE + HOST**. The interactive build used simulated
services and temporary files. The printer stayed off. No hardware,
production account or printer network participated in these tests.

## Local control and audit

In the interactive HTTPS build, the routing loop records the monotonic
second, route family, method and authentication decision for control
requests. A routed attempt can still fail validation or execution. A
denial here means the route required credentials and did not accept them.
Proxy refusals, read-only requests, pairing, login and cloud commands
outside this router are outside the record. Settings include the manual
release lookup and jog preparation, each of which can be requested
without a subsequent change.

The [activity writer](../../common/print/remote_activity.h) uses
`/tmp/deneb-remote.activity`. It never writes request data, network
addresses or identity strings. One file holds up to 128 fixed 64-byte
records. When full it starts over at the next write. A missing file
or a failed write loses visibility. The Status screen shows **LAN request**
for 15 seconds from the latest recorded attempt, including refusals.
This is a local indicator, with no user attribution or persistent history.

The [activity fixture](../../web/tests/test_remote_activity.c) checks
rollover, excluded routes, future timestamps, mode, malformed length
and a symbolic link. The loopback HTTPS fixture checks the recorded
vocabulary and both decisions against real requests.

## Extruder control

The interactive Web UI requests a single 1 mm move. It cannot choose
a feed rate or set the heater through this action. A prepared request
expires in five seconds and another preparation replaces it. Confirmation
consumes it before the command RPC. The API rechecks the target and
[printsvc](../../printsvc/src/gcode_control.c) independently enforces
the material workflow's temperature, controller, manual and job checks.
The print service rechecks feedback before both the origin reset and
the move. An accepted response means queued. No client retries a move.

The [API fixture](../../web/tests/test_jog.c) used a fake RPC to check
changed temperature, an active print, signed direction, lost replies
and replay. The [service fixture](../../printsvc/tests/test_material_flow.c)
checked missing feedback, exact queue contents including the completion
barrier, and post-completion replay. The browser test checks cancellation
and duplicate clicks. The HTTPS fixture checks pairing, authentication
and refusal without usable feedback.

## Candidate slicer output

The optional [absolute profile check](../../printsvc/tools/slicer_preflight.c)
requires explicit modes and an extrusion origin. Synthetic cases cover
compact fields, misleading comments and display text, wrong order,
relative moves, misplaced resets, raw retracts and a missing extrusion.
The default scan also rejects a bare trailing carriage return. No real
PrusaSlicer or OrcaSlicer profile, path validation or physical print
is implied by this test.

## Test boundary

Debug CTest passed for UI (16), Web (17), printsvc (22) and dfsvc (4).
Interactive UI, API and connector binaries compiled on the host. Related records
cover [touch and fault screens](TOUCH_PREPARATION_2026-12-12.md),
[manual release lookup](RELEASE_CHECK_2026-12-12.md),
[Wi-Fi and uploads](WEB_WIFI_2026-12-12.md) and
[Digital Factory reconnects](DF_CLIENT_SOAK_2026-12-12.md).

**BLOCKED** for the [full comparison](../STOCK_UI_COVERAGE.md) on an
installed image. Verify operator-visible states, actual HTTPS and station
configuration, card removal, interrupted transfers, supported Cura
clients, cloud behavior and multi-hour resource use. Any test involving
heat, motion or persistent changes needs separate authorization. Keep
unattended recovery, third-party profile publication and buzzer feedback
out of enabled features.
