#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# Shell-only synthetic coverage for deneb-printsvc-smoke summary verifiers.
# This does not replace live hardware smoke runs; it proves the evidence
# checkers accept the required full native/resource shape without Python.

set -eu

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
TMP_DIR="${TMPDIR:-/tmp}/deneb-printsvc-smoke-selftest.$$"
STOCK_SUMMARY="$TMP_DIR/stock.summary"
NATIVE_SUMMARY="$TMP_DIR/native.summary"

# Support source names and the extensionless tools in a staged package.
smoke_tool() {
    if [ -f "$1.sh" ]; then
        printf '%s.sh\n' "$1"
    else
        printf '%s\n' "$1"
    fi
}
VERIFY=$(smoke_tool "$SCRIPT_DIR/deneb-printsvc-smoke-verify")
COMPARE=$(smoke_tool "$SCRIPT_DIR/deneb-printsvc-smoke-compare")
SMOKE=$(smoke_tool "$SCRIPT_DIR/deneb-printsvc-smoke")

expect_failure() {
    label="$1"
    shift
    if "$@" > "$TMP_DIR/$label.out" 2>&1; then
        cat "$TMP_DIR/$label.out"
        echo "FAIL: expected command to fail: $label" >&2
        exit 1
    fi
    echo "PASS: expected failure: $label"
}

# Apply each fault to a fresh copy of the valid evidence. Both the standalone
# verifier and the stock comparison must independently reject the result.
reject_native_summary() {
    verifier_case=$1
    fault=${verifier_case#verify_rejects_}
    shift
    invalid_summary="$TMP_DIR/$fault.summary"
    "$@" "$NATIVE_SUMMARY" > "$invalid_summary"
    expect_failure "$verifier_case" sh "$VERIFY" --full "$invalid_summary"
    expect_failure "compare_rejects_$fault" sh "$COMPARE" "$STOCK_SUMMARY" "$invalid_summary"
}

reject_missing_phase() {
    reject_native_summary "$1" grep -v "phase=$2 "
}

# Check one verifier mode or a stock comparison after editing a native record.
reject_edited_summary() {
    tool=$1
    case_name=$2
    invalid_summary="$TMP_DIR/$case_name.summary"
    sed "$3" "$NATIVE_SUMMARY" > "$invalid_summary"
    shift 3
    if [ "$tool" = "$COMPARE" ]; then
        set -- "$@" "$STOCK_SUMMARY"
    fi
    expect_failure "$case_name" sh "$tool" "$@" "$invalid_summary"
}

cleanup() {
    rm -rf "$TMP_DIR"
}
trap cleanup EXIT HUP INT TERM

mkdir -p "$TMP_DIR"

cat > "$STOCK_SUMMARY" <<'EOF'
2026-06-08T00:00:00Z start api=http://127.0.0.1/api/v1 cluster_api=http://127.0.0.1 stock=1 native=0 heat=0 motion=0 macro=0 local_job=0 job=0 cura_job=0 preheat_abort=0 active_abort=0 active_abort_delay=60 complete_job=1 pause_resume=0 restart=0 boot_sync=1
2026-06-08T00:00:00Z sample=initial mem_total_kb=250000 mem_used_kb=120000
2026-06-08T00:00:00Z sample=initial uptime_seconds=100
2026-06-08T00:00:00Z sample=initial cpu_total_jiffies=1000
2026-06-08T00:00:00Z sample=initial load1=0.20
2026-06-08T00:00:00Z phase=printsvc-self-test rc=0
2026-06-08T00:00:00Z phase=stock-driver-process kind=process deneb_printsvc=0 print_service_py=1 rc=0
2026-06-08T00:00:00Z snapshot=initial
2026-06-08T00:00:00Z phase=status-initial kind=api method=GET path=/printer/status rc=0 status=idle body=idle
2026-06-08T00:00:00Z phase=printer-initial kind=api method=GET path=/printer rc=0 body={status:idle}
2026-06-08T00:00:00Z sample=initial pid=111 vmsize_kb=33000 vmrss_kb=12000 command="/usr/bin/python3 /home/cygnus/marlindriver/print_service.py"
2026-06-08T00:00:00Z sample=initial pid=112 vmsize_kb=42000 vmrss_kb=30000 command="/usr/bin/python3 /home/cygnus/coordinator.py"
2026-06-08T00:00:10Z phase=boot-sync-ready elapsed_seconds=10 uptime_delta_seconds=10 route_body=_print_backend:native_native_only_route:true status=idle status_body=idle rc=0
2026-06-08T00:00:11Z snapshot=firmware-proof
2026-06-08T00:00:11Z phase=firmware-proof kind=api root_rc=0 bed_rc=0 nozzle_rc=0 airmanager_rc=0 rc=0 firmware=Apr_30_2020 machine_type=E2 pcb_id=4 pcb_id_valid=true bed_current=29.5 bed_target=0.0 nozzle_current=31.2 nozzle_target=0.0 topcap_present=true topcap_current=30.1 status=idle
2026-06-08T00:01:00Z phase=job-throughput path=/home/3D/stock.gcode bytes=10000 elapsed_seconds=20 bytes_per_second=500 rc=0
2026-06-08T00:01:00Z phase=complete-job-position running_z=207.0 final_z=111.0 delta_z=96.000 rc=0
2026-06-08T00:02:00Z sample=final mem_total_kb=250000 mem_used_kb=122000
2026-06-08T00:02:00Z sample=final uptime_seconds=220
2026-06-08T00:02:00Z sample=final cpu_total_jiffies=1500
2026-06-08T00:02:00Z sample=final load1=0.30
2026-06-08T00:02:00Z sample=final pid=111 vmsize_kb=33000 vmrss_kb=12100 command="/usr/bin/python3 /home/cygnus/marlindriver/print_service.py"
2026-06-08T00:02:00Z sample=final pid=112 vmsize_kb=42000 vmrss_kb=30000 command="/usr/bin/python3 /home/cygnus/coordinator.py"
2026-06-08T00:02:00Z snapshot=final
EOF

# Each native snapshot records both API views. Keep the active and Stop
# flags explicit: manual heating and a draining abort disagree on both.
event() {
    printf '2026-06-08T00:%sZ %s\n' "$1" "$2"
}

snapshot() {
    event "$1" "snapshot=$2"
    if [ "${6-}" = route ]; then
        event "$1" "phase=route-$2 kind=api method=GET path=/api/v1/deneb/print_backend rc=0 body=_print_backend:native_native_only_route:true"
    fi
    event "$1" "phase=status-$2 kind=api method=GET path=/printer/status rc=0 status=$3 body=$3"
    event "$1" "phase=printer-$2 kind=api method=GET path=/printer rc=0 body={status:$3,native_active:$4,native_stop_allowed:$5}"
}

abort_sequence() {
    event "$1" "phase=$2-abort ${3:-kind=api rc=0}"
    snapshot "$1" "$2-abort-requested" aborting true false
    snapshot "$1" "$2-abort-draining" aborting true false
    snapshot "$1" "$2-aborted" idle false false
}

{
    event 00:00 'start api=http://127.0.0.1/api/v1 cluster_api=http://127.0.0.1 native=1 heat=1 motion=1 macro=1 local_job=1 job=1 cura_job=1 preheat_abort=1 active_abort=1 active_abort_delay=60 complete_job=1 pause_resume=1 restart=1 boot_sync=1'
    event 00:00 'phase=printsvc-self-test rc=0'
    snapshot 00:00 initial idle false false route
    event 00:00 'sample=initial mem_total_kb=250000 mem_used_kb=100000'
    event 00:00 'sample=initial uptime_seconds=100'
    event 00:00 'sample=initial cpu_total_jiffies=1000'
    event 00:00 'sample=initial load1=0.10'
    event 00:00 'sample=initial pid=222 vmsize_kb=9000 vmrss_kb=3000 command="/usr/bin/deneb-printsvc"'
    event 00:00 'sample=initial pid=223 vmsize_kb=65000 vmrss_kb=50000 command="/usr/bin/deneb-api"'
    event 00:01 'phase=native-route-enabled previous=native-only'
    event 00:01 'phase=native-driver-process kind=process deneb_printsvc=1 print_service_py=0 rc=0'
    snapshot 00:01 native-enabled idle false false route
    event 00:02 'phase=boot-sync-ready elapsed_seconds=2 uptime_delta_seconds=2 route_body=_print_backend:native_native_only_route:true status=idle status_body=idle rc=0'
    event 00:02 snapshot=client-proof
    event 00:02 'phase=client-deneb-route kind=api method=GET path=/api/v1/deneb/print_backend rc=0 body=_print_backend:native_native_only_route:true'
    event 00:02 'phase=client-um-status kind=api method=GET path=/printer/status rc=0 status=idle body=idle'
    event 00:02 'phase=client-um-printer kind=api method=GET path=/printer rc=0 body={status:idle,native_active:false,native_stop_allowed:false}'
    event 00:02 'optional_phase=client-um-print-job kind=client-get method=GET path=/print_job optional_rc=8 body=unknown'
    event 00:02 'phase=client-um-system kind=client-get method=GET path=/system rc=0 body={hostname:deneb}'
    event 00:02 'phase=client-cura-printers kind=client-get method=GET path=/printers rc=0 body=[{status:idle}]'
    event 00:02 'phase=client-cura-print-jobs kind=client-get method=GET path=/print_jobs rc=0 body=[]'
    event 00:02 'phase=client-cura-materials kind=client-get method=GET path=/materials rc=0 body=[]'
    event 00:02 'phase=client-digital-factory-status kind=digital-factory command=deneb-api_digital-factory_status installed=1 rc=0 body=status=timeout'
    event 00:02 'phase=client-proof-complete rc=0'
    event 00:02 snapshot=firmware-proof
    event 00:02 'phase=firmware-proof kind=api root_rc=0 bed_rc=0 nozzle_rc=0 airmanager_rc=0 rc=0 firmware=Apr_30_2020 machine_type=E2 pcb_id=4 pcb_id_valid=true bed_current=30.3 bed_target=0.0 nozzle_current=32.8 nozzle_target=0.0 topcap_present=true topcap_current=31.0 status=idle'
    event 00:03 'phase=heat-safety kind=physical axes=none required_home=none travel=bed_to_40C_nozzle_to_50C_then_cooldown stop_conditions=temperature_sensor_fault_or_runaway rc=0'
    event 00:03 'phase=bed-low-heat kind=api rc=0'
    event 00:03 'phase=nozzle-low-heat kind=api rc=0'
    snapshot 00:03 heating heating false true
    event 00:04 'phase=bed-cooldown kind=api rc=0'
    event 00:04 'phase=nozzle-cooldown kind=api rc=0'
    snapshot 00:04 cooldown idle false false
    event 00:05 'phase=motion-safety kind=physical axes=Z required_home=Z travel=z_home_to_max_only stop_conditions=z_endstop_or_unexpected_direction rc=0'
    event 00:05 'phase=z-home kind=api rc=0'
    snapshot 00:05 motion idle false false
    event 00:06 'phase=macro-safety kind=physical axes=XYZ required_home=XYZ travel=stock_home_macro stop_conditions=endstop_or_unexpected_motion rc=0'
    event 00:06 'phase=macro-home kind=api rc=0'
    snapshot 00:06 macro idle false false
    event 00:07 'phase=local-job-safety kind=physical axes=job_defined required_home=z_home travel=user_supplied_gcode stop_conditions=endstop_temperature_or_unexpected_motion rc=0'
    event 00:07 'phase=local-job-native kind=printsvc-cli path=/media/usb/local.gcode rc=0'
    event 00:07 'phase=local-job-start path=/media/usb/local.gcode source=USB rc=0'
    event 00:07 'phase=local-job-accepted deneb_state=pre_print native_active=true native_stop_allowed=true source=USB rc=0'
    event 00:07 'phase=local-job-abort rc=0'
    event 00:07 'phase=local-job-aborted-state deneb_state=idle native_active=false native_stop_allowed=false source=USB rc=0'
    event 00:08 'phase=job-safety kind=physical axes=XYZ required_home=home travel=pause_resume_restore_and_user_supplied_gcode_until_abort stop_conditions=endstop_temperature_or_unexpected_motion rc=0'
    event 00:08 'phase=job-start kind=multipart path=/tmp/job.gcode rc=0'
    snapshot 00:08 job-running printing true true
    event 00:09 'phase=job-pause kind=api rc=0'
    snapshot 00:09 job-paused paused true true
    event 00:10 'phase=job-resume kind=api rc=0'
    snapshot 00:10 job-resumed printing true true
    abort_sequence 00:11 job
    event 00:12 'phase=cura-job-safety kind=physical axes=job_defined required_home=z_home travel=cura_uploaded_gcode_until_abort stop_conditions=endstop_temperature_or_unexpected_motion rc=0'
    event 00:12 'phase=cura-job-start kind=cluster-multipart path=/tmp/cura.gcode rc=0'
    snapshot 00:12 cura-job-running printing true true
    abort_sequence 00:13 cura-job 'kind=cluster-api method=DELETE path=/print_jobs/current rc=0'
    event 00:14 'phase=preheat-abort-safety kind=physical axes=job_defined required_home=z_home travel=preheat_until_abort stop_conditions=temperature_sensor_fault_or_unexpected_motion rc=0'
    event 00:14 'phase=preheat-abort-start kind=multipart path=/tmp/preheat.gcode rc=0'
    snapshot 00:14 preheat-abort-active printing true true
    abort_sequence 00:15 preheat
    event 00:16 'phase=active-abort-safety kind=physical axes=job_defined required_home=z_home travel=user_supplied_gcode_until_active_abort stop_conditions=endstop_temperature_or_unexpected_motion rc=0'
    event 00:16 'phase=active-abort-start kind=multipart path=/tmp/active.gcode rc=0'
    snapshot 00:16 active-abort-printing printing true true
    abort_sequence 00:17 active
    event 00:18 'phase=complete-job-fixture-check path=/tmp/complete.gcode rc=0 reason=progress_command'
    event 00:18 'phase=complete-job-safety kind=physical axes=Z required_home=z_home travel=bounded_relative_Z_negative_max_96mm stop_conditions=z_endstop_or_unexpected_direction rc=0'
    event 00:18 'phase=complete-job-start kind=multipart path=/tmp/complete.gcode rc=0'
    snapshot 00:18 complete-job-running printing true true
    event 00:38 'phase=job-completion-wait elapsed=20 rc=0'
    event 00:38 'phase=job-throughput path=/tmp/complete.gcode bytes=9000 elapsed_seconds=18 bytes_per_second=500 rc=0'
    event 00:38 snapshot=job-completed
    event 00:38 'phase=status-job-completed kind=api method=GET path=/printer/status rc=0 status=idle body=idle'
    event 00:38 'phase=printer-job-completed-flow-wait elapsed=0 status=idle native_active=false native_stop_allowed=false flow_inflight=0 flow_resend=0 rc=0'
    event 00:38 'phase=printer-job-completed kind=api method=GET path=/printer rc=0 body={status:idle,native_active:false,native_stop_allowed:false,flow_inflight:0,flow_resend:0}'
    event 00:38 'phase=complete-job-position running_z=207.0 final_z=111.0 delta_z=96.000 rc=0'
    event 00:39 'phase=service-restart kind=service-restart rc=0'
    snapshot 00:39 service-restarted idle false false route
    event 01:00 'sample=final mem_total_kb=250000 mem_used_kb=101000'
    event 01:00 'sample=final uptime_seconds=160'
    event 01:00 'sample=final cpu_total_jiffies=1300'
    event 01:00 'sample=final load1=0.15'
    event 01:00 'sample=final pid=222 vmsize_kb=9000 vmrss_kb=3100 command="/usr/bin/deneb-printsvc"'
    event 01:00 'sample=final pid=223 vmsize_kb=65000 vmrss_kb=50000 command="/usr/bin/deneb-api"'
    event 01:00 snapshot=final
} > "$NATIVE_SUMMARY"

sh "$VERIFY" --stock --resources "$STOCK_SUMMARY"
sh "$VERIFY" --full "$NATIVE_SUMMARY"
sh "$COMPARE" "$STOCK_SUMMARY" "$NATIVE_SUMMARY"
sh "$COMPARE" --require-reduction "$STOCK_SUMMARY" "$NATIVE_SUMMARY"

grep -E 'start |sample=initial |sample=final |phase=printsvc-self-test |phase=native-route-enabled |phase=native-driver-process |snapshot=initial|snapshot=native-enabled|snapshot=final|phase=route-initial |phase=status-initial |phase=printer-initial |phase=route-native-enabled |phase=status-native-enabled |phase=printer-native-enabled |phase=boot-sync-ready |snapshot=client-proof|phase=client-|snapshot=firmware-proof|phase=firmware-proof |phase=complete-job-|snapshot=complete-job-running|phase=status-complete-job-running |phase=printer-complete-job-running |phase=job-completion-wait |phase=job-throughput |phase=complete-job-position |snapshot=job-completed|phase=status-job-completed |phase=printer-job-completed-flow-wait |phase=printer-job-completed |phase=service-restart |snapshot=service-restarted|phase=route-service-restarted |phase=status-service-restarted |phase=printer-service-restarted ' \
    "$NATIVE_SUMMARY" > "$TMP_DIR/native-resource-only.summary"
grep -E 'phase=heat-|phase=bed-|phase=nozzle-|snapshot=heating|snapshot=cooldown|phase=status-heating |phase=printer-heating |phase=status-cooldown |phase=printer-cooldown |phase=motion-|phase=z-home |snapshot=motion|phase=status-motion |phase=printer-motion |phase=macro-|snapshot=macro|phase=status-macro |phase=printer-macro |phase=local-job-|phase=job-safety |phase=job-start |snapshot=job-|phase=status-job-|phase=printer-job-|phase=job-pause |phase=job-resume |phase=job-abort |phase=cura-job-|snapshot=cura-job-|phase=status-cura-job-|phase=printer-cura-job-|phase=preheat-abort-|snapshot=preheat-|phase=status-preheat-|phase=printer-preheat-|phase=active-abort-|snapshot=active-|phase=status-active-|phase=printer-active-' \
    "$NATIVE_SUMMARY" > "$TMP_DIR/native-workflow-only.summary"
sh "$COMPARE" --require-reduction "$STOCK_SUMMARY" \
    "$TMP_DIR/native-resource-only.summary" \
    "$TMP_DIR/native-workflow-only.summary"
echo "PASS: split native resource/workflow evidence accepted"

sed '/phase=status-complete-job-running /s/status=printing/status=idle/; /phase=status-complete-job-running /s/body=printing/body=idle/; /phase=printer-complete-job-running /s/status:printing/status:idle/; /phase=printer-complete-job-running /s/native_active:true/native_active:false/; /phase=printer-complete-job-running /s/native_stop_allowed:true/native_stop_allowed:false/; /phase=job-completion-wait /s/elapsed=20/elapsed=0/' \
    "$NATIVE_SUMMARY" > "$TMP_DIR/native-fast-complete.summary"
sh "$VERIFY" --full "$TMP_DIR/native-fast-complete.summary"
sh "$COMPARE" "$STOCK_SUMMARY" "$TMP_DIR/native-fast-complete.summary"
echo "PASS: fast natural completion evidence accepted"

sh "$SMOKE" --summary-parser-selftest \
    --log "$TMP_DIR/parser.log" \
    --summary "$TMP_DIR/parser.summary"

reject_native_summary verify_rejects_missing_active_stop \
    sed 's/native_stop_allowed:true/native_stop_allowed:false/g'

# The native source audit checks this safety-plan rejection by name.
reject_missing_phase verify_rejects_missing_physical_safety active-abort-safety

reject_native_summary verify_rejects_missing_initial_idle \
    sed '/phase=status-initial /s/status=idle/status=printing/; /phase=status-initial /s/status:idle/status:printing/; /phase=printer-initial /s/native_active:false/native_active:true/; /phase=printer-initial /s/native_stop_allowed:false/native_stop_allowed:true/'

reject_edited_summary "$VERIFY" verify_rejects_manual_heat_printing \
    '/phase=status-heating /s/status=heating/status=printing/' --native --heat
reject_edited_summary "$COMPARE" compare_rejects_manual_heat_active \
    '/phase=printer-heating /s/native_active:false/native_active:true/'

reject_edited_summary "$COMPARE" compare_rejects_missing_one_active_stop \
    '/phase=printer-cura-job-running /s/native_stop_allowed:true/native_stop_allowed:false/'

reject_edited_summary "$VERIFY" verify_rejects_pause_resume_without_all_axis_home \
    '/phase=job-safety /s/axes=XYZ required_home=home/axes=job_defined required_home=z_home/' --native --job --pause-resume

reject_edited_summary "$COMPARE" compare_rejects_missing_one_inactive_stop \
    '/phase=printer-job-completed /s/native_stop_allowed:false/native_stop_allowed:true/'

reject_native_summary verify_rejects_completed_flow_debt \
    sed '/phase=printer-job-completed /s/flow_inflight:0,flow_resend:0/flow_inflight:1,flow_resend:16/'

reject_edited_summary "$VERIFY" verify_rejects_completed_without_z_travel \
    '/phase=complete-job-position /s/delta_z=96.000/delta_z=0.000/' --native --complete-job

reject_edited_summary "$VERIFY" verify_rejects_service_restart_active_stuck \
    '/phase=printer-service-restarted /s/native_active:false/native_active:true/' --full

reject_edited_summary "$COMPARE" compare_rejects_missing_local_job '/phase=local-job-start /d'

reject_native_summary verify_rejects_local_job_missing_stop \
    sed '/phase=local-job-accepted /s/native_stop_allowed=true/native_stop_allowed=false/'

reject_missing_phase verify_rejects_missing_complete_running_status status-complete-job-running

reject_missing_phase verify_rejects_missing_complete_fixture_check complete-job-fixture-check

reject_edited_summary "$COMPARE" compare_rejects_wrong_one_status \
    '/phase=status-preheat-abort-active /s/status=printing/status=idle/; /phase=status-preheat-abort-active /s/status:printing/status:idle/'

reject_missing_phase verify_rejects_missing_active_abort_status status-active-abort-printing

reject_native_summary verify_rejects_active_abort_missing_stop \
    sed '/phase=printer-active-abort-printing /s/native_stop_allowed:true/native_stop_allowed:false/'

reject_missing_phase verify_rejects_missing_active_abort_requested_status status-active-abort-requested

reject_missing_phase verify_rejects_missing_job_abort_requested_status status-job-abort-requested

reject_missing_phase verify_rejects_missing_cura_job_abort_requested_status status-cura-job-abort-requested

reject_native_summary verify_rejects_cura_job_abort_requested_stop_enabled \
    sed '/phase=printer-cura-job-abort-requested /s/native_stop_allowed:false/native_stop_allowed:true/'

reject_native_summary verify_rejects_active_abort_draining_idle \
    sed '/phase=status-active-abort-draining /s/status=aborting/status=idle/; /phase=status-active-abort-draining /s/body=aborting/body=idle/'

reject_native_summary verify_rejects_cura_job_abort_draining_idle_still_active \
    sed '/phase=status-cura-job-abort-draining /s/status=aborting/status=idle/; /phase=status-cura-job-abort-draining /s/body=aborting/body=idle/'

reject_native_summary verify_rejects_preheat_abort_draining_stop_enabled \
    sed '/phase=printer-preheat-abort-draining /s/native_stop_allowed:false/native_stop_allowed:true/'

reject_native_summary verify_rejects_active_aborted_stop_stuck \
    sed '/phase=printer-active-aborted /s/native_stop_allowed:false/native_stop_allowed:true/'

reject_native_summary verify_rejects_non_native_only_route \
    sed 's/native_only_route:true/native_only_route:false/g'

reject_edited_summary "$VERIFY" verify_rejects_missing_client_proof '/phase=client-cura-printers /d' --client-proof

reject_native_summary verify_rejects_boot_sync_json_status \
    sed '/phase=boot-sync-ready /s/status=idle/status={status:idle,native_only_route:true}/'

reject_edited_summary "$COMPARE" compare_rejects_native_firmware_fallback \
    '/phase=firmware-proof /s/firmware=Apr_30_2020/firmware=none/'

reject_edited_summary "$VERIFY" verify_rejects_zero_nozzle_temp \
    '/phase=firmware-proof /s/nozzle_current=32.8/nozzle_current=0.0/' --firmware-proof

reject_native_summary verify_rejects_returned_stock_driver \
    awk '
        { print }
        /snapshot=service-restarted/ {
            print "2026-06-08T00:00:38Z sample=service-restarted pid=333 vmsize_kb=33000 vmrss_kb=12100 command=\"/usr/bin/python3 /home/cygnus/marlindriver/print_service.py\""
        }
    '

grep -v 'print_service.py' "$STOCK_SUMMARY" > "$TMP_DIR/stock-missing-python.summary"
expect_failure compare_rejects_missing_stock_python_baseline \
    sh "$COMPARE" \
    "$TMP_DIR/stock-missing-python.summary" "$NATIVE_SUMMARY"

reject_stock_summary() {
    case_name=$1
    shift
    altered="$TMP_DIR/$case_name.summary"
    "$@" "$STOCK_SUMMARY" > "$altered"
    expect_failure "verify_rejects_$case_name" sh "$VERIFY" --stock --resources "$altered"
    expect_failure "compare_rejects_$case_name" sh "$COMPARE" "$altered" "$NATIVE_SUMMARY"
}

reject_stock_summary stock_native_also_running \
    sed '/phase=stock-driver-process /s/deneb_printsvc=0 print_service_py=1/deneb_printsvc=1 print_service_py=1/'
reject_stock_summary stock_native_process_sample awk '
    { print }
    /sample=initial pid=112/ {
        print "2026-06-08T00:00:00Z sample=initial pid=222 vmsize_kb=9000 vmrss_kb=3000 command=\"/usr/bin/deneb-printsvc\""
    }
'

reject_native_summary verify_rejects_missing_native_driver_rss \
    grep -v 'command="/usr/bin/deneb-printsvc"'

reject_native_summary verify_rejects_zero_throughput \
    sed 's/bytes_per_second=500/bytes_per_second=0/g'

reject_edited_summary "$COMPARE" compare_strict_rejects_lower_throughput \
    's/bytes_per_second=500/bytes_per_second=400/g' --require-reduction

fixture_failure() {
    cat "$1" >&2
    echo "FAIL: $1: $2" >&2
    exit 1
}

require_commands() {
    gcode=$1
    shift
    for line do
        grep -Fqx "$line" "$gcode" || fixture_failure "$gcode" "missing command $line"
    done
}

forbid_commands() {
    if grep -Eq "$2" "$1"; then
        fixture_failure "$1" "$3"
    else
        [ "$?" -eq 1 ] || fixture_failure "$1" "cannot check $2"
    fi
}

require_count() {
    count=$(grep -c "$2" "$1") || fixture_failure "$1" "cannot find $2"
    [ "$count" = "$3" ] || fixture_failure "$1" "expected $3 matches for $2, found $count"
}

run_smoke() {
    output=$1
    shift
    sh "$SMOKE" "$@" --summary "$TMP_DIR/$output.summary" --log "$TMP_DIR/$output.log"
}

require_summary() {
    summary_file="$TMP_DIR/$1.summary"
    grep -Eq "$2" "$summary_file" || fixture_failure "$summary_file" "missing evidence matching $2"
}

# A refusal must record the reason, even when the command already failed.
reject_smoke() {
    rejection=$1
    evidence=$2
    reason=$3
    expected=$4
    shift 4
    rc=0
    run_smoke "$evidence" "$@" > "$TMP_DIR/$rejection.out" 2>&1 || rc=$?
    [ "$rc" = "$expected" ] || fixture_failure "$TMP_DIR/$rejection.out" "expected exit $expected, got $rc"
    echo "PASS: expected failure: $rejection"
    require_summary "$evidence" "$reason"
}

reject_smoke smoke_requires_physical_ack physical-gate \
    'phase=physical-safety-gate .*rc=2 .*reason=missing_physical_ok' 2 --heat
reject_smoke smoke_rejects_physical_bundle physical-bundle-gate \
    'phase=physical-bundle-safety-gate .*rc=2 .*reason=missing_physical_bundle_ok .*count=2' 2 \
    --physical-ok --heat --motion

# If the fixture guard is lost, fall through only to the offline parser test.
for kind in complete active representative preheat-abort; do
    cycles=' cycles=[0-9]+'
    [ "$kind" != preheat-abort ] || cycles=''
    reject_smoke "reject_empty_$kind" "empty-$kind" \
        "phase=make-$kind-fixture path=${cycles} rc=1$" 1 "--make-$kind-fixture" '' --summary-parser-selftest
done

complete="$TMP_DIR/z-complete.gcode"
run_smoke z-complete --make-complete-fixture "$complete" 24
require_count "$complete" '^G1 Z' 24
forbid_commands "$complete" '^G1 Z0\.20' "completion fixture moves toward Z max after homing"
require_count "$complete" '^G1 Z-0\.20 F30$' 24
require_commands "$complete" 'G28 Z' 'G280 S1' G91 G90
forbid_commands "$complete" '^(G4|M400|M104|M109|M140|M190|M105)([[:space:]]|$)' \
    "completion fixture contains dwell, sync, heat or polling commands"
require_summary z-complete 'phase=make-complete-fixture .*rc=0 .*command=G1_Z'
echo "PASS: generated bounded Z completion fixture"

active="$TMP_DIR/z-active.gcode"
no_home_or_heat='^(G28|G4|M400|M104|M109|M140|M190|M105)([[:space:]]|$)'
run_smoke z-active --make-active-fixture "$active" 36
require_count "$active" '^G1 Z' 36
forbid_commands "$active" "$no_home_or_heat" "active fixture contains home, dwell, sync, heat or polling commands"
forbid_commands "$active" '^G1 [XYE]' "active fixture moves X/Y/E axes"
require_commands "$active" 'G1 Z185.0 F300' 'G1 Z181.5 F15' G90 'G280 S1'
forbid_commands "$active" '^G91$' "active fixture must keep XYZ in absolute mode"
require_summary z-active 'phase=make-active-fixture .*rc=0 .*command=G1_Z'
echo "PASS: generated bounded Z active fixture"

expect_failure smoke_rejects_oversized_active_fixture \
    run_smoke z-active-too-large --make-active-fixture "$TMP_DIR/z-active-too-large.gcode" 481

representative="$TMP_DIR/representative-xyz.gcode"
run_smoke representative-xyz --make-representative-fixture "$representative" 12
require_count "$representative" '^G1 X' 12
require_commands "$representative" '; DENEB_REPRESENTATIVE_XYZ_FIXTURE=1' 'G280 S1' G90
forbid_commands "$representative" "$no_home_or_heat" \
    "representative fixture contains home, dwell, sync, heat or polling commands"
forbid_commands "$representative" '[[:space:]]E-?[0-9]' "representative fixture extrudes material"
require_commands "$representative" 'G1 X30.0 Y30.0 Z185.0 F1800' 'G1 X150.0 Y150.0 Z184.6 F1800'
require_summary representative-xyz 'phase=make-representative-fixture .*rc=0 .*command=G1_XYZ'
echo "PASS: generated bounded representative XYZ fixture"

# Check each destination in generated absolute-mode fixtures. Account for
# the normal completion lift in addition to the 0..190 mm test envelope.
check_fixture_axes() {
    awk '
        $1 == "G90" { absolute = 1 }
        $1 == "G91" { exit 1 }
        $1 == "G0" || $1 == "G1" {
            if (!absolute) exit 1
            for (i = 2; i <= NF; i++) {
                if ($i !~ /^[XYZ]/) continue
                if ($i !~ /^[XYZ][0-9]+([.][0-9]+)?$/) exit 1
                v = substr($i, 2) + 0
                if (v > 190 || ($i ~ /^Z/ && v + 3 > 190)) exit 1
            }
        }
    ' "$1"
}
check_fixture_axes "$active"
check_fixture_axes "$representative"
for axis in Z205.0 Z206.8 Z187.1 X190.1 Y-1; do
    printf 'G90\nG1 %s F30\n' "$axis" >"$TMP_DIR/bad-axis.gcode"
    expect_failure "fixture_axis_$axis" check_fixture_axes "$TMP_DIR/bad-axis.gcode"
done

# Run only the state check with synthetic API replies and no printer.
(
    sed -n '/^run_pause_resume() {$/,/^}$/p' "$SMOKE" >"$TMP_DIR/pause-check.sh"
    # shellcheck disable=SC1091
    . "$TMP_DIR/pause-check.sh"
    sleep() { :; }
    snapshot() { :; }
    api_step() { printf '%s\n' "$1" >>"$TMP_DIR/actions"; }
    status_step() {
        status_value=printing
        if [ "$1" = job-before-resume ]; then
            status_value="$observed"
            [ "$observed" != failed ]
        fi
    }
    for observed in pausing idle error failed; do
        : >"$TMP_DIR/actions"
        expect_failure "pause_status_$observed" run_pause_resume
        [ "$(cat "$TMP_DIR/actions")" = job-pause ]
    done
    observed=paused
    : >"$TMP_DIR/actions"
    run_pause_resume
    [ "$status_value" = printing ]
    [ "$(cat "$TMP_DIR/actions")" = "$(printf 'job-pause\njob-resume\n')" ]
)
echo "PASS: smoke requires confirmed Pause before Resume"

expect_failure smoke_rejects_oversized_representative_fixture \
    run_smoke representative-too-large --make-representative-fixture "$TMP_DIR/representative-too-large.gcode" 121

reject_smoke smoke_rejects_representative_without_all_axis_home representative-home-gate \
    'phase=representative-fixture-safety-gate .*reason=requires_all_axis_home' 2 \
    --physical-ok --job "$representative"
touch "$active"
reject_smoke smoke_rejects_pause_resume_without_all_axis_home pause-resume-z-home-only \
    'phase=pause-resume-safety-gate .*reason=requires_all_axis_home' 2 \
    --physical-ok --job "$active" --pause-resume

preheat="$TMP_DIR/preheat-abort.gcode"
run_smoke preheat-abort-fixture --make-preheat-abort-fixture "$preheat"
require_commands "$preheat" 'M140 S35' 'G280 S1' 'M109 S55' 'M104 S0' 'M140 S0'
forbid_commands "$preheat" '^G1 [XYE]' "preheat-abort fixture moves X/Y/E axes"
forbid_commands "$preheat" '^(G4|M400|M190|M105)([[:space:]]|$)' \
    "preheat-abort fixture contains dwell, sync or polling commands"
require_summary preheat-abort-fixture 'phase=make-preheat-abort-fixture .*rc=0 .*command=M109_low_target'
echo "PASS: generated low-temperature preheat-abort fixture"

cat > "$TMP_DIR/dwell-only.gcode" <<'EOF'
; Bad completion fixture: this can sit in firmware dwell/sync behavior.
G4 P1000
M400
EOF
reject_smoke smoke_rejects_dwell_only_completion_fixture dwell-only \
    'phase=complete-job-fixture-check .*rc=1 .*reason=dwell_only' 1 \
    --physical-ok --complete-job "$TMP_DIR/dwell-only.gcode"

echo "PASS: dwell-only completion fixture writes actionable summary"

echo "deneb-printsvc smoke verifier selftest passed"
