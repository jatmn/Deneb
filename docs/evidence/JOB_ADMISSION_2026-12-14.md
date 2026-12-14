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

At `69bcdb3`, both configurations passed all 24 tests again. Three
focused tests passed with AddressSanitizer and UndefinedBehaviorSanitizer.
The worker fixture blocked a read, cancelled the job and confirmed that
a new job could not start a second reader until the first one returned.
An edit across a 64 KiB boundary with the same file size and simulated
unchanged timestamps failed the digest check before the changed command
reached the streamer. The tests also covered a rejected special rewrite,
an indented display message, a malformed first line and empty jobs.

With `b00d077` combined with `main` at `985cc53`, both configurations
passed all 24 tests. The print-service, reviewed-job and storage tests
also passed with AddressSanitizer and UndefinedBehaviorSanitizer. The
ZeroMQ service linked on the host and the OpenWrt MIPS build linked.

The reviewed-job test used a stand-in decoder to hold a thumbnail while
the job check was pending. Stop discarded the staged image. A successful
retry published the expected pixels, and a rejected job left no active
image. The no-thumbnail case used the real decoder on a G-code fixture
named `sample.ufp`. These checks cover publication and cleanup, not
decoding a real archive on the printer.

The follow-up host tests refused a file with an open writer. They also
attempted a nonblocking write open immediately after the pre-home stat.
The open returned `EAGAIN` and no job command was sent. A write request
after the first preparation command triggered Stop. The storage error
remained visible in idle status after both immediate cleanup and simulated
controller acknowledgements. A new job cleared it, and an operator Stop
did not bring it back. The reviewed-job fixture changed a byte in the
parser buffer while leaving the metadata read unchanged. The service
rejected the mismatched token and accepted
the original file, which extended past the review window.

Two fixtures held admission reads on empty pipes. Stop allowed a new
check and released the simulated card lock without data or EOF from the
pipe. This covers interruptible reads. Uninterruptible kernel I/O can
still delay cleanup. Stream reads during printing remain synchronous.
Printer filesystem lease support and timing remain untested.

These tests cover admission under the [runtime command rules](../SLICER_COMPATIBILITY.md#job-checks-in-the-full-print-service).
They do not establish target behavior, safe tool paths or first-layer quality.
