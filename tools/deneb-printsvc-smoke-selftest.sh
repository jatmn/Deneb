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
reject_summary() {
    source_summary=$1
    fault=$2
    shift 2
    invalid_summary="$TMP_DIR/$fault.summary"
    "$@" "$source_summary" > "$invalid_summary"
    if [ "$source_summary" = "$NATIVE_SUMMARY" ]; then
        expect_failure "verify_rejects_$fault" sh "$VERIFY" --full "$invalid_summary"
        set -- "$STOCK_SUMMARY" "$invalid_summary"
    else
        expect_failure "verify_rejects_$fault" sh "$VERIFY" --stock --resources "$invalid_summary"
        set -- "$invalid_summary" "$NATIVE_SUMMARY"
    fi
    expect_failure "compare_rejects_$fault" sh "$COMPARE" "$@"
}

reject_missing_phase() {
    reject_summary "$NATIVE_SUMMARY" "${1#verify_rejects_}" grep -v "phase=$2 "
}

# reject_phase CHECK FAULT PHASE EDIT [VERIFIER_FLAGS...]
# Keep the trailing space in the address so a shorter phase cannot match
# another snapshot. A single check keeps its own summary and output files.
reject_phase() {
    check=$1
    fault=$2
    edit="/phase=$3 /$4"
    shift 4
    case "$check" in
        both) reject_summary "$NATIVE_SUMMARY" "$fault" sed "$edit"; return ;;
        verify) set -- "$VERIFY" "$@" ;;
        compare) set -- "$COMPARE" "$@" "$STOCK_SUMMARY" ;;
        *) echo "Unknown summary check: $check" >&2; exit 1 ;;
    esac
    case_name="${check}_rejects_$fault"
    invalid_summary="$TMP_DIR/$case_name.summary"
    sed "$edit" "$NATIVE_SUMMARY" > "$invalid_summary"
    expect_failure "$case_name" sh "$@" "$invalid_summary"
}

mkdir -m 700 "$TMP_DIR"
trap 'rm -rf "$TMP_DIR"' EXIT HUP INT TERM

# The dwell rejection still takes an initial API snapshot. Keep every
# request offline, including those made by an expected failure.
clients="$TMP_DIR/bin"
mkdir "$clients"
export PATH="$clients:$PATH"
for client in curl wget; do
    cat > "$clients/$client" <<'EOF_CLIENT'
#!/bin/sh
# Curl defaults to GET. Require the failure and diagnostic flags even
# when there is no explicit method, and allow exactly one URL.
request=unexpected
fail=no
silent=no
show_error=no
while [ "$#" -gt 1 ]; do
    case "$1" in
        -fsS) fail=yes; silent=yes; show_error=yes ;;
        -f) fail=yes ;;
        -s) silent=yes ;;
        -S) show_error=yes ;;
        -XGET|--request=GET) ;;
        -X|--request) [ "$2" = GET ] || break; shift ;;
        *) break ;;
    esac
    shift
done
# A URL containing newlines could impersonate several reads in the log.
if [ "${0##*/}" = curl ] && [ "$fail:$silent:$show_error" = yes:yes:yes ] &&
   [ "$#" = 1 ] && [ "${1#-}" = "$1" ] && [ "${1%%[[:cntrl:]]*}" = "$1" ]; then
    request="GET $1"
fi
printf '%s\n' "$request" >> "${0%/*}/requests"
exit 22
EOF_CLIENT
    chmod 700 "$clients/$client"
    if [ "$(sh -c 'command -v "$1"' sh "$client")" != "$clients/$client" ]; then
        echo "FAIL: cannot isolate $client" >&2
        exit 1
    fi
done

event() {
    printf '2026-06-08T00:%sZ %s\n' "$1" "$2"
}

# resource_sample TIME PHASE USED_KB UPTIME JIFFIES LOAD
resource_sample() {
    for field in "mem_total_kb=250000 mem_used_kb=$3" "uptime_seconds=$4" "cpu_total_jiffies=$5" "load1=$6"; do
        event "$1" "sample=$2 $field"
    done
}

{
    event 00:00 'start api=http://127.0.0.1/api/v1 cluster_api=http://127.0.0.1 stock=1 native=0 heat=0 motion=0 macro=0 local_job=0 job=0 cura_job=0 preheat_abort=0 active_abort=0 active_abort_delay=60 complete_job=1 pause_resume=0 restart=0 boot_sync=1'
    resource_sample 00:00 initial 120000 100 1000 0.20
    event 00:00 'phase=printsvc-self-test rc=0'
    event 00:00 'phase=stock-driver-process kind=process deneb_printsvc=0 print_service_py=1 rc=0'
    event 00:00 'snapshot=initial'
    event 00:00 'phase=status-initial kind=api method=GET path=/printer/status rc=0 status=idle body=idle'
    event 00:00 'phase=printer-initial kind=api method=GET path=/printer rc=0 body={status:idle}'
    event 00:00 'sample=initial pid=111 vmsize_kb=33000 vmrss_kb=12000 command="/usr/bin/python3 /home/cygnus/marlindriver/print_service.py"'
    event 00:00 'sample=initial pid=112 vmsize_kb=42000 vmrss_kb=30000 command="/usr/bin/python3 /home/cygnus/coordinator.py"'
    event 00:10 'phase=boot-sync-ready elapsed_seconds=10 uptime_delta_seconds=10 route_body=_print_backend:native_native_only_route:true status=idle status_body=idle rc=0'
    event 00:11 'snapshot=firmware-proof'
    event 00:11 'phase=firmware-proof kind=api root_rc=0 bed_rc=0 nozzle_rc=0 airmanager_rc=0 rc=0 firmware=Apr_30_2020 machine_type=E2 pcb_id=4 pcb_id_valid=true bed_current=29.5 bed_target=0.0 nozzle_current=31.2 nozzle_target=0.0 topcap_present=true topcap_current=30.1 status=idle'
    event 01:00 'phase=job-throughput path=/home/3D/stock.gcode bytes=10000 elapsed_seconds=20 bytes_per_second=500 rc=0'
    event 01:00 'phase=complete-job-position running_z=207.0 final_z=111.0 delta_z=96.000 rc=0'
    resource_sample 02:00 final 122000 220 1500 0.30
    event 02:00 'sample=final pid=111 vmsize_kb=33000 vmrss_kb=12100 command="/usr/bin/python3 /home/cygnus/marlindriver/print_service.py"'
    event 02:00 'sample=final pid=112 vmsize_kb=42000 vmrss_kb=30000 command="/usr/bin/python3 /home/cygnus/coordinator.py"'
    event 02:00 'snapshot=final'
} > "$STOCK_SUMMARY"

# Each native snapshot records both API views. Keep the active and Stop
# flags explicit: manual heating and a draining abort disagree on both.

snapshot() {
    event "$1" "snapshot=$2"
    if [ "${6-}" = route ]; then
        event "$1" "phase=route-$2 kind=api method=GET path=/api/v1/deneb/print_backend rc=0 body=_print_backend:native_native_only_route:true"
    fi
    event "$1" "phase=status-$2 kind=api method=GET path=/printer/status rc=0 status=$3 body=$3"
    event "$1" "phase=printer-$2 kind=api method=GET path=/printer rc=0 body={status:$3,native_active:$4,native_stop_allowed:$5}"
}

start_job() {
    event "$1" "phase=$2-start kind=$3 path=/tmp/$4.gcode rc=0"
    snapshot "$1" "$2-$5" printing true true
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
    resource_sample 00:00 initial 100000 100 1000 0.10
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
    start_job 00:08 job multipart job running
    event 00:09 'phase=job-pause kind=api rc=0'
    snapshot 00:09 job-paused paused true true
    event 00:10 'phase=job-resume kind=api rc=0'
    snapshot 00:10 job-resumed printing true true
    abort_sequence 00:11 job
    event 00:12 'phase=cura-job-safety kind=physical axes=job_defined required_home=z_home travel=cura_uploaded_gcode_until_abort stop_conditions=endstop_temperature_or_unexpected_motion rc=0'
    start_job 00:12 cura-job cluster-multipart cura running
    abort_sequence 00:13 cura-job 'kind=cluster-api method=DELETE path=/print_jobs/current rc=0'
    event 00:14 'phase=preheat-abort-safety kind=physical axes=job_defined required_home=z_home travel=preheat_until_abort stop_conditions=temperature_sensor_fault_or_unexpected_motion rc=0'
    start_job 00:14 preheat-abort multipart preheat active
    abort_sequence 00:15 preheat
    event 00:16 'phase=active-abort-safety kind=physical axes=job_defined required_home=z_home travel=user_supplied_gcode_until_active_abort stop_conditions=endstop_temperature_or_unexpected_motion rc=0'
    start_job 00:16 active-abort multipart active printing
    abort_sequence 00:17 active
    event 00:18 'phase=complete-job-fixture-check path=/tmp/complete.gcode rc=0 reason=progress_command'
    event 00:18 'phase=complete-job-safety kind=physical axes=Z required_home=z_home travel=bounded_relative_Z_negative_max_96mm stop_conditions=z_endstop_or_unexpected_direction rc=0'
    start_job 00:18 complete-job multipart complete running
    event 00:38 'phase=job-completion-wait elapsed=20 rc=0'
    event 00:38 'phase=job-throughput path=/tmp/complete.gcode bytes=9000 elapsed_seconds=18 bytes_per_second=500 rc=0'
    event 00:38 snapshot=job-completed
    event 00:38 'phase=status-job-completed kind=api method=GET path=/printer/status rc=0 status=idle body=idle'
    event 00:38 'phase=printer-job-completed-flow-wait elapsed=0 status=idle native_active=false native_stop_allowed=false flow_inflight=0 flow_resend=0 rc=0'
    event 00:38 'phase=printer-job-completed kind=api method=GET path=/printer rc=0 body={status:idle,native_active:false,native_stop_allowed:false,flow_inflight:0,flow_resend:0}'
    event 00:38 'phase=complete-job-position running_z=207.0 final_z=111.0 delta_z=96.000 rc=0'
    event 00:39 'phase=service-restart kind=service-restart rc=0'
    snapshot 00:39 service-restarted idle false false route
    resource_sample 01:00 final 101000 160 1300 0.15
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

reject_summary "$NATIVE_SUMMARY" missing_active_stop \
    sed 's/native_stop_allowed:true/native_stop_allowed:false/g'

# The native source audit checks this safety-plan rejection by name.
reject_missing_phase verify_rejects_missing_physical_safety active-abort-safety

reject_summary "$NATIVE_SUMMARY" missing_initial_idle \
    sed '/phase=status-initial /s/status=idle/status=printing/; /phase=status-initial /s/status:idle/status:printing/; /phase=printer-initial /s/native_active:false/native_active:true/; /phase=printer-initial /s/native_stop_allowed:false/native_stop_allowed:true/'

hide_stop='s/native_stop_allowed:true/native_stop_allowed:false/'
show_stop='s/native_stop_allowed:false/native_stop_allowed:true/'
reject_phase verify manual_heat_printing status-heating 's/status=heating/status=printing/' --native --heat
reject_phase compare manual_heat_active printer-heating 's/native_active:false/native_active:true/'
reject_phase compare missing_one_active_stop printer-cura-job-running "$hide_stop"
reject_phase verify pause_resume_without_all_axis_home job-safety \
    's/axes=XYZ required_home=home/axes=job_defined required_home=z_home/' --native --job --pause-resume

reject_phase compare missing_one_inactive_stop printer-job-completed "$show_stop"
reject_phase both completed_flow_debt printer-job-completed 's/flow_inflight:0,flow_resend:0/flow_inflight:1,flow_resend:16/'
reject_phase verify completed_without_z_travel complete-job-position 's/delta_z=96.000/delta_z=0.000/' --native --complete-job
reject_phase verify service_restart_active_stuck printer-service-restarted 's/native_active:false/native_active:true/' --full
reject_phase compare missing_local_job local-job-start 'd'
reject_phase both local_job_missing_stop local-job-accepted 's/native_stop_allowed=true/native_stop_allowed=false/'
reject_missing_phase verify_rejects_missing_complete_running_status status-complete-job-running
reject_missing_phase verify_rejects_missing_complete_fixture_check complete-job-fixture-check

reject_phase compare wrong_one_status status-preheat-abort-active \
    's/status=printing/status=idle/; /phase=status-preheat-abort-active /s/status:printing/status:idle/'
reject_missing_phase verify_rejects_missing_active_abort_status status-active-abort-printing
reject_phase both active_abort_missing_stop printer-active-abort-printing "$hide_stop"
reject_missing_phase verify_rejects_missing_active_abort_requested_status status-active-abort-requested
reject_missing_phase verify_rejects_missing_job_abort_requested_status status-job-abort-requested
reject_missing_phase verify_rejects_missing_cura_job_abort_requested_status status-cura-job-abort-requested

reject_phase both cura_job_abort_requested_stop_enabled printer-cura-job-abort-requested "$show_stop"
reject_phase both active_abort_draining_idle status-active-abort-draining \
    's/status=aborting/status=idle/; /phase=status-active-abort-draining /s/body=aborting/body=idle/'
reject_phase both cura_job_abort_draining_idle_still_active status-cura-job-abort-draining \
    's/status=aborting/status=idle/; /phase=status-cura-job-abort-draining /s/body=aborting/body=idle/'
reject_phase both preheat_abort_draining_stop_enabled printer-preheat-abort-draining "$show_stop"
reject_phase both active_aborted_stop_stuck printer-active-aborted "$show_stop"

reject_summary "$NATIVE_SUMMARY" non_native_only_route \
    sed 's/native_only_route:true/native_only_route:false/g'

reject_phase verify missing_client_proof client-cura-printers 'd' --client-proof
reject_phase both boot_sync_json_status boot-sync-ready 's/status=idle/status={status:idle,native_only_route:true}/'
# Successful subrequests cannot replace the overall firmware-proof result.
reject_phase both missing_firmware_result firmware-proof 's/ rc=0 / /'
reject_phase compare native_firmware_fallback firmware-proof 's/firmware=Apr_30_2020/firmware=none/'
reject_phase verify zero_nozzle_temp firmware-proof 's/nozzle_current=32.8/nozzle_current=0.0/' --firmware-proof

# Insert a synthetic driver in the opposite service's evidence, immediately
# after the selected snapshot or process.
extra_driver() {
    awk -v marker="$1" -v record="$2" '
        { print }
        $0 ~ marker { print record }
    ' "$3"
}
reject_summary "$NATIVE_SUMMARY" returned_stock_driver extra_driver snapshot=service-restarted \
    "$(event 00:38 'sample=service-restarted pid=333 vmsize_kb=33000 vmrss_kb=12100 command="/usr/bin/python3 /home/cygnus/marlindriver/print_service.py"')"

grep -v 'print_service.py' "$STOCK_SUMMARY" > "$TMP_DIR/stock-missing-python.summary"
expect_failure compare_rejects_missing_stock_python_baseline \
    sh "$COMPARE" \
    "$TMP_DIR/stock-missing-python.summary" "$NATIVE_SUMMARY"

reject_summary "$STOCK_SUMMARY" stock_native_also_running \
    sed '/phase=stock-driver-process /s/deneb_printsvc=0 print_service_py=1/deneb_printsvc=1 print_service_py=1/'
reject_summary "$STOCK_SUMMARY" stock_native_process_sample extra_driver 'sample=initial pid=112' \
    "$(event 00:00 'sample=initial pid=222 vmsize_kb=9000 vmrss_kb=3000 command="/usr/bin/deneb-printsvc"')"

reject_summary "$NATIVE_SUMMARY" missing_native_driver_rss \
    grep -v 'command="/usr/bin/deneb-printsvc"'

reject_summary "$NATIVE_SUMMARY" zero_throughput \
    sed 's/bytes_per_second=500/bytes_per_second=0/g'

slower="$TMP_DIR/compare_strict_rejects_lower_throughput.summary"
sed 's/bytes_per_second=500/bytes_per_second=400/g' "$NATIVE_SUMMARY" > "$slower"
expect_failure compare_strict_rejects_lower_throughput sh "$COMPARE" --require-reduction "$STOCK_SUMMARY" "$slower"

# A valid process in the same sample must not hide a partial reading.
for rss in '' vmrss_kb=0; do
    reject_summary "$NATIVE_SUMMARY" "partial_driver_${rss:-missing}" extra_driver 'sample=initial pid=222' \
        "$(event 00:00 "sample=initial pid=333 vmsize_kb=9000 $rss command=\"/usr/bin/deneb-printsvc\"")"
done
reject_summary "$STOCK_SUMMARY" invalid_pcb_flag sed 's/pcb_id=4 pcb_id_valid=true/pcb_id=5 pcb_id_valid=tru/'

reject_summary "$STOCK_SUMMARY" duplicate_pcb_flag sed '/ phase=firmware-proof /s/^/pcb_id_valid=false /'
reject_summary "$STOCK_SUMMARY" conflicting_pcb sed '/ phase=firmware-proof /{p;s/pcb_id=4/pcb_id=5/;}'
reject_summary "$STOCK_SUMMARY" duplicate_rss sed 's/vmrss_kb=12000/vmrss_kb=6000 vmrss_kb=6000/'
reject_summary "$NATIVE_SUMMARY" trailing_rss sed '/vmrss_kb=3000 /s/$/ vmrss_kb=30000/'
expect_failure compare_unreadable_evidence sh "$COMPARE" "$STOCK_SUMMARY" "$NATIVE_SUMMARY" "$TMP_DIR"

# A second run supplies workflow evidence only. Its measurements must not
# inflate the primary numbers. Process arguments are not firmware records.
part="$TMP_DIR/extra.summary"
sed 's/vmrss_kb=3000 /vmrss_kb=65000 /;s|deneb-api"|deneb-api --label phase=firmware-proof test"|' \
    "$NATIVE_SUMMARY" > "$part"
sh "$VERIFY" --native "$part"
sh "$COMPARE" --require-reduction "$STOCK_SUMMARY" "$NATIVE_SUMMARY" "$part"

reject_supplement() {
    sed "$2" "$NATIVE_SUMMARY" > "$part"
    expect_failure "verify_extra_$1" sh "$VERIFY" --native "$part"
    expect_failure "compare_extra_$1" sh "$COMPARE" --require-reduction "$STOCK_SUMMARY" "$NATIVE_SUMMARY" "$part"
}
reject_supplement invalid_flag 's/pcb_id_valid=true/pcb_id_valid=tru/'
reject_supplement zero_rss 's/vmrss_kb=3000 /vmrss_kb=0 /'
reject_supplement conflicting_pcb '/ phase=firmware-proof /{p;s/pcb_id=4/pcb_id=5/;}'
reject_supplement truncated '/ phase=firmware-proof /{p;s/phase=firmware-proof .*/phase=firmware-proof/;}'
reject_supplement missing_status '/ phase=firmware-proof /{p;s/ status=.*//;}'
reject_supplement partial_reading '/ phase=firmware-proof /{p;s/nozzle_current=32.8.*/nozzle_current=32./;}'
sed 's/pcb_id=4 /pcb_id=5 /' "$NATIVE_SUMMARY" > "$part"
expect_failure conflicting_board sh "$COMPARE" --require-reduction "$STOCK_SUMMARY" "$NATIVE_SUMMARY" "$part"

# A malformed driver sample must not be counted as zero and pass the reduction gate.
bad_rss="$TMP_DIR/bad-driver-rss.summary"
sed 's/vmrss_kb=3000 /vmrss_kb=bad /' "$NATIVE_SUMMARY" >"$bad_rss"
expect_failure compare_rejects_bad_driver_rss sh "$COMPARE" --require-reduction "$STOCK_SUMMARY" "$bad_rss"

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

# Check proof and pause results with synthetic API replies and no printer.
(
    sed -n -e '/^delayed_snapshot() {$/,/^}$/p' \
        -e '/^route_step() {$/,/^}$/p' -e '/^printer_root_step() {$/,/^}$/p' \
        -e '/^api_get_step() {$/,/^}$/p' -e '/^client_proof() {$/,/^}$/p' \
        -e '/^run_pause_resume() {$/,/^}$/p' "$SMOKE" >"$TMP_DIR/pause-check.sh"
    # shellcheck disable=SC1091
    . "$TMP_DIR/pause-check.sh"
    # A successful Digital Factory check used to hide a failed system read.
    export API_BASE=local CLUSTER_API_BASE=cluster
    say() { :; }
    summary() { printf '%s\n' "$1" >>"$TMP_DIR/client.summary"; }
    digital_factory_status_step() { rc=0; }
    http_get_capture_base() { [ "$2" != "$missing" ] || return 8; }
    read_response() { :; }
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
    missing=/system
    expect_failure client_proof_retains_failed_system_read client_proof
    require_summary client '^phase=client-um-system kind=client-get method=GET path=/system rc=8 '
    require_summary client '^phase=client-proof-complete rc=1$'
    : >"$TMP_DIR/client.summary"
    missing=/print_job
    client_proof
    require_summary client '^optional_phase=client-um-print-job kind=client-get method=GET path=/print_job optional_rc=8 '
    require_summary client '^phase=client-proof-complete rc=0$'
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

# Parser mode stops before live checks even if a refusal regresses.
for action in job cura-job preheat-abort active-abort complete-job; do
    reject_smoke "smoke_rejects_representative_without_all_axis_home_$action" "representative-home-$action" \
        'phase=representative-fixture-safety-gate .*reason=requires_all_axis_home' 2 \
        --summary-parser-selftest --physical-ok "--$action" "$representative"
done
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
[ ! -e "$clients/requests" ] || fixture_failure "$clients/requests" "unexpected HTTP before dwell check"
: > "$clients/requests"
reject_smoke smoke_rejects_dwell_only_completion_fixture dwell-only \
    'phase=complete-job-fixture-check .*rc=1 .*reason=dwell_only' 1 \
    --physical-ok --complete-job "$TMP_DIR/dwell-only.gcode"

api="${DENEB_API_BASE:-http://127.0.0.1/api/v1}"
expected=$(printf 'GET %s\n' "$api/deneb/print_backend" "$api/printer/status" "$api/printer")
[ "$(cat "$clients/requests")" = "$expected" ] ||
    fixture_failure "$clients/requests" "expected only the three initial dwell reads"
echo "PASS: dwell-only completion fixture writes actionable summary"

echo "deneb-printsvc smoke verifier selftest passed"
