# Connect v1 controller contract, 2026-12-11

**SOURCE + HOST.** This step 8 prerequisite tests the Linux host and corrects
its handling of duplicate Connect acknowledgements. Controller code, the
carried firmware and job admission are unchanged. No controller was connected, built, flashed, heated or moved.
Merge after the [step 6 position parser fix](PAUSE_STOP_2026-12-11.md)
and [generated prime cleanup](GENERATED_G10_2026-12-11.md). The compact
`M114` and bare `G280` fixtures depend on those changes.

## Sources and coverage

The [v1 tables](../../printsvc/tests/connect-v1/README.md) extend the
[July audit](MARLIN_COMMAND_PROTOCOL_AUDIT.md). The reference for Connect is
the [public source identified by the project](../SOURCE_PROVENANCE.md)
at `acb22046c69a`. The fixtures are synthetic. Correspondence between the
published source and the carried binary still needs independent proof.

- [Command dispatch](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/Marlin_main.cpp)
  and [configuration](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/Configuration.h)
  give 68 inventory rows. The 60 numbered G/M cases include 19 additions,
  two disabled cases and a stub. The remaining rows cover three removed
  handlers, the single tool and four host operations. Five numbers collide
  with Marlin 2.1.2.8 and stay blocked from direct reuse. These are `M290`,
  `M401`, `M405`, `M406` and `M407`.
- The [stop definitions](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/Stop.h)
  and [message handling](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/Stop.cpp)
  give 20 reason IDs including the silent intentional stop. Nineteen
  synthetic errors exercise the real fault parser. The 16 response samples
  include temperatures, top-cap presence, logical position, identity,
  homing, an electrical fault and unparsed controller output.
- The [serial implementation](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/SerialProtocol.cpp)
  and [command size](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/Configuration_adv.h)
  define the framing boundary. Eleven fixed packets exercise the production
  encoder. Checks cover bad CRCs, duplicate ACKs, planner backpressure,
  capacity updates, resend bytes, sequence wrap, resynchronization and a
  power fault preceding an ACK. The actual host rewrites for `M109`, `M190`,
  `M117` and `G280 S1` are also tested. The bare `G280` rewrite must
  omit removed `G10` and `G11` commands.

## What the checks establish

The source comparison was a separate offline check outside the repository.
An AWK scan of the pinned `Marlin_main.cpp` extracted integer case labels
from the G switch at lines 609–781 and the M switch at lines 782–1448,
including conditional branches. The sorted identifiers matched all 60 G/M
rows marked `existing`, `added`, `disabled` or `stub`. This compared numbers
only. CTest neither downloads nor parses controller source.

The inventory test reads the July audit to check all 19 additions and five
conflicts. It also compares the exact letters printed in the six explicit
parameter signatures, `M142 w`, `M290 PI`, `M291 RAV`, `M292 TRVP`,
`M405 SA` and `M407 S`. Other parameter lists, including the `I` and `i`
distinction in `M301` and `M304`, are hand-transcribed regression data.
The response categories, stop names and sample text are also hand-entered.
Matching those expectations tests consistency and host handling of synthetic
inputs. It does not independently verify the controller's responses.

## Host result

In the isolated build, the Debug print-service suite passed all 16 CTest
cases. The three Connect cases also passed in Release.

```sh
cmake -S printsvc -B build/ci-printsvc -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-printsvc --parallel 4
ctest --test-dir build/ci-printsvc --output-on-failure
```

The new `deneb-connect-mutations` test repeats the nine original edits
on temporary copies of the fixtures. It removes an added command, changes
light parameter case, hides the probe collision, changes PID parameter case,
drops a removed command, duplicates a flow command, renames a stop reason,
damages a packet and changes a coordinate. It also changes one letter in
each of the six audit rows while leaving the fixtures intact. All 15 edits
were rejected with the expected diagnostics.

The integrated host build, including storage, the status monitor and
slicer preflight, passed all 19 CTests. Neither the contract fixtures
nor the offline checker run on the printer.

## Open gates

The current host does not normalize the unlabelled scalar home distance,
`M119` states, compact `M401` stop position or all private replies. `M105`
parsing uses temperature and presence data and leaves heater output and flow
without separate status fields. These fixtures apply to host-generated
commands. Input preflight, including the receiver length limit and
unsupported commands in job files, is a separate check.

The stricter duplicate ACK assertion failed on the original host handler.
It reported a fresh event even though the acknowledged packet had retired.
The corrected handler ignores an ACK without a pending slot before updating
planner capacity or resend state. The host test requests a resend of
sequence 1, delivers a delayed ACK for retired sequence 0, then repeats
the request for sequence 1. The old ACK gives no evidence that sequence 1
arrived, so it leaves the resend pending. The repeated request returns
zero and the resend count stays at one. The ACK for sequence 1 clears
the pending resend while the controller fault stays latched. Neither a
duplicate resend request nor a request for a retired packet overwrote
the newer capacity reported by a standalone queue frame.

If the resent packet is lost, repeated requests alone cannot recover it.
Without an ACK for a pending packet or a protocol resynchronization,
the host can stall. Test this loss case before relying on resend recovery
on hardware. The fixture makes no claim of automatic recovery.

The host test also checks the exact
`G92 E-16.5` origin and excludes lowercase and line-numbered retracts.
Verify the host change with the contract and print-service suites before
merge. Exercise delayed ACKs and planner capacity under supervision before
relying on this behavior on a printer. Native
AVR recovery and stable Linux-side workflows remain prerequisites to the
controller port. Reproducible reference builds, safe traces, modern command
translation, slicer preflight, serial corruption and recovery tests, and
supervised hardware acceptance all remain open. A host pass grants no
permission for controller writes or a release.
