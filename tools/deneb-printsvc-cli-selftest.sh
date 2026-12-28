#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# Host/target CLI smoke coverage for the native deneb-printsvc binary.
# This stays shell-only so CTest and target-side package checks do not need
# Python just to prove the native smoke entry points.

set -eu

PRINTSVC="${1:-${DENEB_PRINTSVC_BIN:-deneb-printsvc}}"
TMP_DIR="${TMPDIR:-/tmp}/deneb-printsvc-cli-selftest.$$"
# The service reports the job path in a 128-byte status field. Run from the
# temporary directory so a deep TMPDIR cannot push the path past it.
JOB_PATH="local-job.gcode"
OUT="out.txt"

fail() {
    echo "FAIL: $1" >&2
    if [ "$#" = 2 ]; then cat "$2" >&2; fi
    exit 1
}

# Resolve the binary before the cd below, including relative PATH entries.
case "$PRINTSVC" in
    */*) ;;
    *)
        PRINTSVC_FOUND="$(command -v "$PRINTSVC")" || fail "$PRINTSVC not found"
        # dash and BusyBox print a bare name for an empty PATH entry.
        case "$PRINTSVC_FOUND" in
            */*) PRINTSVC="$PRINTSVC_FOUND" ;;
            *) [ ! -f "$PRINTSVC_FOUND" ] || PRINTSVC="./$PRINTSVC_FOUND" ;;
        esac
        ;;
esac
case "$PRINTSVC" in
    /*) ;;
    */*) PRINTSVC="$PWD/$PRINTSVC" ;;
esac

cleanup() {
    rm -rf "$TMP_DIR"
}
trap cleanup EXIT HUP INT TERM

mkdir -p "$TMP_DIR"
cd -P "$TMP_DIR"
TMP_DIR="$PWD"

require_pattern() {
    grep -Eq "$1" "$OUT" || fail "$2" "$OUT"
    echo "PASS: $2"
}

run_ok() {
    label=$1
    shift
    "$PRINTSVC" "$@" >"$OUT" 2>&1 || fail "$label exited with an error" "$OUT"
}

reject_job() {
    if "$PRINTSVC" --local-job-smoke "$1" >"$OUT" 2>&1; then
        fail "$2"
    fi
    require_pattern "$3" "$4"
}

run_ok "native smoke-test entry point" --smoke-test
echo "PASS: native smoke-test entry point"

printf '%s\n' 'M104 S0' 'M140 S0' 'G1 X1 Y1 F1200' >"$JOB_PATH"
run_ok "small local job" --local-job-smoke "$JOB_PATH"

require_pattern \
    'phase=local-job-accepted .*deneb_state=pre_print .*native_active=true .*native_stop_allowed=true .*source=USB .*rc=0' \
    "local-job accepted state is native and stoppable"
require_pattern \
    'phase=local-job-aborted-state .*deneb_state=idle .*native_active=false .*native_stop_allowed=false .*source=none .*rc=0' \
    "local-job aborted state is idle and not stoppable"

# A 128-byte name cannot fit the status name, so the check must say why.
reject_job "$(printf '%0122d' 0).gcode" "accepted a job name longer than the status file name" \
    '^local job name is longer than the 127-byte status file name$' "overlong job name is reported"

# Large jobs reserve a slot before the parser reaches the last command.
printf ';%32768s\nM105\n' '' >"$JOB_PATH"
run_ok "large local job" --local-job-smoke "$JOB_PATH"
require_pattern '^job_protection=(read-lease|sealed-copy)$' "completed admission identifies file protection"
printf 'G11\n' >>"$JOB_PATH"
reject_job "$JOB_PATH" "a pending reservation was mistaken for admission" \
    '^local job rejected: unsupported G-code G11 on line 3$' "late refusal"

# Exercise both immediate checks and reservations for large files.
for pad in 0 32768; do
    for collision in M290 M401 M405 M406 M407; do
        printf ';%s\nG1 X1\n%s\n' "$(printf "%${pad}s" '')" "$collision" >"$JOB_PATH"
        reject_job "$JOB_PATH" "admitted $collision (padding $pad)" \
            "^local job rejected: unsupported G-code $collision on line 3$" "refused $collision (padding $pad)"
    done
    # Other commands outside the reviewed set still produce a warning.
    printf ';%s\n' "$(printf "%${pad}s" '')" >"$JOB_PATH"
    printf 'G90\ng028 X ; homing\nM204 S500\nG21\nT0\nM73 P1\n' >>"$JOB_PATH"
    run_ok "job with unreviewed commands (padding $pad)" --local-job-smoke "$JOB_PATH"
    require_pattern '^deneb-printsvc: job file warning: G28 on line 3: homing belongs to Deneb; 3 lines outside the reviewed command set$' \
        "admission names the first unreviewed command (padding $pad)"
    require_pattern 'phase=local-job-accepted ' "admission warns without refusing (padding $pad)"
done
printf 'G90\nG21\nM82\nG92 E0\nG1 X1 E1\n' >"$JOB_PATH"
run_ok "reviewed job" --local-job-smoke "$JOB_PATH"
if grep -q 'job file warning' "$OUT"; then
    fail "a reviewed job produced a warning"
fi
echo "PASS: reviewed job produces no warning"

echo "deneb-printsvc CLI selftest passed"
