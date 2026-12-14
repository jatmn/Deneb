# Full-service job admission, 2026-12-14

**HOST** · The Debug build with image storage off and the Release build
with image storage on passed all 24 print-service tests each at `26c28bc`.
Both used `BUILD_HOST_STUB=ON`. The Release service also linked with
ZeroMQ. No printer was connected.

The reviewed-job fixture submitted both ordinary jobs and jobs carrying
a review token. It rejected raw retract commands and an extrusion
temperature override on physical line 3. A late rejection beyond the
first read left the controller command count at zero. Stop during the
check returned to idle without starting the job. A valid job reached
preparation and streaming began at its first command.

These tests cover admission under the [runtime command rules](../SLICER_COMPATIBILITY.md#job-checks-in-the-full-print-service).
They do not establish target behavior, safe tool paths or first-layer quality.
