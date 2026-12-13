# Material change rehearsal, 2026-12-12

**SOURCE.** The old screen could offer Load from residual heat before the
operator set a target. After Set, the general manual control guard also
blocked the screen's own move when the service reported standalone heating.

The touchscreen now requests Set, Load or Unload through a named material
macro. The service checks the previous nozzle target and excludes print
work and competing manual operations. Loading and unloading require the
selected and reported nozzle targets to agree, the bed target to be off,
and both nozzle temperatures to be within 170 to 260 °C. The current
reading must be within 2 °C of the target. A slider edit disables movement
until the selected value matches the accepted target again.

Each material macro ends with a decimal string field named `request`.
The local UI sets bit 63 on a monotonic nanosecond reading. The service
only accepts readings after its startup and the previous request,
at most the current reading and less than five seconds old. It consumes
the token even if a later check rejects the action. Set changes the
target only. For a move the same token becomes `manualId`, so a missing
admission reply leaves the UI able to monitor or stop that exact move.
The UI never retries a move automatically.

The service pairs a complete controller T0 report with the immediately
following numbered acknowledgement of its M105 request. A sample expires
five seconds after the request. It checks the sample at admission and
before sending each part of the existing material move. The service
refuses manual GCODE containing an extruder field or a retract or prime
command. Tests include compact, numbered and changed-feedrate forms.

**HOST.** The following checks passed using a local socket pair and stub
touchscreen backends. No printer was contacted.

- `deneb-material-flow-tests` exercised target changes, an active job,
  an unavailable link, missing, duplicate, unsolicited, malformed,
  non-finite, stale and out-of-range readings, an unnumbered reply, and
  expiry between admission and dispatch. The fixture drained the unload
  barrier, rejected an identical retry, admitted a separate load,
  rejected the previous operation's
  cancellation and checked that a matching cancellation waited for
  cleanup before publishing completion and a zero nozzle target.
- `deneb-touchscreen-motion-tests` exercised the heat controls, disabled
  moves, explicit Unload then Load, missing admission replies, status loss,
  failed Stop, retry and exit cooldown. After Unload the operator must
  choose Load explicitly. The UI never uses an estimated duration as
  evidence of completion.
- `deneb-screen-presentation-tests` drove the LVGL controls and checked
  movement, cancellation and timeout while another screen covered the
  workflow. Both UI tests compared the complete macro payloads, including
  direction, target, previous target and request ID.

```sh
cmake -S printsvc -B /tmp/deneb-flow -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build /tmp/deneb-flow --target deneb-material-flow-tests -j2
ctest --test-dir /tmp/deneb-flow -R deneb-material-flow-tests --output-on-failure
cmake -S ui -B /tmp/deneb-flow-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Debug \
    -DDENEB_IMAGE_STORAGE=ON -DDENEB_IMAGE_BOOT=ON
cmake --build /tmp/deneb-flow-ui -j2
ctest --test-dir /tmp/deneb-flow-ui -R 'motion-tests|presentation-tests' --output-on-failure
```

**BLOCKED.** Host replies cannot establish actual feed distance, material
flow, physical stop latency or cooling. The interactive image still needs
supervised hardware checks for load, unload, change, heater display, Stop
during heat and motion, and exit cooldown. These require separate
authorization for heat and motion. No such operation ran here.
