#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# Verify compact evidence produced by deneb-printsvc-smoke. This intentionally
# stays shell/awk-only so it can run on the target without Python.

set -u

SUMMARY="${DENEB_PRINTSVC_SMOKE_SUMMARY:-/tmp/deneb-printsvc-smoke.summary}"
# Store only recognized flags. Spaces delimit complete option names.
requirements=
requires() {
    case " $requirements " in
        *" $1 "*) return 0 ;;
        *) return 1 ;;
    esac
}

usage() {
    cat <<'EOF'
Usage: deneb-printsvc-smoke-verify [options] [summary-file]

Checks a deneb-printsvc-smoke summary for required evidence.

Options:
  --native      Require native route enable evidence
  --stock       Require stock print_service.py process evidence
  --idle        Require initial idle status and inactive stop state
  --heat        Require heat/cool evidence
  --motion      Require Z-home motion evidence
  --macro       Require macro-backed manual action evidence
  --local-job   Require native USB/local JOB acceptance evidence
  --job         Require multipart job start and abort/stop evidence
  --cura-job    Require Cura cluster API job start and abort evidence
  --preheat-abort
               Require quick abort evidence during preparation/preheat
  --active-abort
               Require abort evidence after active printing has started
  --pause-resume
               Require pause and resume evidence during --job
  --complete-job
               Require a job run to leave the active-job API without abort
  --restart     Require native print-service restart recovery evidence
  --resources   Require resource evidence: uptime, memory, CPU, load samples,
               process RSS, and native driver RSS when --native is required
  --boot-sync   Require bounded boot/backend readiness evidence
  --client-proof
               Require observe-only local client API/bridge evidence
  --firmware-proof
               Require observe-only firmware/version and ambient telemetry evidence
  --full        Require native, heat, motion, and job evidence
  -h, --help    Show this help

The verifier returns nonzero if required evidence is missing or if any recorded
API phase has a nonzero rc value.
EOF
}

for arg do
    case "$arg" in
        --native|--stock|--idle|--heat|--motion|--macro|--local-job|--job|--cura-job|\
        --preheat-abort|--active-abort|--pause-resume|--complete-job|--restart|\
        --resources|--boot-sync|--client-proof|--firmware-proof|--full)
            requires "$arg" || requirements="$requirements $arg"
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        --*)
            echo "unknown option: $arg" >&2
            usage >&2
            exit 2
            ;;
        *) SUMMARY="$arg" ;;
    esac
done

if requires --stock && { requires --native || requires --local-job || requires --restart || requires --full; }; then
    echo "--native and --stock are mutually exclusive" >&2
    exit 2
fi

if [ ! -s "$SUMMARY" ]; then
    echo "summary file missing or empty: $SUMMARY" >&2
    exit 1
fi

# Register the requested checks before reading any records. Keep one bit
# per pattern and report in request order, even for interleaved snapshots.
awk -v options="$requirements" '
function requires(flag) {
    return (full && flag != "--stock") || flag in selected
}
function present(pattern) {
    if (reporting) return pattern in seen
    # Group alternatives inside their shared literal prefix so unrelated
    # records never compile the full expression during a long job.
    pending[pattern] = match(pattern, /^[ a-zA-Z0-9=_-]+/) ? substr(pattern, 1, RLENGTH) : ""
    return 0
}
function report(ok, label) {
    if (!reporting) return
    if (ok) print "PASS: " label
    else {
        fflush()
        print "FAIL: " label > "/dev/stderr"
        failures++
    }
}
function require(pattern, label) {
    report(present(pattern), label)
}
function reject(pattern, label, ok) {
    if (present(pattern)) report(0, label)
    else report(1, ok ? ok : label)
}
function resources(stage) {
    require("sample=" stage " .*mem_total_kb=", stage " memory sample present")
    require("sample=" stage " .*uptime_seconds=", stage " uptime sample present")
    require("sample=" stage " .*cpu_total_jiffies=", stage " CPU sample present")
    require("sample=" stage " .*load1=", stage " load sample present")
}
function command(action, label) {
    require(" phase=" action " .*rc=0", label " passed")
}
function safety(name, axes, label) {
    require(" phase=" name "-safety .*kind=physical .*" axes " .*rc=0", (label ? label : name) " physical safety plan present")
}
function motion(name, axes, action, label) {
    safety(name, axes)
    command(action, label)
    require(" snapshot=" name, name " snapshot present")
    require(" phase=status-" name " .*rc=0 .*status=", name " status query passed")
    require(" phase=printer-" name " .*rc=0 .*body=", name " printer root query passed")
}
function flags(stage, active, stop) {
    return " phase=printer-" stage " .*rc=0 .*body=.*native_active:" active ".*native_stop_allowed:" stop
}
function snapshot(stage, label, state, active, title) {
    require(" snapshot=" stage, label " snapshot present")
    require(" phase=status-" stage " .*rc=0 .*status=" state, label " status is " state)
    require(flags(stage, active, active), (title ? title : label) " native active/stop flags are " active)
}
# A preheat abort may finish immediately. Any job may finish before its
# draining sample. If we saw aborting, insist on the corresponding flags.
function abort_phase(stage, label, policy,    status, aborting, held) {
    require(" snapshot=" stage, label " snapshot present")
    status = " phase=status-" stage " .*rc=0 .*status="
    held = flags(stage, "true", "false")
    if (policy != "allow-idle") {
        require(status "aborting", label " status is aborting")
        require(held, label " native active stays true and stop is disabled")
        return
    }
    aborting = present(status "aborting")
    if (!reporting || aborting)
        require(held, label " abort state keeps native active and stop disabled")
    if (!reporting || !aborting) {
        require(status "idle", label " status is aborting or idle after cleanup")
        require(flags(stage, "false", "false"), label " idle state clears native active/stop flags")
    }
}
function cleanup(stage, label, policy, done) {
    abort_phase(stage "-abort-requested", label " requested", policy)
    abort_phase(stage "-abort-draining", label " draining", "allow-idle")
    snapshot(stage "-aborted", done, "idle", "false")
}
function abort_job(stage, state, policy,    label) {
    label = stage "-abort"
    safety(label, job_axes)
    command(label "-start", stage " abort job start")
    snapshot(label "-" state, label " " state, "printing", "true", label)
    command(stage "-(abort|stop)", stage " abort/stop")
    cleanup(stage, label, policy, stage "-aborted")
}
function upload(stage, label, pause) {
    if (pause)
        require(" phase=job-safety .*kind=physical .*axes=XYZ .*required_home=home .*rc=0", "pause/resume job physical safety plan uses all-axis home")
    else safety(stage, job_axes, label)
    command(stage "-start", label " start")
    snapshot(stage "-running", label "-running", "printing", "true")
    if (pause) {
        command("job-pause", "job pause")
        snapshot("job-paused", "job-paused", "paused", "true")
        command("job-resume", "job resume")
        snapshot("job-resumed", "job-resumed", "printing", "true")
    }
    if (stage == "cura-job") command("cura-job-abort", "Cura job abort")
    else command("job-(abort|stop)", "job abort/stop")
    cleanup(stage, label " abort", "pending", label "-aborted")
}
# Prefer a running snapshot. Idle alone cannot prove fast completion.
function completion(    stage, status, stock, running, idle, immediate, active_flags, idle_flags) {
    stage = "complete-job-running"
    status = " phase=status-" stage " .*rc=0 .*status="
    stock = requires("--stock")
    running = present(status "printing")
    idle = present(status "idle")
    immediate = present(" phase=job-completion-wait .*elapsed=0 .*rc=0")
    active_flags = stock || present(flags(stage, "true", "true"))
    idle_flags = stock || present(flags(stage, "false", "false"))
    if (running && active_flags)
        report(1, stock ? "stock completion job-running status evidence captured" : "completion job-running status/stop evidence captured")
    else if (idle && immediate && idle_flags)
        report(1, (stock ? "stock " : "") "completion finished before delayed running snapshot")
    else
        report(0, "completion runtime evidence is neither active-running nor fast-completed")
}
# A later damaged row cannot borrow fields from an earlier good one.
# Supplemental runs need no proof, but any proof they include must be complete.
function proof_field(pattern, label, invalid) {
    if (!reporting) proof_fields[pattern] = 1
    else if (requires("--firmware-proof") || invalid || incomplete[pattern])
        report(have_proof && !invalid && !incomplete[pattern], label)
}
function check_all() {
    require("(^| )start .*native=", "start record present")
    require(" phase=printsvc-self-test rc=0", "printsvc self-test passed")
    require(" snapshot=initial", "initial snapshot present")
    require(" snapshot=final", "final snapshot present")
    if (requires("--stock")) {
        require(" phase=stock-driver-process .*deneb_printsvc=0 .*print_service_py=1 .*rc=0", "stock driver process owns marlindriver route")
        report(present("sample=initial pid=[0-9]+ .*command=\"?.*print_service[.]py") && !bad_rss["initial"], "initial stock print_service.py RSS sample present")
        report(present("sample=final pid=[0-9]+ .*command=\"?.*print_service[.]py") && !bad_rss["final"], "final stock print_service.py RSS sample present")
        reject("sample=[^ ]+ .*command=\"?.*/usr/bin/deneb-printsvc", "stock summary has no native deneb-printsvc process samples")
    } else {
        require(" phase=route-initial .*rc=0 .*body=.*native_only_route:true", "initial native-only route query passed")
    }
    require(" phase=status-initial .*rc=0 .*status=", "initial status query passed with body")
    require(" phase=printer-initial .*rc=0 .*body=", "initial printer root query passed with body")
    resources("initial")

    reject(" phase=[^ ]+ .*rc=[1-9][0-9]*", "one or more recorded phases failed", "no recorded phase failures")

    if (requires("--native")) {
        require(" phase=native-route-enabled ", "native route enabled")
        require(" phase=native-driver-process .*deneb_printsvc=1 .*print_service_py=0 .*rc=0", "native driver process owns marlindriver route")
        reject("sample=[^ ]+ .*command=\"?.*print_service[.]py", "native summary has no stock print_service.py process samples")
        require(" snapshot=native-enabled", "native route snapshot present")
        require(" phase=route-native-enabled .*rc=0 .*body=.*print_backend:native.*native_only_route:true", "native-only route query passed")
        require(" phase=status-native-enabled .*rc=0 .*status=", "native status query passed")
        command("printer-native-enabled", "native printer root query")
    }

    if (requires("--idle")) {
        require(" phase=status-initial .*rc=0 .*status=idle", "initial status is idle")
        require(flags("initial", "false", "false"), "initial idle native active/stop flags are false")
    }

    if (requires("--heat")) {
        safety("heat", "axes=none .*required_home=none .*travel=bed_to_40C_nozzle_to_50C_then_cooldown")
        command("bed-low-heat", "bed heat command")
        command("nozzle-low-heat", "nozzle heat command")
        require(" snapshot=heating", "heating snapshot present")
        require(" phase=status-heating .*rc=0 .*status=heating", "manual heating has its own status")
        require(flags("heating", "false", "true"), "manual heating is stoppable without a job")
        command("bed-cooldown", "bed cooldown command")
        command("nozzle-cooldown", "nozzle cooldown command")
        require(" snapshot=cooldown", "cooldown snapshot present")
        require(" phase=status-cooldown .*rc=0 .*status=idle", "cooldown status is idle")
        require(flags("cooldown", "false", "false"), "cooldown printer root clears active/stop flags")
    }

    if (requires("--motion"))
        motion("motion", "axes=Z .*required_home=Z .*travel=z_home_to_max_only", "z-home", "Z-home command")

    if (requires("--macro"))
        motion("macro", "axes=(XYZ|Z) .*required_home=(XYZ|Z)", "macro-(home|bed_up|bed_down)", "macro-backed action")

    if (requires("--local-job")) {
        safety("local-job", "axes=job_defined .*required_home=(z_home|home)")
        command("local-job-native", "native local job smoke")
        require(" phase=local-job-start .*source=USB .*rc=0", "local job source is USB")
        require(" phase=local-job-accepted .*deneb_state=pre_print .*native_active=true .*native_stop_allowed=true .*source=USB .*rc=0", "local job native accepted state is stoppable")
        command("local-job-abort", "local job abort")
        require(" phase=local-job-aborted-state .*deneb_state=idle .*native_active=false .*native_stop_allowed=false .*rc=0", "local job native aborted state is idle")
    }

    if (requires("--restart")) {
        command("service-restart", "service restart")
        require(" snapshot=service-restarted", "service restart snapshot present")
        require(" phase=route-service-restarted .*rc=0 .*body=.*native_only_route:true", "post-restart native-only route query passed")
        command("status-service-restarted", "post-restart status query")
        require(flags("service-restarted", "false", "false"), "post-restart idle native active/stop flags are false")
    }

    if (requires("--boot-sync")) {
        require(" phase=boot-sync-ready .*elapsed_seconds=[0-9]+ .*uptime_delta_seconds=[0-9]+ .*rc=0", "boot sync reached readiness")
        require(" phase=boot-sync-ready .*route_body=[^ ]*native_only_route:true", "boot sync route body has native-only route evidence")
        require(" phase=boot-sync-ready .*status=(idle|printing|paused|error|offline|finished) ", "boot sync status is scalar")
    }

    if (requires("--client-proof")) {
        require(" snapshot=client-proof", "client-proof snapshot present")
        require(" phase=client-deneb-route .*rc=0 .*body=.*native_only_route:true", "client Deneb route reports native-only")
        require(" phase=client-um-status .*rc=0 .*status=", "client UM status endpoint responds")
        require(" phase=client-um-printer .*rc=0 .*body=.*native_active:false.*native_stop_allowed:false", "client UM printer root has idle native flags")
        require(" phase=client-um-system .*rc=0 .*body=", "client UM system endpoint responds")
        require(" phase=client-cura-printers .*rc=0 .*body=", "client Cura printers endpoint responds")
        require(" phase=client-cura-print-jobs .*rc=0 .*body=", "client Cura print_jobs endpoint responds")
        require(" phase=client-cura-materials .*rc=0 .*body=", "client Cura materials endpoint responds")
        require(" phase=client-digital-factory-status .*installed=1 .*body=.*(status[_=]timeout|state[_=][A-Za-z0-9_.:-]+|accepted[_=][01])", "client Digital Factory bridge reports status")
        require(" phase=client-proof-complete .*rc=0", "client-proof completed")
    }

    if (requires("--firmware-proof")) require(" snapshot=firmware-proof", "firmware-proof snapshot present")
    nonnegative = "([0-9]+([.][0-9]+)?)"
    if (duplicate_proof) report(0, "ambiguous firmware-proof field " duplicate_proof)
    proof_field(" rc=0", "firmware-proof API queries passed")
    proof_field(" firmware=[A-Za-z0-9_.:-]+", "firmware field captured", bad_firmware)
    proof_field(" machine_type=[A-Za-z0-9_.:-]+", "machine type field captured", bad_machine)
    proof_field(" pcb_id=([0-9]+|unknown) .*pcb_id_valid=(true|false|unknown)", "PCB metadata field captured", bad_pcb)
    proof_field(" bed_current=" positive " .*bed_target=" nonnegative, "bed ambient/current temperature captured")
    proof_field(" nozzle_current=" positive " .*nozzle_target=" nonnegative, "nozzle ambient/current temperature captured")
    proof_field(" topcap_present=(true|false|unknown) .*topcap_current=([0-9]+([.][0-9]+)?|unknown)", "topcap telemetry field captured")
    proof_field(" status=(idle|printing|paused|aborting|error|offline|finished)", "firmware-proof status is scalar")

    if (requires("--resources")) {
        resources("final")
        require("sample=initial pid=[0-9]+ .*vmrss_kb=", "initial process RSS sample present")
        require("sample=final pid=[0-9]+ .*vmrss_kb=", "final process RSS sample present")
        if (requires("--native")) {
            report(present("sample=initial pid=[0-9]+ .*vmrss_kb=[1-9][0-9]* .*command=\"?.*deneb-printsvc") && !bad_rss["initial"], "initial native driver RSS sample present")
            report(present("sample=final pid=[0-9]+ .*vmrss_kb=[1-9][0-9]* .*command=\"?.*deneb-printsvc") && !bad_rss["final"], "final native driver RSS sample present")
        }
        require(throughput, "resource mode includes print throughput")
    }

    if (requires("--job"))
        upload("job", "job", requires("--pause-resume"))
    if (requires("--cura-job"))
        upload("cura-job", "Cura job", 0)
    if (requires("--preheat-abort"))
        abort_job("preheat", "active", "allow-idle")

    if (requires("--active-abort"))
        abort_job("active", "printing", "pending")

    if (requires("--complete-job")) {
        safety("complete-job", "((axes=Z .*required_home=(z_home|home) .*travel=bounded_relative_Z_negative_max_96mm)|(axes=XYZ .*required_home=home .*travel=bounded_cura_style_xyz_no_heat_no_extrusion_to_completion))", "completion")
        require(" phase=complete-job-fixture-check .*rc=0 .*reason=progress_command", "completion fixture passed non-dwell check")
        command("complete-job-start", "completion job start")
        require(" snapshot=complete-job-running", "completion job-running snapshot present")
        completion()
        require(" phase=job-completion-wait .*rc=0", "completion wait observed inactive job")
        require(throughput, "completion throughput sample present")
        require(" phase=complete-job-position .*running_z=[0-9][0-9.]* .*final_z=[0-9][0-9.]* .*delta_z=[1-9][0-9.]* .*rc=0", "completion job moved after running snapshot")
        snapshot("job-completed", "job-completed", "idle", "false")
        if (requires("--native")) {
            require(" phase=printer-job-completed-flow-wait .*status=idle .*native_active=false .*native_stop_allowed=false .*flow_resend=0 .*rc=0", "job-completed native flow wait observed idle without resend debt")
            require(" phase=printer-job-completed .*rc=0 .*body=.*flow_resend:0", "job-completed native flow completed without resend debt")
        }
    }
}
# A second field, even with the same value, makes this record ambiguous.
# Index the recorder fields once per row. Never choose a winner when
# a field is repeated, even if both copies have the same value.
function index_fields(line, proof,    i, n, key, fields) {
    for (key in entry) delete entry[key]
    n = split(line, fields)
    for (i = 1; i <= n; i++) {
        if (fields[i] !~ /^[a-z_]+=/) continue
        key = substr(fields[i], 1, index(fields[i], "=") - 1)
        if (key in entry) {
            if (proof) duplicate_proof = key
            entry[key] = ""
        } else entry[key] = fields[i]
    }
}
BEGIN {
    n = split(options, args)
    for (i = 1; i <= n; i++) selected[args[i]] = 1
    full = "--full" in selected
    if (requires("--local-job") || requires("--restart")) selected["--native"] = 1
    if (requires("--pause-resume")) selected["--job"] = 1
    stock = requires("--stock")
    driver = stock ? "print_service[.]py" : "deneb-printsvc"
    positive = "([1-9][0-9]*([.][0-9]+)?|0[.][1-9][0-9]*)"
    job_axes = "axes=(job_defined|XYZ) .*required_home=(z_home|home)"
    throughput = " phase=job-throughput .*bytes=[1-9][0-9]* .*elapsed_seconds=[1-9][0-9]* .*bytes_per_second=[1-9][0-9]* .*rc=0"
    resources_requested = stock || (requires("--native") && requires("--resources"))
    check_all()
}
{ sub(/\r$/, "") }
# Only the recorder fields can supply proof. Leave command text available
# for driver matching on process rows.
{
    record = $0
    sub(/[[:space:]]command="[^"]*"[[:space:]]*$/, "", record)
}
(stock || requires("--native")) && /[[:space:]](pid|command)=/ && $0 ~ driver {
    index_fields(record, 0)
    stage = substr(entry["sample"], length("sample=") + 1)
    if (!length(stage) || record ~ /(^|[[:space:]])command=("|.*[[:space:]]vmrss_kb=)/ ||
        entry["pid"] !~ /^pid=[0-9]+$/ || entry["vmrss_kb"] !~ /^vmrss_kb=[0-9]+$/ ||
        substr(entry["vmrss_kb"], length("vmrss_kb=") + 1) + 0 <= 0)
        bad_rss[stage == "initial" || stage == "final" ? stage : "workflow"] = 1
}
record ~ /(^|[[:space:]])phase=firmware-proof([[:space:]]|$)/ {
    $0 = record
    index_fields(record, 1)
    have_proof = 1
    for (field in proof_fields)
        if ($0 !~ (" phase=firmware-proof( .*)?" field "([[:space:]]|$)")) incomplete[field] = 1
    if (entry["firmware"] !~ /^firmware=[A-Za-z0-9_.:-]+$/) bad_firmware = 1
    if (entry["machine_type"] !~ /^machine_type=[A-Za-z0-9_.:-]+$/) bad_machine = 1
    pcb = entry["pcb_id"]
    valid = entry["pcb_id_valid"]
    if (pcb !~ /^pcb_id=([0-9]+|unknown)$/ || valid !~ /^pcb_id_valid=(true|false|unknown)$/ ||
        (pcb == "pcb_id=unknown" && valid == "pcb_id_valid=true") ||
        (board && board != (pcb OFS valid))) bad_pcb = 1
    board = pcb OFS valid
}
# Only process patterns read the command. A quoted argument cannot supply
# any other record.
{
    for (pattern in pending) {
        if ((!pending[pattern] || index(record, pending[pattern])) &&
            (pattern ~ /command=/ ? $0 : record) ~ pattern) {
            seen[pattern] = 1
            delete pending[pattern]
        }
    }
}
END {
    reporting = 1
    check_all()
    if (bad_rss["workflow"] || (!resources_requested && (bad_rss["initial"] || bad_rss["final"])))
        report(0, "invalid driver RSS")
    if (failures) {
        fflush()
        print failures " verification failure(s)" > "/dev/stderr"
        exit 1
    }
}
' < "$SUMMARY" || exit 1

echo "summary verification passed: $SUMMARY"
