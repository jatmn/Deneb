#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# Negative fixtures for deneb-printsvc-integration-audit.

set -eu

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
TMP_DIR="${TMPDIR:-/tmp}/deneb-integration-audit-selftest.$$"
AUDIT="${SCRIPT_DIR}/deneb-printsvc-integration-audit.sh"

if [ ! -f "$AUDIT" ]; then
    AUDIT="${SCRIPT_DIR}/deneb-printsvc-integration-audit"
fi

cleanup() {
    rm -rf "$TMP_DIR"
}

trap cleanup EXIT HUP INT TERM
mkdir -p "$TMP_DIR"

expect_failure() {
    label="$1"
    shift
    if sh "$@" > "$TMP_DIR/$label.out" 2>&1 || ! grep -q '^FAIL: ' "$TMP_DIR/$label.out"; then
        cat "$TMP_DIR/$label.out"
        echo "FAIL: expected integration audit failure: $label" >&2
        exit 1
    fi
    echo "PASS: expected integration audit failure: $label"
}

# Exercise the actual integration rows, includes and call sites. Only copy
# the audited inputs so every negative case can edit its own private tree.
VALID_SOURCE="$TMP_DIR/source-valid"
mkdir -p "$VALID_SOURCE/printsvc/src" "$VALID_SOURCE/tools"
for file in docs/PRINTSVC_INTEGRATION_AUDIT.md common/print/printer_status_response.c \
        ui/src/backend_comm.c web/src/backend_zmq.c web/src/api_print_job.c \
        web/src/api_cluster.c web/src/api_printer.c ui/build-package.sh \
        ui/installer/update.sh printsvc/CMakeLists.txt; do
    mkdir -p "$VALID_SOURCE/${file%/*}"
    cp "$SCRIPT_DIR/../$file" "$VALID_SOURCE/$file"
done
sh "$AUDIT" --source "$VALID_SOURCE" > "$TMP_DIR/source-valid.log"
echo "PASS: valid source fixture accepted"

# Start every refusal from the accepted tree. A failed fixture edit must stop
# the self-test before the audit runs.
reject_edit() {
    tree="$TMP_DIR/$1"
    cp -R "$VALID_SOURCE" "$tree"
    case $3 in
        append) printf '%s\n' "$4" >> "$tree/$2" ;;
        replace) printf '%s\n' "$4" > "$tree/$2" ;;
        sed) sed "$4" "$VALID_SOURCE/$2" > "$tree/$2" ;;
        *) echo "Unknown fixture edit: $3" >&2; exit 1 ;;
    esac
    if cmp -s "$tree/$2" "$VALID_SOURCE/$2"; then
        echo "FAIL: fixture edit did not match: $1" >&2
        exit 1
    fi
    expect_failure "rejects_$1" "$AUDIT" --source "$tree"
}

reject_edit missing_doc_row docs/PRINTSVC_INTEGRATION_AUDIT.md sed \
    "/REST \`api_printer\`/d"
reject_edit placeholder_doc docs/PRINTSVC_INTEGRATION_AUDIT.md append \
    'TBD'
reject_edit missing_placement_decision docs/PRINTSVC_INTEGRATION_AUDIT.md sed \
    's/Client via shared helpers/missing decision/'
reject_edit missing_shared_helper web/src/api_print_job.c sed \
    '/print_action_dispatch.h/d'
reject_edit missing_lcd_abort_helper ui/src/backend_comm.c sed \
    '/deneb_status_state_has_abort_context/d'
reject_edit missing_lcd_transition_helper ui/src/backend_comm.c sed \
    '/deneb_status_state_transition_from_pair/d'
reject_edit missing_web_preheat_helper web/src/backend_zmq.c sed \
    '/deneb_status_state_preheat_events/d'
reject_edit web_status_label_bypass web/src/backend_zmq.c append \
    'const char *bad_status_label(void) { return deneb_print_status_label(1, 0, 0, 0); }'
reject_edit web_completion_bypass web/src/backend_zmq.c append \
    'const char *bad_completion(void) { return deneb_print_completion_state_label_with_req(0, 1, 1, "Idle"); }'
# The whole helper is absent here, including its state-rules dependency.
reject_edit replaced_bed_helper common/print/printer_status_response.c replace \
    'const char *bad_bed_preheat(void) { return "\"pre_heat\":{\"active\":false}"; }'
grep -Fxq 'FAIL: printer status response uses shared state rules' "$TMP_DIR/rejects_replaced_bed_helper.out"
reject_edit api_bed_preheat_hardcode web/src/api_printer.c append \
    'const char *bad_api_bed_preheat(void) { return "{\"active\":false}"; }'
reject_edit lcd_raw_gcode_literal ui/src/backend_comm.c append \
    'const char *bad_lcd_gcode(void) { return "M104 S200"; }'
reject_edit web_raw_gcode_literal web/src/api_printer.c append \
    'const char *bad_web_gcode(void) { return "G28 Z"; }'
reject_edit lcd_pending_path_bypass ui/src/backend_comm.c append \
    'const char *bad_lcd_pending_path(void) { return "/tmp/deneb-cluster-print-job.json"; }'
reject_edit web_pending_path_bypass web/src/api_cluster.c append \
    'const char *bad_web_pending_path(void) { return DENEB_PENDING_JOB_PATH; }'
reject_edit python_driver_launch web/src/backend_zmq.c append \
    'const char *bad_driver = "/usr/bin/python3 /home/cygnus/marlindriver/print_service.py";'

VALID_PACKAGE="$TMP_DIR/package-valid"
mkdir -p "$VALID_PACKAGE"
touch "$VALID_PACKAGE/deneb-printsvc-integration-audit"
sh "$AUDIT" --package-dir "$VALID_PACKAGE" > "$TMP_DIR/package-valid.log"
echo "PASS: valid package fixture accepted"

MISSING_PACKAGE_TOOL="$TMP_DIR/package-missing-tool"
mkdir -p "$MISSING_PACKAGE_TOOL"
expect_failure rejects_missing_package_tool "$AUDIT" --package-dir "$MISSING_PACKAGE_TOOL"

(cd "$VALID_PACKAGE" && tar cf "$TMP_DIR/archive-valid.deneb" .)
sh "$AUDIT" --archive "$TMP_DIR/archive-valid.deneb" > "$TMP_DIR/archive-valid.log"
echo "PASS: valid archive fixture accepted"

echo "deneb-printsvc integration audit selftest passed"
