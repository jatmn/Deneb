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

write_valid_source() {
    root="$1"
    mkdir -p "$root/docs" "$root/ui/src" "$root/web/src" "$root/printsvc/src" "$root/common/print" "$root/tools" "$root/ui/installer"
    cat > "$root/docs/PRINTSVC_INTEGRATION_AUDIT.md" <<'EOF'
| Integration | Placement decision | Native owner | Compatibility boundary | Removal condition | Evidence | Remaining proof |
| --- | --- | --- | --- | --- | --- | --- |
| LCD `backend_comm` | Client via shared helpers | owner | boundary | removal | deneb_status_state_has_abort_context | proof |
| web `backend_zmq` | Client via shared helpers | owner | boundary | removal | evidence | proof |
| REST `api_print_job` | Client via shared helpers | owner | boundary | removal | evidence | proof |
| Cura `api_cluster` | Client via shared helpers | owner | boundary | removal | evidence | proof |
| REST `api_printer` | Client via shared helpers | owner | boundary | removal | evidence | proof |
| conflict and preheat bridges | Client via shared helpers | owner | boundary | removal | evidence | proof |
| pending-job metadata files | Shared library/API boundary | owner | boundary | removal | evidence | proof |
| direct macro calls | Native service-owned | owner | boundary | removal | evidence | proof |
| direct raw G-code calls | Native service-owned | owner | boundary | removal | evidence | proof |
| duplicated status classification | Shared library/API boundary | owner | boundary | removal | evidence | proof |
| diagnostics and error mapping | Native service-owned | owner | boundary | removal | evidence | proof |
| native `deneb-printsvc` callers | Native service-owned | owner | boundary | removal | evidence | proof |
EOF
    cat > "$root/ui/src/backend_comm.c" <<'EOF'
#include "print_backend_route.h"
#include "status_state.h"
#include "pending_job_dispatch.h"
#include "pending_job_file.h"
#include "command_format.h"
#include "print_state_rules.h"
int uses_flags(void) { return deneb_status_state_context_flags(0, 0).has_active_context; }
int uses_abort_context(void) { return deneb_status_state_has_abort_context(0, 0); }
int uses_transition(void) { deneb_status_transition_t t; return deneb_status_state_transition_from_pair(&t, 0, 0); }
int uses_preheat(void) { return deneb_status_state_preheat_events(0, 0); }
EOF
    cat > "$root/web/src/backend_zmq.c" <<'EOF'
#include "print_backend_route.h"
#include "status_state.h"
#include "pending_job_dispatch.h"
#include "print_history.h"
#include "print_state_rules.h"
const char *uses_label(void) { return deneb_print_status_label_with_req(1, 0, 0, 0, "", 0); }
int uses_transition(void) { deneb_status_transition_t t; return deneb_status_state_transition_from_pair(&t, 0, 0); }
int uses_preheat(void) { return deneb_status_state_preheat_events(0, 0); }
EOF
    cat > "$root/common/print/printer_status_response.c" <<'EOF'
#include "print_state_rules.h"
int uses_heat_targets(void) { return deneb_print_has_temp_targets(60.0f, 0.0f); }
EOF
    cat > "$root/web/src/api_print_job.c" <<'EOF'
#include "pending_job_registration.h"
#include "print_action_dispatch.h"
#include "print_job_summary.h"
#include "print_state_rules.h"
EOF
    cat > "$root/web/src/api_cluster.c" <<'EOF'
#include "pending_job_file.h"
#include "print_job_summary.h"
#include "print_profile.h"
#include "print_state_rules.h"
int uses_cluster_action(void) { return deneb_print_cluster_action_plan("print", 1, 0, 0); }
EOF
    cat > "$root/web/src/api_printer.c" <<'EOF'
#include "gcode_command.h"
#include "manual_motion.h"
#include "printer_status_response.h"
int uses_bed_preheat(void) { return deneb_printer_status_response_format_um_bed_preheat(0, 0, 0); }
EOF
    for file in ui/build-package.sh ui/installer/update.sh printsvc/CMakeLists.txt; do
        echo deneb-printsvc-integration-audit > "$root/$file"
    done
    touch "$root/common/print/placeholder.c" "$root/printsvc/src/placeholder.c" "$root/tools/placeholder.sh"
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
