# Leveling cancellation and restart

2026-12-12 · Step 6 · **SOURCE + HOST**. The printer remained off.

The [wizard](../../ui/src/screens/screen_level.c) previously retained a
completed point after Back. Another operation could then change the starting
position before the wizard offered Step 2. Cancel also left completed point
indicators marked. Both routes now discard the saved point and clear the
indicators. A separate start must begin with the homing step. The wizard
also drops the point when it sees a different manual operation, a busy
printer or lost status between steps. It creates the observation timer
before sending a move.

[Print service admission](../../printsvc/src/macro_control.c) checks the
previous operation independently. Steps 2 through Finish must name the
last completed leveling operation and its exact successor. A new manual
queue or job invalidates that sequence. The manual deadline limits each
continuation to ten minutes from admission of the previous step. A late
continuation fails and the wizard resets. An active heater target blocks
leveling admission.

Each leveling macro ends with a decimal string field named `request`.
Step 1 sends the macro name and request only. Subsequent steps insert
`previous` before `request`. The UI sets bit 63 on the local monotonic
nanosecond reading. The service rejects future readings, requests five
seconds old or older, and readings at or before startup or the latest
consumed request. Generic operations keep bit 63 clear. A leveling move
uses the request as its operation ID even when the reply is lost.

During a move, the existing scoped stop waits for the outstanding command
and cleanup acknowledgments. A matching Cancel after the move has drained
retires the continuation without sending another command to the controller.
A lost response cannot make the wizard advance. No automatic return or
homing move was added to cancellation.

## Host checks

Both Debug CTests passed with the native host backends.

- [deneb-level-control-tests](../../printsvc/tests/test_level_control.c)
  read the tracked macros and sent packets to a private pipe. The home
  acknowledgment held back the first positioning move. Cancellation
  during home discarded queued motion and waited for cleanup. Cancellation
  between points emitted no controller packet. Tests rejected an expired,
  skipped, missing or superseded predecessor and accepted the complete
  sequence with matching operations. Replaying the completed homing
  request sent no packet. Pre-startup and future requests failed, and
  a previous leveling ID could not cancel unrelated manual work.
- [deneb-touchscreen-motion-tests](../../ui/tests/test_motion_workflows.c)
  exercised Cancel and Back, stale status, disconnection, a missing timer,
  missing admission and Cancel replies and restarting at the first step.
  The fixture compared the first two steps' full payloads and checked that
  a second tap during an uncertain admission sent no move. A late completion
  after Cancel cleared the wizard without advancing.

**BLOCKED** for physical acceptance. The status-only RAM image has no
interactive command path. On an authorized interactive build, verify
stopping distance and latency during each move, compare actual position
with the controller report, check for alerts and confirm that a deliberate
restart homes before positioning. An acknowledgment alone cannot establish
physical position.

## Wheel positions on the emulated printer

2026-12-23 · **HOST · EMULATED**. The macros used to stop 12 mm above the
plate at points that are not the leveling wheels, so the plate could not be
leveled ([issue 737](https://github.com/jatmn/Deneb/issues/737)).

The run used an installed Deneb image in QEMU with the panel program and
macros of this change. UltiMaker's controller firmware ran in a simulated
controller that counts motor steps and models the end switches. Taps went
through the panel's input device.

| Tap | Nozzle stops at | Page asks for |
| --- | --- | --- |
| Level Step 1 | X122 Y216 Z0.10 | Back wheel |
| Level Step 2 | X222 Y40 Z0.10 | Front right wheel |
| Level Step 3 | X23 Y40 Z0.10 | Front left wheel |
| Level Step 4 | X122 Y216 Z0.10 | Another check of the back |
| Finish Leveling | Home, plate down | Nothing, leveling is complete |

- Every recorded position below 5 mm was above one of the wheels.
- Step 1 raised the plate only once the nozzle was above the back wheel. The
  head homes above a corner that slicers keep free for a plate clip.
- Cancel after Step 1 moved nothing. The next Step 1 lowered the plate to
  its end switch before the head moved.
- With the X switch held closed, homing in Step 1 opened the error page with
  ER205. After **OK** the wizard showed the failed move and both buttons
  stayed grey.

[deneb-level-control-tests](../../printsvc/tests/test_level_control.c) follows
the tracked macros line by line and fails if the head crosses the plate lower
than 5 mm, the plate comes up anywhere but below a wheel, or the nozzle stops
at another point or height.

The emulator has no plate that bends and no springs. How the card feels at
0.1 mm on a real plate is not tested.
