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
write_valid_source() {
    root="$1"
    mkdir -p "$root/printsvc/src" "$root/tools"
    for file in docs/PRINTSVC_INTEGRATION_AUDIT.md common/print/printer_status_response.c \
            ui/src/backend_comm.c web/src/backend_zmq.c web/src/api_print_job.c \
            web/src/api_cluster.c web/src/api_printer.c ui/build-package.sh \
            ui/installer/update.sh printsvc/CMakeLists.txt; do
        mkdir -p "$root/${file%/*}"
        cp "$SCRIPT_DIR/../$file" "$root/$file"
    done
}

write_valid_package() {
    root="$1"
    mkdir -p "$root"
    touch "$root/deneb-printsvc-integration-audit"
}

VALID_SOURCE="$TMP_DIR/source-valid"
write_valid_source "$VALID_SOURCE"
sh "$AUDIT" --source "$VALID_SOURCE" > "$TMP_DIR/source-valid.log"
echo "PASS: valid source fixture accepted"

# Start every refusal from the accepted tree. A failed fixture edit must stop
# the self-test before the audit runs.
reject_edit() {
    tree="$TMP_DIR/$1"
    cp -R "$VALID_SOURCE" "$tree"
    sed "$3" "$VALID_SOURCE/$2" > "$tree/$2"
    if cmp -s "$tree/$2" "$VALID_SOURCE/$2"; then
        echo "FAIL: fixture edit did not match: $1" >&2
        exit 1
    fi
    expect_failure "rejects_$1" "$AUDIT" --source "$tree"
}

reject_append() {
    tree="$TMP_DIR/$1"
    cp -R "$VALID_SOURCE" "$tree"
    printf '%s\n' "$3" >> "$tree/$2"
    expect_failure "rejects_$1" "$AUDIT" --source "$tree"
}

reject_edit missing_doc_row docs/PRINTSVC_INTEGRATION_AUDIT.md \
    "/REST \`api_printer\`/d"
reject_append placeholder_doc docs/PRINTSVC_INTEGRATION_AUDIT.md \
    'TBD'
reject_edit missing_placement_decision docs/PRINTSVC_INTEGRATION_AUDIT.md \
    's/Client via shared helpers/missing decision/'
reject_edit missing_shared_helper web/src/api_print_job.c \
    '/print_action_dispatch.h/d'
reject_edit missing_lcd_abort_helper ui/src/backend_comm.c \
    '/deneb_status_state_has_abort_context/d'
reject_edit missing_lcd_transition_helper ui/src/backend_comm.c \
    '/deneb_status_state_transition_from_pair/d'
reject_edit missing_web_preheat_helper web/src/backend_zmq.c \
    '/deneb_status_state_preheat_events/d'
reject_append web_status_label_bypass web/src/backend_zmq.c \
    'const char *bad_status_label(void) { return deneb_print_status_label(1, 0, 0, 0); }'
reject_append web_completion_bypass web/src/backend_zmq.c \
    'const char *bad_completion(void) { return deneb_print_completion_state_label_with_req(0, 1, 1, "Idle"); }'
# The whole helper is absent here, including its state-rules dependency.
cp -R "$VALID_SOURCE" "$TMP_DIR/bed-preheat"
printf '%s\n' 'const char *bad_bed_preheat(void) { return "\"pre_heat\":{\"active\":false}"; }' \
    > "$TMP_DIR/bed-preheat/common/print/printer_status_response.c"
expect_failure rejects_replaced_bed_helper "$AUDIT" --source "$TMP_DIR/bed-preheat"
grep -Fxq 'FAIL: printer status response uses shared state rules' "$TMP_DIR/rejects_replaced_bed_helper.out"
reject_append api_bed_preheat_hardcode web/src/api_printer.c \
    'const char *bad_api_bed_preheat(void) { return "{\"active\":false}"; }'
reject_append lcd_raw_gcode_literal ui/src/backend_comm.c \
    'const char *bad_lcd_gcode(void) { return "M104 S200"; }'
reject_append web_raw_gcode_literal web/src/api_printer.c \
    'const char *bad_web_gcode(void) { return "G28 Z"; }'
reject_append lcd_pending_path_bypass ui/src/backend_comm.c \
    'const char *bad_lcd_pending_path(void) { return "/tmp/deneb-cluster-print-job.json"; }'
reject_append web_pending_path_bypass web/src/api_cluster.c \
    'const char *bad_web_pending_path(void) { return DENEB_PENDING_JOB_PATH; }'
reject_append python_driver_launch web/src/backend_zmq.c \
    'const char *bad_driver = "/usr/bin/python3 /home/cygnus/marlindriver/print_service.py";'

VALID_PACKAGE="$TMP_DIR/package-valid"
write_valid_package "$VALID_PACKAGE"
sh "$AUDIT" --package-dir "$VALID_PACKAGE" > "$TMP_DIR/package-valid.log"
echo "PASS: valid package fixture accepted"

MISSING_PACKAGE_TOOL="$TMP_DIR/package-missing-tool"
mkdir -p "$MISSING_PACKAGE_TOOL"
expect_failure rejects_missing_package_tool "$AUDIT" --package-dir "$MISSING_PACKAGE_TOOL"

ARCHIVE_DIR="$TMP_DIR/archive-valid"
write_valid_package "$ARCHIVE_DIR"
(cd "$ARCHIVE_DIR" && tar cf "$TMP_DIR/archive-valid.deneb" .)
sh "$AUDIT" --archive "$TMP_DIR/archive-valid.deneb" > "$TMP_DIR/archive-valid.log"
echo "PASS: valid archive fixture accepted"

echo "deneb-printsvc integration audit selftest passed"
