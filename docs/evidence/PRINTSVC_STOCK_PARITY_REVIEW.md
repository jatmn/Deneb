# Native print service and stock behavior

**SOURCE + HOST** · This comparison covers the stock Python `marlindriver`
under `rootfs/home/cygnus/` and the native service in `printsvc/src/`.
The [integration audit](../PRINTSVC_INTEGRATION_AUDIT.md) identifies component
owners. The [evidence ledger](../PRINTSVC_EVIDENCE_LEDGER.md) tracks acceptance.

## Source comparison

| Stock reference | Behavior compared with Deneb |
| --- | --- |
| `print_service.py` | Command REP on localhost port 5556 accepts `GCODE`, `MACRO`, `JOB`, `ABORT`, `PAUSE` and `RESUME`. Only the last three are available while busy. Status PUB on port 5555 uses topic `10001` after executor sync. The native command and status tests cover the wire contract. |
| `marlin_protocol.py`, `marlin_companion/protocol.py` | Stock polls with `M105` and `M114`. Stock `init.gcode` includes `M115`. The native service also probes at startup. Its parser recognizes machine, board, quoted build, temperature, position, R0 and homing reports. The paired `d82245c` capture confirmed only ambient bed, nozzle and topcap readings and the firmware default (`marlin-version` or `none`). |
| `marlin_datalink.py` | Stock sends two `0xff` bytes before replay and ignores nested rejects during resend. Native flow tests cover ACK, rejection, replay and the sequence wrap from 254 to 0. A window of six caused resend debt and partial completion on hardware. The bounded comparison kept four and changed scheduling instead. |
| `coordinator/handlers/printhandling.py`, `marlin_executor.py`, `marlin_companion/stream.py` | Stock releases Z and repeats Z homing during preparation. Native startup omitted both steps. Host tests covered the planner barrier, centering, heater waits, modal setup, `G280` detection in the first 50 non-comment lines and priming when absent. |
| `marlin_executor.py` | Stock finishes on the final queue callback. Native job control keeps the active identity until finish cleanup and planner drain, including packets in flight at EOF. Host abort tests covered wipe, retract, homing, heater and fan shutdown, planner wait and motor release before idle. |
| `marlin_executor.py` pause and resume | The stock path queries position before parking and cooling. The native path required a fresh `M114` report, then on Resume restored the saved nozzle target and waited before restoring position and extrusion. |

## Package-specific observations

These tests used the earlier installation. They cannot establish installed
image behavior. See the [target history](PRINTSVC_TARGET_EVIDENCE_HISTORY.md)
for the later **FAILED** June 28 Pause test, where physical motion continued
after software reported Pause.

- **June 13, 2026.** `6cd72899` started without the second Z home.
  The earlier touchscreen Stop test missed park and home. On `68af57c`,
  Resume tried to restore position cold. On `072edbc`, the nozzle reheated
  before the printer returned to position and continued.
- **June 14.** A Digital Factory job on `6cd72899` finished in place and
  history reported Stopped. On `022077b9` cleanup parked and homed the printer
  and preserved Complete. The Cura 5.13 job on `ff49e86b` completed but
  history recorded zero progress and times.
- **Timing follow-up.** Stock Charon checked `TIME` or `PRINT.TIME`.
  Griffin adjusted the estimate against elapsed time at layer markers.
  On `9cdb5d6f`, native timing started at the model layer, consumed
  `;TIME_ELAPSED` and published `Ttot` and `Tleft`. Progress started at
  zero and advanced during the observed print.

## Evidence limits

Parser tests cannot establish which reports the printer sends. A smoke
test must run and pass before its result can count. A static Python audit
cannot prove every client migrated. Accept `firmware:"none"` only when a paired capture
shows the same stock value. Keep generated fixtures, cluster API tests,
desktop Cura and other slicer output separate. Physical motion records
must identify the axes, homing requirements, expected range and stop
conditions.

## Remaining proof

Keep parity open until each live claim has current hardware evidence.
Update the integration audit when ownership of a client path changes.
The earlier package results leave these checks open on the installed image.

- Verify touchscreen queue, start, Pause/Resume, Stop with park and home,
  completion and stale-state recovery, plus Web status and controls.
- Exercise desktop Cura discovery, upload, start, monitoring, pause,
  resume, abort, deletion and pending jobs. Verify the Digital Factory
  job lifecycle beyond bridge status. Check representative slicer jobs
  through completion, pause, resume and abort without a Python fallback.
- Verify multi-hour stability during active printing, motion and heating.
  Explain or eliminate the observed stepwise growth in RSS and private
  memory.
