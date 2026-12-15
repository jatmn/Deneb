# Digital Factory lifecycle on the retired Deneb overlay

**TARGET · 2026-06-13 to 2026-06-22.** One printer paired, reconnected,
changed name and received cloud jobs with `deneb-dfsvc` and no stock
`connector.py`. **FAILED** trials included unsafe motion on Continue,
cold Resume, missing Stop and finish cleanup, and incorrect job history.
The results below apply only to the named builds. They leave client
coverage, longer sessions, other remote actions and touchscreen Stop edge
cases open. [Later local reconnect tests](DF_CLIENT_SOAK_2026-12-12.md)
have **HOST** evidence only.

## Which process handled each workflow

The overlay replaced `/etc/init.d/digitalfactory` with a script for
`/usr/bin/deneb-dfsvc`. Package audits rejected a Python connector
fallback. The stock coordinator could still start through the installer
recovery path. Compatibility labels such as `coordinator::digitalfactory::`
alone did not identify a running process.

| Workflow | One-shot `deneb-api digital-factory` bridge | Persistent `deneb-dfsvc` connector |
| --- | --- | --- |
| Status display | Queried the Gershwin/ZeroMQ control interface | Supplied live cloud status when running |
| Connect | Created a pair request, enabled and started the service, then sent the RPC | Managed PIN exchange and account confirmation |
| Paired and reconnecting | Exited after each request | Maintained the cloud WebSocket |
| Disconnect | Sent the RPC. The touchscreen flow stopped and disabled the service once pairing cleared | Cleared the cluster ID and published disconnected status |
| Remote jobs and rename | No bridge process required | Handled cloud messages, download and local API requests |
| USB jobs, Cura discovery, language, diagnostics and updates | No dependency | No dependency |

The installer disabled the service at boot without
`ultimaker.option.cluster_id`. The [June 11 bridge sample](BASELINE_MEASUREMENTS.md#digital-factory-bridge-footprint)
records command cost. Stock `connector.py` used 34,328 KB VSZ and
`stardustWebsocketProtocol`.

The API binary included the bridge (`web/src/df_bridge.c` and
`web/src/main.c`) and the local Cura HTTP service. The connector used
`/cluster-api/v1/printers` and `/cluster-api/v1/print_jobs` for status,
upload and start. Pause, resume, abort and force shared local job-action
rules. The connector's `df_is_guid()` accepted lowercase hexadecimal
UUIDs for `job_instance_uuid` and `action_id`. Keep this rule unless stock
source or captured Digital Factory traffic establishes support for
uppercase. Local UUID handling alone cannot establish the cloud grammar.

Removing or disabling cloud pairing cannot count as completing the
native migration. Dropping the feature requires a separate product
decision. Keep the bridge until equivalent behavior is demonstrated.

## 2026-06-13 · Pairing and reconnect

`Deneb_Update_e213599.deneb` ran with touchscreen version `e213599`.
The [measurement helper](../../tools/deneb-df-measure.sh) recorded
process memory, shared pages, file descriptors, threads, CPU jiffies,
owned TCP/UDP sockets, service state, log size and bridge status.
`df_running` required a live connector. The init script could report
`df_init_running=1` even when neither connector existed.

The table gives local `/tmp/df-<sample>.summary` names. All live native
samples had 14 file descriptors, three threads and four TCP sockets.
Stock `connector.py` was absent throughout.

| State | Sample | Native PID | VSZ (KB) | RSS (KB) |
| --- | --- | ---: | ---: | ---: |
| Disabled | `disabled-e213599-v3` | Absent | — | — |
| Enter PIN | `pairing-e213599` | 13157 | 3,744 | 3,032 |
| Connected | `connected-e213599` | 13157 | 3,744 | 3,044 |
| Connected after about 60 s | `connected-e213599-60s` | 13157 | 3,744 | 3,052 |
| Disconnected | `disconnect-e213599` | Absent | — | — |
| Before interruption | `reconnect-baseline-e213599` | 17025 | 3,720 | 3,024 |
| Reconnected | `reconnect-recovery-e213599` | 17025 | 3,728 | 3,036 |
| Renamed | `rename-e213599` | 17025 | 3,776 | 3,068 |
| Material prompt | `remote-print-material-mismatch-wait-user-action-e213599` | 31966 | 3,768 | 3,072 |

- Disabled and disconnected samples showed `df_enabled=0`,
  `df_running=0`, `df_init_running=1` and bridge `state=disconnected`.
  The initial log held 26,733 bytes. After touchscreen confirmation the
  cluster ID disappeared from UCI and syslog confirmed a clean stop.
- The touchscreen went from requesting a PIN through reconnecting to the
  same PIN as `status --timeout 20` (`state=enter_pin`). Syslog recorded
  `connection_request`, `connection_response` and account confirmation.
  Both displays showed connected. Repeated status exchanges had
  `state=2 pin=0`.
- A temporary firewall block of the active cloud peer yielded
  `state=reconnecting`. Removing it restored `state=connected` with
  the same PID. Follow-up inspection found no remaining block rules.
- A cloud rename produced `printer_action_request` and
  `printer_action_response` messages. UCI `ultimaker.option.printer_name`
  and API `friendly_name` agreed on `Ultimaker-2C-test` while connected.

## 2026-06-13 and 14 · Material conflict and print outcomes

On `e213599` the connector downloaded the signed UFP, extracted
`3D/model.gcode` and uploaded it locally. Cura's
`EXTRUDER_TRAIN.0.MATERIAL.GUID` identified the change from Generic
Tough PLA to Generic PLA on material 1. Digital Factory showed “In
transit…” and requested the change. The touchscreen showed the decision.
The job had `status="wait_user_action"`, `started=false` and
`configuration_changes_required` with `type_of_change="material_change"`.
`/api/v1/printer/status` stayed idle.

| Package | Supervised result |
| --- | --- |
| `e213599`, Cancel | The job list returned `[]`, pending metadata disappeared and the printer stayed idle. |
| `e213599`, Continue Anyway | **FAILED.** Software reported printing while the printer skipped preparation and moved unsafely. The user rebooted. The pre-reboot sample was `df-remote-print-material-mismatch-continue-printing-e213599.summary`. |
| `7be1d77` | Start succeeded. **FAILED** controls and cleanup. Status offered only Stop, which returned idle without the expected park/home routine. |
| `68af57c` | Pause changed to Resume and Stop behaved as expected. **FAILED** Resume moved after cooldown without reheating. |
| `072edbc` | Resume restored the saved nozzle target, waited for temperature, returned to position and continued. Startup still homed Z twice. |
| `6cd72899` | Omitting the normal Z release and second home eliminated the startup delay. **FAILED** completion on June 14. The file finished, but the head and bed stayed at the final position and history said `stopped`. The Cura ending included `M140 S0`, `M107` and `M104 S0`. |
| `022077b9` | After host checks of finish cleanup and status preservation, the follow-up print ended with the expected actions. `JOB` reported `Complete`, history said `completed` and the job list returned `[]`. |

The post-incident stock source review found `home_and_center_head.gcode`,
`M18 Z`, a motion wait, heating/extraction and `G28 Z` before `JOB`.
Startup checked the first 50 lines for `G280`, primed to the tip if
absent and handled `G90`, `M82`, `G92 E0`, `G0 F9000` and `G280`
expansion. Host tests covered the native implementation before the
temporary rejection of `G280` jobs was lifted. The later [June 28
physical Pause failure](../archive/COORDINATOR_PARITY_COMPLETION_PLAN.md#2026-06-28-no-coordinator-physical-test-evidence)
limits what the earlier screen transitions establish.

## 2026-06-22 · Job without conflict and command-line pairing

- `a236e954` received `UM2C_keychain_spinner_vv_vcdesign.gcode`.
  The job reached `printing`. The job-action API returned
  `{"message":"OK"}` on abort, printer status returned to `idle` and
  the queue emptied. Connected-ready, two active samples and cleanup
  showed `deneb-dfsvc`, `deneb-printsvc` and `deneb-ui` with no live
  Python. The local inventories were `deneb-inventory-df-remote-print-a236e954.md`,
  `deneb-inventory-df-remote-print-active2-a236e954.md` and
  `deneb-inventory-df-remote-print-stop-a236e954.md`.
- A **dirty build** of `a236e954` began without a cluster ID, pair
  request or connector process. The service was disabled and stopped.
  `deneb-api digital-factory connect --timeout 60` created the request,
  logged `enable_rc=0 start_rc=0` and returned `state=enter_pin`.
  `deneb-inventory-df-connect-fix-a236e954-dirty.md` showed no live
  Python. This sample ended at the PIN prompt.
