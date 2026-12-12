# Connect v1 controller contract, 2026-12-11

**SOURCE + HOST.** This step 8 prerequisite adds host tests only. It makes
no change to controller code, the shipped firmware, serial dispatch or job
admission. No controller was connected, built, flashed, heated or moved.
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
  give 68 inventory rows. A local comparison matched all 60 numbered G/M
  cases, including the 19 additions, two disabled cases and a stub. The
  remaining rows cover three removed handlers, the single tool and four
  host operations. The inventory checks
  case-sensitive parameters including `M142 w` and the distinction between
  `I` and `i` for PID. The five number collisions with Marlin 2.1.2.8 stay
  blocked from direct reuse. They are `M290`, `M401`, `M405`, `M406` and
  `M407`. The test compares the additions and collisions with the audit.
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

## Host result

In a clean Debug build of the step 6 changes and these tests, all 15 CTest
cases passed. The two new cases also passed in Release.

```sh
cmake -S printsvc -B build/ci-printsvc -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-printsvc --parallel 4
ctest --test-dir build/ci-printsvc --output-on-failure
```

Nine local fixture mutations each failed as expected. They removed an added
command, changed the light parameter case, hid the probe collision, changed
the PID parameter case, dropped a removed command, duplicated a flow command,
renamed a stop reason, damaged a packet and changed a coordinate.

The integrated host build, including storage, the status monitor and
slicer preflight, passed all 18 CTests. Neither the contract fixtures
nor the offline checker run on the printer.

## Open gates

The current host does not normalize the unlabelled scalar home distance,
`M119` states, compact `M401` stop position or all private replies. `M105`
parsing uses temperature and presence data and leaves heater output and flow
without separate status fields. These fixtures apply to host-generated
commands. Input preflight, including the receiver length limit and
unsupported commands in job files, is a separate check.

No merge-time hardware run is needed for these test-only changes. Native
AVR recovery and stable Linux-side workflows remain prerequisites to the
controller port. Reproducible reference builds, safe traces, modern command
translation, slicer preflight, serial corruption and recovery tests, and
supervised hardware acceptance all remain open. A host pass grants no
permission for controller writes or a release.
