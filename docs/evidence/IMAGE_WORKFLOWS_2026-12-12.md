# Application gates for the image, 2026-12-12

**SOURCE + HOST**. No device access. This record supplements the
[stationary pause policy](PAUSE_STOP_2026-12-11.md) and the
[completion-only soak](JOB_CLEANUP_2026-12-11.md).

## Position and stream integrity

Resume used to accept hot samples with an acknowledged but unanswered
position query. It now requires the final periodic temperature sample
and its matching numbered acknowledgement, followed by one position
report and the acknowledgement for that poll's position query. The
reported coordinates must still equal the held XYZE. Missing, late and
duplicate reports kept the stream held in the socket-pair test. A changed
or malformed position still faults the job. The existing Resume deadline
applies. The controller can report its own position without detecting a
physical slip. These checks cannot establish where the head really is.

The job reader now distinguishes a failed read from completion. It rejects
embedded NUL, a bare carriage return, commands that would be truncated
and the removed G10 and G11 retract commands, including compact numbered
forms. Tests also cover long comments, CRLF and a final command without a
line ending. This is a streaming guard. An error later in a file can occur
after earlier commands have run. It does not replace preflight.

**HOST follow-up, 2026-12-13.** The stream accepted `G1 0` while the
manual path refused it. Both now check for contiguous G-code digits
before rewriting. Tests reject split opcodes such as `G1 0` and `G1 1`
and retain compact moves, numbered commands and named parameters.
The controller's interpretation of split digits remains untested.

The stream also accepted `M302 S0` in the host fixture. The shared check
now rejects the minimum extrusion temperature override and a second G or
M command on the same line, including compact forms. The Connect command
inventory has no G or M parameter fields. Tests cover these refusals before
heater rewrites, an ordinary compact fan command, semicolon comments and
host-suppressed `M117` text. Parenthesized commands and comments are
refused because the stream has no parser for that comment syntax.

## Mixed terminal paths

Run the Debug host test executable with `--sample-mixed`. It uses one
service context, a null transport and synthetic acknowledgements. It
alternates completion of a 99-line job and Stop with the first command
outstanding. Each cycle checks stream closure, cleared queue and metadata,
and return to the initial descriptor count.

| Jobs | RSS in KiB | Private in KiB | Open descriptors |
| ---: | ---: | ---: | ---: |
| 100 | 2320 | 764 | 4 |
| 1000 | 2392 | 772 | 4 |
| Every thousand through 10000 | 2392 | 772 | 4 |

The regular suite runs 64 mixed cycles as well as the original 64
completions. Neither the target allocator nor a multi-hour workload has
been measured here.

## Collecting the missing evidence

[The sampling tool](../../tools/sample-image-services.sh) takes one
read-only Linux sample per invocation. Use the workload labels `idle`,
`sse1`, `sse4`, `poll`, `upload`, `active`, `drain`, `restart` and
`recovered` during a separately supervised test. By default lighttpd, deneb-api, deneb-mdns and deneb-printsvc
must each have one owner. Pass a comma-separated second argument for
another expected set, including deneb-dfsvc during cloud tests. Duplicate
owners and incomplete reads fail even for optional services. It starts no services
or traffic. Compare CPU tick deltas for the same start time and elapsed
uptime, RSS, private memory, descriptors and socket counts for each
service. Treat missing expected services, duplicate owners, unreadable
counters and restarts inside a measurement window as incomplete evidence.
Socket counts can change while descriptors are being read. Repeat stable
windows and retain only aggregate results. The self-test used synthetic
proc records and an isolated live host child.

**BLOCKED on hardware.** Reproduce the old Pause and Web failures with
current code under supervision. Measure stop latency, position, heater
targets and alerts. Exercise material, leveling cancellation and restart,
diagnostics, USB, Cura, Digital Factory, completed and aborted jobs across
reboot and a representative multi-hour soak. Update and recovery require
their own authorized installation tests. No earlier failure is closed by
these simulations.
