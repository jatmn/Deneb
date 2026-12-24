# Pause, Resume and Stop in place, 2026-12-11

**SOURCE + HOST. TARGET remains blocked.** No printer was connected, heated,
moved, rebooted or written. The [July target record](TARGET_AUTOMATION_2026-07-10.md)
still applies to its named package. The earlier hands-on Pause failure and
the out-of-envelope Z205 that prevented a retry remain part of that history.

Since 2026-12-23 the service follows its own commands and
[parks the nozzle away from the part](PAUSE_PARK_2026-12-23.md) when position,
homing and modes are known. The hold described here remains for every other
case. Stop is unchanged.

## Decision

A position report does not establish homing, feed rate or the job's XYZ and
extrusion modes. A fixed park or a relative lift could cross a limit, and an
absolute return could be interpreted as a relative move. The print service now
holds in place. It generates no motion or extrusion on Pause, Resume or Stop.
It preserves job modes across Pause and Resume.

- Pause stops new job lines, waits for earlier ACKs and drains planner moves
  with `M400`. It requests nozzle off with `M104 S0` before waiting for
  `M114`. A new finite XYZE report and ACK are required before Paused.
  All phases share a 60-second deadline. The bed target stays in effect.
- Resume requires the original snapshot, matching reported XYZE and a valid
  positive saved nozzle target. With a missing, zero or invalid target the
  job stays paused and the refusal identifies the nozzle target. Stop is
  the only normal exit. For a valid target, the host enters Preparing, sends
  `M104` and requires fresh `M105` confirmation of target and heat plus all
  outstanding ACKs before streaming. Preparation and in-file waits survive
  Pause. The Resume deadline is ten minutes. Invalid or non-finite position
  reports while holding position fault the job even if the next report
  in the same read is valid.
- Stop closes the job stream and invalidates the snapshot. Outstanding
  replies must drain. A request to resend cancelled work faults the service.
  Cleanup sends `M401`, `M104 S0`, `M140 S0`, fan off, `M400`, `G90`, `M82`
  and `M84`, one command per ACK. The earlier of 60 seconds and any pending
  Pause deadline applies. Failure leaves host work stopped and attempts
  quick-stop and heater shutdown once. Delivery on a faulted link is uncertain.

## Resume confirmation and its limits

The [published temperature handler](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/Marlin_main.cpp#L855-L911)
prints an unnumbered temperature line before the
[numbered reply](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/Marlin_main.cpp#L1497-L1501).
Resume requires two consecutive ready samples. Each must be a single
`T0:` report followed by the ACK for that specific probe. One hot reading,
a later position ACK that retires both packets, or a missing required bed
reading cannot release the position check. If Pause interrupted preparation,
the service stays in Preparing until the remaining preparation steps finish.

This ordering check cannot identify the source of unnumbered temperatures.
Two delayed reports replacing both real responses in precisely the expected
order would be indistinguishable. Confirm reply format, ordering and heater
behavior with supervised hardware evidence before relying on Resume.
Human review of these conditions and the Stop sequence remains required.

## Host results

The integrated Debug host build passed all 15 print-service CTest cases.
The earlier isolated core test also passed with `-fsanitize=undefined -fno-sanitize-recover=undefined`.

```sh
cmake -S printsvc -B build/ci-printsvc -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-printsvc --parallel 4
ctest --test-dir build/ci-printsvc --output-on-failure
bash tools/deneb-printsvc-smoke-selftest.sh
shellcheck --severity=warning tools/deneb-printsvc-smoke{,-selftest}.sh
```

Socket tests exercise the service, packet encoder and reply parser. They
include the compact `M114` field layout from the [published Connect
handler](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/Marlin_main.cpp#L977-L995).
With `Z:3.75E:-1.50`, the previous host `sscanf` consumed the E as an
incomplete exponent and matched only three axes. Parsing fields individually
accepts adjacent and spaced labels and rejects missing values. After
`G91`, reports at Z 0, 190, 205 and 207 produce no generated travel. The
last two are synthetic readings, never commanded destinations. Tests cover
a non-finite report, changed position during reheat, stale periodic replies,
missing ACKs, repeated Pause, Stop during each handshake stage, dropped
sequence, cancelled resend, timeout, explicit nozzle off and preheat waits.
A file fixture sets a nozzle target, then turns the nozzle off with `M104 S0`.
After the pause handshake, Resume fails, the next job line stays unread and
Stop closes the job. The socket test checks that this refusal sends nothing
and that a later position change still faults the job. A mismatch detected
during Resume itself also faults the job, even if coordinates later return
to the saved values.
A heated Resume test withholds the new reading, sends cold telemetry, then
checks readiness and faults on missing, mismatched or invalid heat data.
The Stop test checks the transmitted commands through the final ACK and
requires an empty transmit window before idle.
The host tests rejected both nozzle and bed target changes while paused,
including a bed with no outstanding wait. After a simulated return to
healthy status, a second fault triggered another shutdown attempt.
The fixture does not establish a live recovery procedure.

The active fixture starts at Z185 at F300 then descends in 0.1 mm steps at
F15. The representative XYZ fixture spans Z184.4 to Z185. Both leave room
for the normal 3 mm completion lift. Negative tests reject Z205, Z206.8,
Z187.1 with the lift, X190.1 and negative Y. Synthetic API tests withhold
Resume on a failed status read or a pausing, idle or error response.
These checks cover the generated fixtures, not arbitrary job preflight.

## Required target work

Before merge, review the Stop-only limitation with the owner. In particular,
a file that turns the nozzle off before Pause cannot resume from that point.
No alternate temperature or cold continuation is authorized by these tests.

Keep the safety gate open. On a separately authorized, supervised image
test, verify homing and review the entire job, including startup and finish.
Keep commanded XYZ within 0..190 mm. Begin with no heat or extrusion. Stop
on any alert, unexpected motion, unknown state or lost ownership. Test Pause
during preparation and streaming, repeated Pause, Resume and Stop from each
state. Observe actual motion ending before Paused, physical stop latency,
no restart after Stop and zero new alerts. Connect's queued `M401` can wait
behind prior commands. An ACK cannot prove physical rest.

The published Connect implementation can update lifetime statistics in
controller EEPROM when a hot nozzle target is turned off. Obtain explicit
approval for that side effect as well as for any heated test.

A stationary hot nozzle can mark the part or ooze while cooling and reheating.
Reported coordinates cannot detect lost steps or motor release during a long
pause. Check these effects and actual heater shutdown before accepting heated
workflows. Heating requires separate approval and the repository limits of
50 C bed and 195 C nozzle. No target pass or release approval follows from
the host tests.
