#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# Compare deneb-printsvc-smoke summaries without Python. Intended for
# stock-vs-native live runs captured by deneb-printsvc-smoke.

set -u

usage() {
    cat <<'EOF'
Usage: deneb-printsvc-smoke-compare [--require-reduction] STOCK.summary NATIVE_RESOURCE.summary [NATIVE_EVIDENCE.summary...]

Prints compact before/after deltas for firmware metadata, ambient telemetry,
memory, CPU, boot-sync, and throughput.
The command is evidence-oriented: missing required fields make it fail instead
of silently reporting an incomplete comparison.
When multiple native summaries are supplied, the first native summary provides
resource/firmware/throughput measurements and all native summaries are searched
together for workflow/status evidence. This keeps live motion/heat tests safely
split across small runs instead of requiring one giant physical bundle.

Options:
  --require-reduction  Fail if native memory/RSS/CPU evidence is not lower,
                       boot evidence is slower, or print throughput is more
                       than 15% below stock.
EOF
}

REQUIRE_REDUCTION=0

while [ "$#" -gt 0 ]; do
    case "$1" in
        --require-reduction)
            REQUIRE_REDUCTION=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        --*)
            echo "unknown option: $1" >&2
            usage >&2
            exit 2
            ;;
        *)
            break
            ;;
    esac
done

if [ "$#" -lt 2 ]; then
    usage >&2
    exit 2
fi

STOCK="$1"
NATIVE_RESOURCE="$2"
shift 2
NATIVE="$NATIVE_RESOURCE"
NATIVE_DISPLAY="$NATIVE_RESOURCE"
TMP_NATIVE_EVIDENCE=""
if [ "$#" -gt 0 ]; then
    TMP_NATIVE_EVIDENCE="${TMPDIR:-/tmp}/deneb-printsvc-native-evidence.$$"
    trap 'rm -f "$TMP_NATIVE_EVIDENCE"' EXIT HUP INT TERM
    : > "$TMP_NATIVE_EVIDENCE" || exit 1
    for file in "$NATIVE_RESOURCE" "$@"; do
        if [ ! -s "$file" ]; then
            echo "FAIL: native evidence summary missing or empty: $file" >&2
            exit 1
        fi
        { cat < "$file" && printf '\n'; } >> "$TMP_NATIVE_EVIDENCE" || exit 1
    done
    NATIVE="$TMP_NATIVE_EVIDENCE"
    NATIVE_DISPLAY="$NATIVE_RESOURCE +$# evidence"
fi

failures=0

fail() {
    echo "FAIL: $*" >&2
    failures=$((failures + 1))
}

# Collect the first scalar readings and the sum across matching driver
# processes in the same pass. Emit identity and resource rows for read.
read_summary() {
    LC_ALL=C awk -v driver="$2" '
        function invalid(reason) {
            print reason
            failed = 1
            exit 1
        }
        # The recorder quotes the final command. Arguments inside those quotes
        # are not samples. Reject duplicate counters and ambiguous trailing fields.
        function driver_rss(line,    fields, n, i, value, pid, samples) {
            if (line ~ /(^|[[:space:]])command=("|.*[[:space:]]vmrss_kb=)/) return 0
            n = split(line, fields)
            for (i = 1; i <= n; i++) {
                if (fields[i] ~ /^sample=/ && (samples++ || fields[i] == "sample=")) return 0
                if (fields[i] ~ /^pid=/ && (pid++ || fields[i] !~ /^pid=[0-9]+$/)) return 0
                if (fields[i] !~ /^vmrss_kb=/) continue
                if (value) return 0
                value = substr(fields[i], length("vmrss_kb=") + 1)
                if (value !~ /^[0-9]+$/ || value + 0 <= 0) return 0
            }
            return pid && samples ? value + 0 : 0
        }
        function scalar(key,    i, value) {
            for (i = 1; i <= NF; i++) {
                if ($i ~ /^command="/) break
                if (index($i, key "=") != 1) continue
                if (value != "") invalid("duplicate " key)
                value = substr($i, length(key) + 2)
                if (value == "") break
            }
            if (value == "") invalid("missing " key)
            return value
        }
        function temperature(key,    v) {
            v = scalar(key)
            if (v !~ /^[0-9]+([.][0-9]+)?$/ || v + 0 <= 0) invalid(key " must be positive")
            return v
        }
        { sub(/\r$/, "") }
        # Only the recorder fields can supply proof. Leave command text available
        # for driver matching on process rows.
        {
            record = $0
            sub(/[[:space:]]command="[^"]*"[[:space:]]*$/, "", record)
        }
        record ~ /(^|[[:space:]])phase=firmware-proof([[:space:]]|$)/ {
            $0 = record
            if ($0 !~ / phase=firmware-proof (.* )?rc=0 .*firmware=[A-Za-z0-9_.:-]+/) invalid("firmware-proof metadata")
            if (scalar("phase") != "firmware-proof" || scalar("rc") != "0") invalid("firmware-proof result")
            firmware = scalar("firmware")
            machine = scalar("machine_type")
            if (firmware !~ /^[A-Za-z0-9_.:-]+$/ || machine !~ /^[A-Za-z0-9_.:-]+$/)
                invalid("firmware-proof identity")
            positive = "([1-9][0-9]*([.][0-9]+)?|0[.][1-9][0-9]*)"
            if ($0 !~ (" phase=firmware-proof .*bed_current=" positive " .*nozzle_current=" positive "([[:space:]]|$)"))
                invalid("ambient temperature proof")
            if (scalar("status") !~ /^(idle|printing|paused|aborting|error|offline|finished)$/)
                invalid("firmware-proof status")
            nonnegative = "^[0-9]+([.][0-9]+)?$"
            if (scalar("bed_target") !~ nonnegative || scalar("nozzle_target") !~ nonnegative ||
                scalar("topcap_present") !~ /^(true|false|unknown)$/ ||
                scalar("topcap_current") !~ /^([0-9]+([.][0-9]+)?|unknown)$/)
                invalid("firmware-proof telemetry")
            pcb = scalar("pcb_id")
            valid = scalar("pcb_id_valid")
            if (valid !~ /^(true|false|unknown)$/ || pcb !~ /^([0-9]+|unknown)$/ ||
                (valid == "true" && pcb == "unknown"))
                invalid("firmware-proof PCB metadata")
            current = firmware OFS machine OFS pcb OFS valid
            if (proof && current != identity) invalid("conflicting firmware-proof identity")
            identity = current
            readings = temperature("bed_current") OFS temperature("nozzle_current")
            if (!proof && NR == FNR) proof = identity OFS readings
        }
        # Validate the additional workflow evidence without borrowing
        # a sample or summing a second run into the primary measurements.
        NR == FNR && / phase=boot-sync-ready / && !boot++ { elapsed = scalar("elapsed_seconds") }
        NR == FNR && / phase=job-throughput / && !job++ { throughput = scalar("bytes_per_second") }
        record ~ /(^|[[:space:]])sample=/ {
            value = 0
            if (/[[:space:]](pid|command)=/ && $0 ~ driver) {
                value = driver_rss(record)
                if (!value) invalid("driver RSS")
            }
            if (NR != FNR || record !~ /(^|[[:space:]])sample=(initial|final)[[:space:]]/) next
            sample = scalar("sample")
            if (!(sample in mem) && record ~ / mem_used_kb=/) mem[sample] = scalar("mem_used_kb")
            if (!(sample in cpu) && record ~ / cpu_total_jiffies=/) cpu[sample] = scalar("cpu_total_jiffies")
            if (value) rss[sample] += value
        }
        END {
            if (failed) exit 1
            if (!proof || elapsed == "" || throughput == "") invalid("missing firmware, boot or throughput record")
            for (i = 0; i < 2; i++) {
                s = i ? "final" : "initial"
                if (!(s in rss) || !(s in cpu) || !(s in mem)) invalid("missing " s " resource sample")
            }
            print proof
            printf "%s %s %.0f %.0f %s %s %s %s\n", mem["initial"], mem["final"], rss["initial"], rss["final"],
                   cpu["initial"], cpu["final"], elapsed, throughput
        }
    ' "$1" ${3:+"$3"}
}

# Resource samples and reduction rules operate on whole, non-negative
# counters. Reject octal notation and leave enough precision for the
# RSS sum in awk and percentage products in shell arithmetic.
require_counter() {
    case "$1" in
        ''|*[!0-9]*|0?*) fail "$2 must be an unsigned decimal counter"; return 1 ;;
    esac
    [ "${#1}" -le 15 ] || { fail "$2 exceeds exact counter range"; return 1; }
}

require_pattern() {
    grep -Eq "$2" "$1" || fail "$3"
}

reject_process() {
    if grep -Eq "sample=[^ ]+ .*command=\"?.*$3" "$1"; then
        fail "$2 summary contains $4 process sample"
    fi
}

# Each phase and its diagnostic belong to the same record, even when
# separate native runs supplied the resource and operational evidence.
require_native() {
    require_pattern "$NATIVE" " phase=$1 .*$2" "native summary missing $3 evidence"
}

require_safety_plan() {
    require_native "$1-safety" "kind=physical .*$2 .*rc=0" "${3:-$1} physical safety"
}

has_status() {
    grep -Eq " phase=status-$1 .*rc=0 .*status=$2" "$NATIVE"
}

has_printer_stop() {
    grep -Eq " phase=printer-$1 .*rc=0 .*body=.*native_active:$2.*native_stop_allowed:$3" "$NATIVE"
}

require_status_phase() {
    has_status "$1" "$2" || fail "native summary missing scalar status evidence for $1"
}

require_printer_stop_phase() {
    has_printer_stop "$1" "$2" "$3" ||
        fail "native summary missing printer native active/stop evidence for $1"
}

compare_firmware_proof() {
    if [ "$stock_firmware" != none ] && [ "$stock_firmware" != "$native_firmware" ]; then
        fail "native firmware metadata does not match stock: stock=$stock_firmware native=$native_firmware"
        if [ "$native_firmware" = none ]; then
            fail "native firmware metadata fell back to none while stock reported $stock_firmware"
        fi
    fi
    if [ "$stock_machine" != "none" ] &&
       [ "$stock_machine" != "unknown" ] &&
       [ "$stock_machine" != "$native_machine" ]; then
        fail "native machine type does not match stock: stock=$stock_machine native=$native_machine"
    fi
    if [ "$stock_pcb_valid" = "true" ] &&
       { [ "$native_pcb_valid" != "true" ] || [ "$stock_pcb" != "$native_pcb" ]; }; then
        fail "native PCB metadata does not match valid stock PCB metadata: stock=$stock_pcb/$stock_pcb_valid native=$native_pcb/$native_pcb_valid"
    fi

    printf 'compare=firmware_proof stock_firmware=%s native_firmware=%s stock_machine_type=%s native_machine_type=%s stock_pcb_id=%s native_pcb_id=%s stock_bed_current=%s native_bed_current=%s stock_nozzle_current=%s native_nozzle_current=%s\n' \
        "$stock_firmware" "$native_firmware" "$stock_machine" "$native_machine" \
        "$stock_pcb" "$native_pcb" "$stock_bed" "$native_bed" \
        "$stock_nozzle" "$native_nozzle"
}

# Each row produces a delta. A release also checks the direction or
# threshold for that same pair, never a different resource sample.
compare_pair() {
    before=$2
    after=$3
    require_counter "$before" "$1 before" || return
    require_counter "$after" "$1 after" || return
    printf 'compare=%s before=%s after=%s delta=%s unit=%s\n' "$1" "$before" "$after" "$((after - before))" "$4"
    if [ "$1" = print_throughput ] || [ "$1" = cpu_total_interval ]; then
        [ "$before" -gt 0 ] || fail "stock $6 must be positive"
        [ "$after" -gt 0 ] || fail "native $6 must be positive"
    fi
    [ "$REQUIRE_REDUCTION" = 1 ] || return 0
    case "$5" in
        report) return 0 ;;
        lower) [ "$after" -lt "$before" ] || fail "$6 did not improve: stock=$before native=$after" ;;
        no_increase) [ "$after" -le "$before" ] || fail "$6 regressed: stock=$before native=$after" ;;
        percent_floor)
            [ $((after * 100)) -ge $((before * $7)) ] ||
                fail "$6 regressed beyond tolerance: stock=$before native=$after minimum_percent=$7"
            ;;
        *) fail "unknown release rule for $6" ;;
    esac
}

require_summary() {
    [ -s "$2" ] || fail "$1 summary missing or empty: ${3:-$2}"
}

require_summary stock "$STOCK"
require_summary "native resource" "$NATIVE_RESOURCE"
require_summary "native evidence" "$NATIVE" "$NATIVE_DISPLAY"
[ "$failures" -eq 0 ] || exit 1

require_native native-driver-process 'deneb_printsvc=1 .*print_service_py=0 .*rc=0' 'deneb-printsvc process ownership'
reject_process "$NATIVE" native print_service.py "stock print_service.py"
require_native route-native-enabled 'rc=0 .*body=.*print_backend:native.*native_only_route:true' 'native-only route'
require_native boot-sync-ready 'rc=0' 'successful boot-sync'
require_native boot-sync-ready 'route_body=[^ ]*native_only_route:true' 'native-only boot-sync route'
require_native boot-sync-ready 'status=(idle|printing|paused|error|offline|finished) ' 'scalar boot-sync status'

require_safety_plan heat 'axes=none .*required_home=none .*travel=bed_to_40C_nozzle_to_50C_then_cooldown'
require_safety_plan motion 'axes=Z .*required_home=Z .*travel=z_home_to_max_only'
require_safety_plan macro 'axes=(XYZ|Z) .*required_home=(XYZ|Z)'
require_safety_plan local-job 'axes=job_defined .*required_home=(z_home|home)' 'local/USB job'
require_safety_plan job 'axes=XYZ .*required_home=home' 'all-axis pause/resume job'
job_plan='axes=(job_defined|XYZ) .*required_home=(z_home|home)'
require_safety_plan cura-job "$job_plan" 'Cura job'
require_safety_plan preheat-abort "$job_plan"
require_safety_plan active-abort "$job_plan"
z_plan='axes=Z .*required_home=(z_home|home) .*travel=bounded_relative_Z_negative_max_96mm'
xyz_plan='axes=XYZ .*required_home=home .*travel=bounded_cura_style_xyz_no_heat_no_extrusion_to_completion'
require_safety_plan complete-job "(($z_plan)|($xyz_plan))" completion

require_native local-job-native 'kind=printsvc-cli .*rc=0' 'native local/USB job IPC smoke'
require_native local-job-start 'source=USB .*rc=0' 'native local/USB job source'
require_native local-job-accepted 'deneb_state=pre_print .*native_active=true .*native_stop_allowed=true .*source=USB .*rc=0' \
    'native local/USB accepted stop-state'
require_native local-job-abort 'rc=0' 'native local/USB abort'
require_native local-job-aborted-state 'deneb_state=idle .*native_active=false .*native_stop_allowed=false .*rc=0' \
    'native local/USB aborted idle-state'

for snapshot in job-abort-requested job-abort-draining \
    cura-job-abort-requested cura-job-abort-draining; do
    require_pattern "$NATIVE" \
        " snapshot=${snapshot}" \
        "native summary missing ${snapshot} evidence"
done
idle_phases='initial native-enabled cooldown motion macro service-restarted
    job-aborted cura-job-aborted preheat-aborted active-aborted job-completed'
other_printing_phases='job-resumed cura-job-running preheat-abort-active active-abort-printing'
for phase in $idle_phases; do
    require_status_phase "$phase" idle
done
require_status_phase heating heating
for phase in job-running $other_printing_phases; do
    require_status_phase "$phase" printing
done
abort_jobs="job cura-job preheat active"
for job in $abort_jobs; do
    require_status_phase "$job-abort-requested" aborting
    require_printer_stop_phase "$job-abort-requested" true false
done
for job in $abort_jobs; do
    phase=$job-abort-draining
    if has_status "$phase" aborting; then
        require_printer_stop_phase "$phase" true false
    else
        require_status_phase "$phase" idle
        require_printer_stop_phase "$phase" false false
    fi
done
require_status_phase job-paused paused
require_native complete-job-fixture-check 'rc=0 .*reason=progress_command' 'non-dwell completion fixture'
require_native printer-job-completed 'rc=0 .*body=.*flow_inflight:0.*flow_resend:0' 'completed drained flow'
phase=complete-job-running
if ! { has_status "$phase" printing && has_printer_stop "$phase" true true; } &&
   ! { has_status "$phase" idle && has_printer_stop "$phase" false false &&
       grep -Eq ' phase=job-completion-wait .*elapsed=0 .*rc=0' "$NATIVE"; }; then
    fail "native summary missing completion active-running or fast-completed evidence"
fi

position=' phase=complete-job-position .*running_z=[0-9][0-9.]* .*final_z=[0-9][0-9.]* .*delta_z=[1-9][0-9.]* .*rc=0'
require_pattern "$STOCK" "$position" "stock summary missing completion Z travel evidence"
require_pattern "$NATIVE_RESOURCE" "$position" "native summary missing completion Z travel evidence"
require_pattern "$STOCK" ' phase=stock-driver-process .*deneb_printsvc=0 .*print_service_py=1 .*rc=0' \
    "stock summary missing stock print_service.py process ownership evidence"
for sample in initial final; do
    require_pattern "$STOCK" "sample=$sample .*pid=[0-9]+ .*command=\"?.*print_service.py" \
        "stock summary missing $sample print_service.py process evidence"
done
reject_process "$STOCK" stock /usr/bin/deneb-printsvc "native deneb-printsvc"
require_printer_stop_phase heating false true
for phase in job-running job-paused $other_printing_phases; do
    require_printer_stop_phase "$phase" true true
done
for phase in $idle_phases; do
    require_printer_stop_phase "$phase" false false
done

# Only split validated rows. An absent counter must not shift the next
# metric into its place.
stock=$(read_summary "$STOCK" 'print_service[.]py') || { fail "invalid stock summary: $stock"; exit 1; }
native=$(read_summary "$NATIVE_RESOURCE" deneb-printsvc "$TMP_NATIVE_EVIDENCE") || { fail "invalid native summary: $native"; exit 1; }
{
    read -r stock_firmware stock_machine stock_pcb stock_pcb_valid stock_bed stock_nozzle
    read -r stock_mem stock_final_mem stock_rss stock_final_rss stock_initial_cpu stock_final_cpu stock_boot stock_rate
} <<EOF
$stock
EOF
{
    read -r native_firmware native_machine native_pcb native_pcb_valid native_bed native_nozzle
    read -r native_mem native_final_mem native_rss native_final_rss native_initial_cpu native_final_cpu native_boot native_rate
} <<EOF
$native
EOF
compare_firmware_proof
compare_pair mem_used_initial "$stock_mem" "$native_mem" kb lower "initial memory use"
compare_pair mem_used_final "$stock_final_mem" "$native_final_mem" kb lower "final memory use"
compare_pair driver_rss_initial "$stock_rss" "$native_rss" kb lower "initial print-service RSS"
compare_pair driver_rss_final "$stock_final_rss" "$native_final_rss" kb lower "final print-service RSS"
prior_failures=$failures
compare_pair cpu_total_initial "$stock_initial_cpu" "$native_initial_cpu" jiffies report
compare_pair cpu_total_final "$stock_final_cpu" "$native_final_cpu" jiffies report
if [ "$failures" -eq "$prior_failures" ]; then
    compare_pair cpu_total_interval "$((stock_final_cpu - stock_initial_cpu))" \
        "$((native_final_cpu - native_initial_cpu))" jiffies lower "CPU interval"
fi
compare_pair boot_sync_elapsed "$stock_boot" "$native_boot" seconds no_increase "boot-sync elapsed time"
compare_pair print_throughput "$stock_rate" "$native_rate" bytes_per_second percent_floor "print throughput" 85

if [ "$failures" -ne 0 ]; then
    echo "$failures comparison failure(s)" >&2
    exit 1
fi

echo "summary comparison passed: stock=$STOCK native=$NATIVE_DISPLAY"
