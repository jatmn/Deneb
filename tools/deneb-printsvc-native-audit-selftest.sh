#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# Negative fixtures for deneb-printsvc-native-audit.

set -eu

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
TMP_DIR="${TMPDIR:-/tmp}/deneb-native-audit-selftest.$$"
AUDIT="${SCRIPT_DIR}/deneb-printsvc-native-audit.sh"
RUNTIME_INVENTORY="${SCRIPT_DIR}/deneb-python-runtime-inventory.sh"

if [ ! -f "$AUDIT" ]; then
    AUDIT="${SCRIPT_DIR}/deneb-printsvc-native-audit"
fi

if [ ! -f "$RUNTIME_INVENTORY" ]; then
    RUNTIME_INVENTORY="${SCRIPT_DIR}/deneb-runtime-inventory"
fi

cleanup() {
    rm -rf "$TMP_DIR"
}

trap cleanup EXIT HUP INT TERM
mkdir -p "$TMP_DIR"

expect_failure() {
    label="$1"
    shift
    if sh "$@" > "$TMP_DIR/$label.out" 2>&1; then
        cat "$TMP_DIR/$label.out"
        echo "FAIL: expected native audit failure: $label" >&2
        exit 1
    fi
    echo "PASS: expected native audit failure: $label"
}

# The same four tools are staged without the source tree's .sh suffix.
write_smoke_tools() {
    cat > "$1/deneb-printsvc-smoke$2" <<'EOF'
#!/bin/sh
PHYSICAL_OK="${DENEB_PRINTSVC_SMOKE_PHYSICAL_OK:-0}"
PHYSICAL_BUNDLE_OK="${DENEB_PRINTSVC_SMOKE_PHYSICAL_BUNDLE_OK:-0}"
ABORT_SETTLE_TIMEOUT="${DENEB_PRINTSVC_SMOKE_ABORT_SETTLE_TIMEOUT:-60}"
guarded_prehome() {
    summary "phase=$1 action=z_home rc=0 reason=pre_physical_home"
}
physical_safety_plan() {
    summary "phase=$1-safety kind=physical axes=$axes required_home=$required_home travel=$travel stop_conditions=$stop_conditions rc=0"
}
write_active_fixture() {
    :
}
write_preheat_abort_fixture() {
    :
}
write_representative_fixture() {
    :
}
wait_for_abort_idle() {
    :
}
summary "phase=physical-safety-gate rc=2 reason=missing_physical_ok"
summary "phase=physical-bundle-safety-gate rc=2 reason=missing_physical_bundle_ok count=2"
summary "phase=representative-fixture-safety-gate rc=2 reason=requires_all_axis_home"
EOF
    cat > "$1/deneb-printsvc-stability$2" <<'EOF'
#!/bin/sh
deneb-printsvc-smoke --native-no-restart
echo "--complete-job requires --physical-ok"
EOF
    cat > "$1/deneb-active-physical-soak-runner$2" <<'EOF'
#!/bin/sh
deneb-printsvc-smoke --native-no-restart --heat --motion --macro home \
    --complete-job "$FIXTURE"
EOF
    cat > "$1/deneb-printsvc-stock-baseline$2" <<'EOF'
#!/bin/sh
ALLOW_STOCK_SWITCH="${DENEB_PRINTSVC_STOCK_BASELINE_OK:-0}"
restore_native() {
    /etc/init.d/deneb-printsvc restart
}
find_stock_init() {
    /home/deneb/backups/deneb-ui/init/printserver.orig
    /rom/etc/init.d/printserver
}
wait_for_stock_api_ready() {
    :
}
wait_for_stock_api_ready "stock-api-ready"
EOF
}

write_valid_package() {
    root="$1"
    mkdir -p "$root/deneb-printsvc-macros"
    touch "$root/deneb-printsvc" \
        "$root/deneb-dfsvc" \
        "$root/digitalfactory.init" \
        "$root/deneb-printsvc-smoke-verify" \
        "$root/deneb-printsvc-smoke-compare" \
        "$root/deneb-printsvc-smoke-selftest" \
        "$root/deneb-printsvc-cli-selftest" \
        "$root/deneb-printsvc-init-selftest" \
        "$root/deneb-printsvc-native-audit" \
        "$root/deneb-printsvc-native-audit-selftest" \
        "$root/deneb-printsvc-integration-audit" \
        "$root/LVGL_LICENSE_TLSF.txt" \
        "$root/LODEPNG_LICENSE.txt"
    write_smoke_tools "$root" ""
    cat > "$root/deneb-runtime-inventory" <<'EOF'
#!/bin/sh
grep -q DENEB_COORDINATOR_DISABLED "$0" 2>/dev/null || true
# DENEB_COORDINATOR_DISABLED
EOF
    cat > "$root/manifest.txt" <<'EOF'
package: Deneb_Update_test
version: test
channel: experimental
native_printsvc: experimental
native_printsvc_release_gate: non-experimental packages require verified stock/native smoke summaries with strict resource reduction
contents:
  no Python driver files are packaged; native deneb-printsvc owns marlindriver
EOF
}

write_valid_source() {
    root="$1"
    mkdir -p "$root/common/print" \
        "$root/docs" \
        "$root/ui/src/screens" "$root/ui/installer" "$root/ui/init" \
        "$root/web/src" "$root/web/init" \
        "$root/printsvc/src" "$root/printsvc/init" \
        "$root/dfsvc/src" "$root/dfsvc/init" \
        "$root/tools"

    cat > "$root/common/print/print_backend_route.c" <<'EOF'
#include "print_backend_route.h"
deneb_print_backend_route_t deneb_print_backend_route_default(void) {
    return deneb_print_backend_route(DENEB_PRINT_BACKEND_NATIVE);
}
EOF
    cat > "$root/UM2C_MODDING_CHECKLIST.md" <<'EOF'
- [x] Accepted bounded hardware evidence covers native route ownership,
  observe-only firmware/temperature telemetry, low-temperature heat/preheat
  abort, active abort cleanup, bounded pause/resume, generated cluster API
  upload/start/abort, completion flow drain, native driver RSS reduction,
  diagnostics-log mitigation, short repeated-job stability, and strict
  stock/native resource comparison for the current bounded evidence set.
  /tmp/deneb-stock-d82245c.summary, /tmp/deneb-native-d82245c-observe.summary,
  and /tmp/deneb-84376b4-stability-complete5.summary are accepted summaries.
EOF
    cat > "$root/docs/PRINTSVC_EVIDENCE_LEDGER.md" <<'EOF'
| Gate | Status | Authoritative evidence | Notes |
| --- | --- | --- | --- |
| Observe-only firmware/temperature parity | Proven for paired stock/native capture | /tmp/deneb-stock-d82245c.summary, /tmp/deneb-native-d82245c-observe.summary | Observe-only telemetry proof. |
| Short repeated-job stability | Proven for five bounded Z-only completion jobs | /tmp/deneb-84376b4-stability-complete5.summary | Short repeated native completion proof. |
| Active physical soak memory behavior | Investigated, not promotion-complete | /tmp/deneb-a6fe410-long-active-soak.summary | Longer soak still required. |
EOF
    cat > "$root/common/print/print_backend_route.h" <<'EOF'
#define DENEB_PRINT_BACKEND_NATIVE 0
#define DENEB_PRINTSVC_STATUS_URL "tcp://127.0.0.1:5555"
#define DENEB_PRINTSVC_COMMAND_URL "tcp://127.0.0.1:5556"
typedef struct { int backend; } deneb_print_backend_route_t;
deneb_print_backend_route_t deneb_print_backend_route(int backend);
EOF
    cat > "$root/common/print/digital_factory_service.h" <<'EOF'
#ifdef DENEB_IMAGE_STORAGE
#define DENEB_DF_INIT "/etc/init.d/deneb-dfsvc"
#else
#define DENEB_DF_INIT "/etc/init.d/digitalfactory"
#endif
EOF
    cat > "$root/web/src/df_bridge.c" <<'EOF'
#include "df_bridge.h"
#define DF_PAIR_REQUEST_FILE "/tmp/deneb-df-pair-request"
static void clear_pair_request_file(void) {
    remove(DF_PAIR_REQUEST_FILE);
}
static int ensure_native_connector_started_for_connect(void) {
    int enable_rc = system(DENEB_DF_INIT " enable >/dev/null 2>&1");
    int start_rc = system(DENEB_DF_INIT " start >/dev/null 2>&1");
    if (enable_rc == 0 && start_rc == 0)
        return 0;
    clear_pair_request_file();
    return -1;
}
int deneb_df_bridge_run(const char *action, int timeout_seconds, char *out, unsigned long out_size) {
    if (ensure_native_connector_started_for_connect() != 0) {
        (void)out;
        (void)out_size;
        return -1; /* digitalfactory-start-failed */
    }
    return 0;
}
EOF
    cat > "$root/web/src/df_bridge.h" <<'EOF'
int deneb_df_bridge_run(const char *action, int timeout_seconds, char *out, unsigned long out_size);
EOF
    cat > "$root/dfsvc/src/main.c" <<'EOF'
int main(void) {
    return 0;
}
EOF
cat > "$root/dfsvc/init/digitalfactory.init" <<'EOF'
#!/bin/sh /etc/rc.common
PROG=/usr/bin/deneb-dfsvc
boot() {
    if uci -q get ultimaker.option.cluster_id >/dev/null 2>&1; then
        start
    else
        stop >/dev/null 2>&1 || true
        disable >/dev/null 2>&1 || true
    fi
}
start_service() {
    procd_open_instance
    procd_set_param command "$PROG"
    procd_close_instance
}
EOF
    cat > "$root/ui/CMakeLists.txt" <<'EOF'
add_executable(deneb-ui src/main.c)
EOF
    cat > "$root/ui/src/main.c" <<'EOF'
int main(void) {
    return 0;
}
EOF
    cat > "$root/ui/build-package.sh" <<'EOF'
#!/bin/sh
DENEB_RELEASE_CHANNEL="${DENEB_RELEASE_CHANNEL:-experimental}"
VERSION="${DENEB_PACKAGE_VERSION_OVERRIDE:-test}"
PRINTSVC_STOCK_SUMMARY="${DENEB_PRINTSVC_STOCK_SUMMARY:-}"
PRINTSVC_NATIVE_SUMMARY="${DENEB_PRINTSVC_NATIVE_SUMMARY:-}"
if [ "$DENEB_RELEASE_CHANNEL" != "experimental" ]; then
deneb-printsvc-smoke-verify" --stock --resources "$PRINTSVC_STOCK_SUMMARY"
    deneb-printsvc-smoke-verify" --native --idle --restart --boot-sync --client-proof --firmware-proof --complete-job --resources "$PRINTSVC_NATIVE_SUMMARY"
    deneb-printsvc-smoke-verify" --full "$PRINTSVC_NATIVE_SUMMARY"
    deneb-printsvc-smoke-compare" --require-reduction "$PRINTSVC_STOCK_SUMMARY" "$PRINTSVC_NATIVE_SUMMARY" "$@"
fi
deneb-printsvc-stock-baseline
deneb-printsvc-native-audit --source .
deneb-printsvc-native-audit-selftest
deneb-printsvc-integration-audit --source .
deneb-printsvc-integration-audit-selftest.sh
deneb-printsvc-release-gate-selftest.sh
deneb-printsvc-stability
deneb-active-physical-soak-runner
deneb-api digital-factory
deneb-printsvc-stability" --selftest
find "$STAGING_DIR" \( -name '*.py' -o -name '*python*' -o -name 'print_service.py' \)
find "$STAGING_DIR" \( -name 'deneb-df-bridge.py' \)
! grep -Eq '(^|/)deneb-df-bridge$' "$STAGING_DIR/package-files.txt"
EOF
    cat > "$root/tools/build-update-release.sh" <<'EOF'
#!/bin/sh
case "$release_channel" in experimental|nightly|stable) ;; *) die "Invalid release channel: $release_channel" ;; esac
die "Non-experimental release builds require --printsvc-stock-summary and --printsvc-native-summary."
package_env+=("DENEB_PRINTSVC_STOCK_SUMMARY=$printsvc_stock_summary")
package_env+=("DENEB_PRINTSVC_NATIVE_SUMMARY=$printsvc_native_summary")
(cd "$repo_root" && env "${package_env[@]}" bash ui/build-package.sh \
    "${printsvc_native_evidence_summaries[@]}")
DENEB_REPO_ROOT="$repo_root" sh "$repo_root/tools/deneb-printsvc-release-gate-selftest.sh"
sh /tmp/deneb-release-smoke-selftest/deneb-printsvc-integration-audit --archive "$package"
sh "$repo_root/tools/deneb-printsvc-integration-audit-selftest.sh"
DENEB_REPO_ROOT=/tmp/deneb-release-smoke-selftest DENEB_INSTALLER=/tmp/update.sh sh /tmp/deneb-printsvc-init-selftest
sh "$repo_root/tools/write-native-sbom.sh" "$package"
bash "$repo_root/tools/write-package-checksum.sh" "$package"
printf 'Verified native-only print service package: %s\n' "$package"
EOF
    cat > "$root/tools/deneb-python-runtime-inventory.sh" <<'EOF'
#!/bin/sh
# DENEB_COORDINATOR_DISABLED
EOF
    cat > "$root/tools/deneb-printsvc-release-gate-selftest.sh" <<'EOF'
#!/bin/sh
PACKAGE_VERSION="release-gate-selftest.$$"
PACKAGE_STAGING="/tmp/Deneb_Update_${PACKAGE_VERSION}"
cleanup() {
    rm -rf "$PACKAGE_STAGING"
}
DENEB_PACKAGE_VERSION_OVERRIDE="$PACKAGE_VERSION"
nightly_invalid_stock_summary
nightly_invalid_native_summary
EOF
    write_smoke_tools "$root/tools" .sh
    cat > "$root/tools/deneb-printsvc-smoke-selftest.sh" <<'EOF'
#!/bin/sh
smoke_requires_physical_ack
smoke_rejects_physical_bundle
verify_rejects_missing_physical_safety
generated bounded Z active fixture
generated low-temperature preheat-abort fixture
generated bounded representative XYZ fixture
smoke_rejects_representative_without_all_axis_home
EOF
cat > "$root/ui/installer/update.sh" <<'EOF'
#!/bin/sh
DENEB_COORDINATOR_DISABLED=1
deneb-printsvc-native-audit --package-dir /tmp/update
/tmp/update/deneb-printsvc-native-audit-selftest >audit.log
/tmp/update/deneb-printsvc-integration-audit --package-dir /tmp/update
/tmp/update/deneb-printsvc-stability --selftest
/etc/init.d/deneb-api restart
/etc/init.d/deneb-web restart
configure_digitalfactory_boot() {
    /etc/init.d/digitalfactory disable
}
rm -f /usr/bin/deneb-df-bridge
rm -f /tmp/Deneb_Update_*.deneb
cp /tmp/update/deneb-printsvc-stability /usr/bin/deneb-printsvc-stability
cp /tmp/update/deneb-active-physical-soak-runner /usr/bin/deneb-active-physical-soak-runner
cp /tmp/update/deneb-printsvc-stock-baseline /usr/bin/deneb-printsvc-stock-baseline
cp /tmp/update/deneb-dfsvc /usr/bin/deneb-dfsvc
cp /tmp/update/digitalfactory.init /etc/init.d/digitalfactory
install_web_runtime
configure_digitalfactory_boot
native_printsvc_release_gate: non-experimental packages require verified stock/native smoke summaries with strict resource reduction
EOF
    cat > "$root/ui/src/screens/screen_digital_factory.c" <<'EOF'
void connect_cb(void) {
    /usr/bin/deneb-api digital-factory connect
    /usr/bin/deneb-api digital-factory disconnect
}
EOF
    cat > "$root/web/CMakeLists.txt" <<'EOF'
add_executable(deneb-api src/main.c src/df_bridge.c)
EOF
    cat > "$root/web/src/main.c" <<'EOF'
int deneb_df_bridge_run(const char *action, int timeout_seconds, char *out, unsigned long out_size);
int main(int argc, char **argv) {
    if (argc > 1 && argv[1][0] && "digital-factory"[0]) {
        return deneb_df_bridge_run("status", 3, 0, 0);
    }
    return 0;
}
EOF
    cat > "$root/web/src/api_http.c" <<'EOF'
void api_http(void) {}
EOF
    cat > "$root/printsvc/init/deneb-printsvc.init" <<'EOF'
#!/bin/sh /etc/rc.common
start() { /usr/bin/deneb-printsvc; }
EOF
cat > "$root/web/init/deneb-web.init" <<'EOF'
#!/bin/sh /etc/rc.common
API_PROG=/usr/bin/deneb-api
API_SOCK=/var/run/deneb-api.sock
start_service() {
    /etc/init.d/deneb-api start
    [ -S "$API_SOCK" ] || true
    procd_open_instance web
    /usr/sbin/lighttpd -f /etc/deneb/lighttpd.conf -D
    procd_close_instance
}
EOF
    cat > "$root/web/init/deneb-api.init" <<'EOF'
#!/bin/sh /etc/rc.common
PROG=/usr/bin/deneb-api
start_service() {
    procd_open_instance
    procd_set_param command "$PROG"
    procd_close_instance
}
EOF
    cat > "$root/web/init/deneb-mdns.init" <<'EOF'
#!/bin/sh /etc/rc.common
PROG=/usr/bin/deneb-mdns
start_service() {
    local mdns_enabled=$(uci -q get deneb.mdns.enabled 2>/dev/null || echo "1")
    [ "$mdns_enabled" = "1" ] || return 0
    procd_open_instance
    procd_set_param command "$PROG"
    procd_close_instance
}
EOF
    touch "$root/ui/src/native_client.c" \
        "$root/ui/init/deneb-ui.init" \
        "$root/web/src/native_client.c" \
        "$root/printsvc/src/native_service.c"
}

VALID="$TMP_DIR/valid"
write_valid_package "$VALID"
sh "$AUDIT" --package-dir "$VALID" >"$TMP_DIR/valid.log"
echo "PASS: valid package fixture accepted"

VALID_SOURCE="$TMP_DIR/source-valid"
write_valid_source "$VALID_SOURCE"
sh "$AUDIT" --source "$VALID_SOURCE" >"$TMP_DIR/source-valid.log"
echo "PASS: valid source fixture accepted"

# Give each rejection a private copy of the accepted tree. Run just the
# fixture edit inside it, then call the real audit from the original directory.
# reject_copy LABEL MODE TEMPLATE COMMAND [ARG ...]
reject_copy() {
    fixture="$TMP_DIR/$1"
    cp -R "$3" "$fixture"
    (
        cd "$fixture"
        shift 3
        "$@"
    )
    expect_failure "$1" "$AUDIT" "$2" "$fixture"
}

reject_source() {
    label="rejects_source_$1"
    shift
    reject_copy "$label" --source "$VALID_SOURCE" "$@"
}

reject_package() {
    label="rejects_$1"
    shift
    reject_copy "$label" --package-dir "$VALID" "$@"
}

omit_lines() {
    file=$1
    shift
    for pattern; do
        grep -v -e "$pattern" "$file" > "$file.tmp"
        mv "$file.tmp" "$file"
    done
}

append_lines() {
    file=$1
    shift
    printf '%s\n' "$@" >> "$file"
}

add_python_bridge() {
    mkdir -p ui/scripts
    touch ui/scripts/deneb-df-bridge.py
}

reject_source stock_selector append_lines common/print/print_backend_route.c \
    '/* Regression fixture: DENEB_PRINT_BACKEND_STOCK must stay rejected. */'
reject_source python_launcher append_lines ui/src/native_client.c \
    'const char *bad_driver = "/usr/bin/python3 /home/cygnus/marlindriver/print_service.py";'
reject_source df_python_bridge add_python_bridge
reject_source df_double_start append_lines ui/src/screens/screen_digital_factory.c \
    'system(DENEB_DF_INIT " start");'

reject_source missing_package_audit omit_lines ui/build-package.sh 'deneb-printsvc-native-audit'
reject_source missing_strict_compare omit_lines ui/build-package.sh '--require-reduction'
reject_source missing_release_gate_selftest omit_lines ui/build-package.sh 'deneb-printsvc-release-gate-selftest'
reject_source missing_version_override omit_lines ui/build-package.sh 'DENEB_PACKAGE_VERSION_OVERRIDE'
reject_source missing_gate_isolation omit_lines tools/deneb-printsvc-release-gate-selftest.sh \
    'DENEB_PACKAGE_VERSION_OVERRIDE="\$PACKAGE_VERSION"'
reject_source missing_invalid_summary_check omit_lines tools/deneb-printsvc-release-gate-selftest.sh \
    'nightly_invalid_native_summary'

reject_source missing_web_api_instance omit_lines web/init/deneb-web.init '/etc/init.d/deneb-api start'
reject_source duplicate_web_api_instance append_lines web/init/deneb-web.init '' 'procd_open_instance api'
reject_source missing_web_lighttpd_instance omit_lines web/init/deneb-web.init 'procd_open_instance web'
reject_source missing_web_api_socket omit_lines web/init/deneb-web.init '/var/run/deneb-api.sock'
BAD_WEB_ENABLE_KEY=enabled
reject_source web_enable_gate append_lines web/init/deneb-web.init "uci -q get deneb.web.$BAD_WEB_ENABLE_KEY"
reject_source installer_web_enable_gate append_lines ui/installer/update.sh "uci -q set deneb.web.$BAD_WEB_ENABLE_KEY='1'"

checksum_before_init() {
    cat > tools/build-update-release.sh <<'EOF'
#!/bin/sh
bash "$repo_root/tools/write-package-checksum.sh" "$package"
DENEB_REPO_ROOT=/tmp/deneb-release-smoke-selftest DENEB_INSTALLER=/tmp/update.sh sh /tmp/deneb-printsvc-init-selftest
EOF
}

move_release_step_last() {
    file=tools/build-update-release.sh
    grep -v -e "$1" "$file" > "$file.tmp"
    grep -e "$1" "$file" >> "$file.tmp"
    mv "$file.tmp" "$file"
}

reject_source missing_wrapper_preflight omit_lines tools/build-update-release.sh \
    'Non-experimental release builds require --printsvc-stock-summary and --printsvc-native-summary'
reject_source missing_native_checksum omit_lines tools/build-update-release.sh 'write-package-checksum'
reject_source early_native_checksum checksum_before_init
# The truncated wrapper above also lacks the release channel. Test each
# ordering rule separately with all the other steps still present.
reject_source late_init_check move_release_step_last deneb-printsvc-init-selftest
reject_source late_sbom move_release_step_last write-native-sbom
reject_source early_native_verified move_release_step_last write-package-checksum
reject_source missing_sbom omit_lines tools/build-update-release.sh 'write-native-sbom'
reject_source missing_evidence_forward omit_lines tools/build-update-release.sh 'printsvc_native_evidence_summaries'
reject_source missing_stock_summary_verify omit_lines ui/build-package.sh 'deneb-printsvc-smoke-verify" --stock --resources'
reject_source missing_baseline_helper rm -f tools/deneb-printsvc-stock-baseline.sh
reject_source stale_firmware_docs omit_lines docs/PRINTSVC_EVIDENCE_LEDGER.md '/tmp/deneb-stock-d82245c[.]summary'
reject_source stale_stability_docs omit_lines docs/PRINTSVC_EVIDENCE_LEDGER.md \
    '/tmp/deneb-84376b4-stability-complete5[.]summary'
reject_source baseline_without_ack omit_lines tools/deneb-printsvc-stock-baseline.sh 'DENEB_PRINTSVC_STOCK_BASELINE_OK'
reject_source baseline_without_restore omit_lines tools/deneb-printsvc-stock-baseline.sh 'restore_native'
reject_source missing_installer_selftest omit_lines ui/installer/update.sh 'deneb-printsvc-native-audit-selftest'
reject_source missing_installer_web_restart omit_lines ui/installer/update.sh \
    '/etc/init.d/deneb-api restart' '/etc/init.d/deneb-web restart'
reject_source missing_runtime_inventory rm -f tools/deneb-python-runtime-inventory.sh
reject_source runtime_inventory_no_shim omit_lines tools/deneb-python-runtime-inventory.sh 'DENEB_COORDINATOR_DISABLED'

reject_package missing_audit rm -f deneb-printsvc-native-audit
reject_package missing_smoke_selftest rm -f deneb-printsvc-smoke-selftest
reject_package missing_stability rm -f deneb-printsvc-stability
reject_package missing_active_soak_runner rm -f deneb-active-physical-soak-runner
reject_package missing_baseline_helper rm -f deneb-printsvc-stock-baseline
reject_package baseline_without_ack omit_lines deneb-printsvc-stock-baseline 'DENEB_PRINTSVC_STOCK_BASELINE_OK'
reject_package missing_physical_gate omit_lines deneb-printsvc-smoke 'physical-safety-gate'
reject_package missing_physical_bundle_gate omit_lines deneb-printsvc-smoke 'physical-bundle-safety-gate'
reject_package missing_prehome_gate omit_lines deneb-printsvc-smoke 'guarded_prehome' 'pre_physical_home'
reject_package missing_physical_plan omit_lines deneb-printsvc-smoke 'physical_safety_plan' \
    'axes=\$axes required_home=\$required_home travel=\$travel stop_conditions=\$stop_conditions'
reject_package missing_safe_fixtures omit_lines deneb-printsvc-smoke \
    'write_active_fixture' 'write_preheat_abort_fixture' 'write_representative_fixture'
reject_package missing_abort_wait omit_lines deneb-printsvc-smoke \
    'wait_for_abort_idle' 'DENEB_PRINTSVC_SMOKE_ABORT_SETTLE_TIMEOUT'
reject_package missing_cli_selftest rm -f deneb-printsvc-cli-selftest
reject_package missing_init_selftest rm -f deneb-printsvc-init-selftest
reject_package host_validation_script touch deneb-stock-menu-prune-selftest
reject_package missing_runtime_inventory rm -f deneb-runtime-inventory
reject_package runtime_inventory_no_shim omit_lines deneb-runtime-inventory 'DENEB_COORDINATOR_DISABLED'
reject_package missing_tlsf_notice rm -f LVGL_LICENSE_TLSF.txt
reject_package missing_lodepng_notice rm -f LODEPNG_LICENSE.txt
reject_package driver_artifact touch print_service.py
reject_package df_bridge_artifact touch deneb-df-bridge.py
reject_package missing_manifest_gate omit_lines manifest.txt '^native_printsvc_release_gate:'

ARCHIVE_DIR="$TMP_DIR/archive-bad"
cp -R "$VALID" "$ARCHIVE_DIR"
touch "$ARCHIVE_DIR/stock_driver.py"
(cd "$ARCHIVE_DIR" && tar cf "$TMP_DIR/archive-bad.deneb" .)
expect_failure rejects_archive_driver_artifact "$AUDIT" --archive "$TMP_DIR/archive-bad.deneb"

# Coordinator dependency negative fixtures
reject_source coord_port append_lines web/src/native_client.c 'const char *bad_port = "tcp://127.0.0.1:5565";'
reject_source coord_service append_lines common/print/print_backend_route.c \
    'const char *bad_service = "coordinator::print::handling";'
reject_source coord_printer_pubsub append_lines ui/src/bad_coord.c 'const char *bad = "PRINTER_PUBSUB";'
reject_source print_on_buildplate append_lines common/print/print_state_rules.c 'const char *bad = "print_on_buildplate";'

RUNTIME_SELFTEST_INIT="$TMP_DIR/runtime-inventory-init"
RUNTIME_SELFTEST_PROC="$TMP_DIR/runtime-inventory-proc"
RUNTIME_SELFTEST_BIN="$TMP_DIR/runtime-inventory-bin"
mkdir -p "$RUNTIME_SELFTEST_INIT" "$RUNTIME_SELFTEST_PROC" "$RUNTIME_SELFTEST_BIN"
cat > "$RUNTIME_SELFTEST_INIT/coordinator" <<'EOF'
#!/bin/sh
# DENEB_COORDINATOR_DISABLED
exit 0
EOF
chmod +x "$RUNTIME_SELFTEST_INIT/coordinator"
cat > "$RUNTIME_SELFTEST_BIN/wget" <<'EOF'
#!/bin/sh
exit 1
EOF
chmod +x "$RUNTIME_SELFTEST_BIN/wget"

write_runtime_process() {
    local pid="$1" exe="$2" state="$3" flags="$4" proc="$RUNTIME_SELFTEST_PROC/$1"
    shift 4
    mkdir -p "$proc/fd"
    [ -z "$exe" ] || ln -s "$exe" "$proc/exe"
    printf '%s (fixture ) process) %s 1 1 1 0 -1 %s 0 0 0 0 0 0 0 0 20 0 1 0 12345 0\n' \
        "$pid" "$state" "$flags" > "$proc/stat"
    printf '%s\000' "$@" > "$proc/cmdline"
    printf 'VmSize: 2048 kB\nVmRSS: 1024 kB\nVmData: 256 kB\nThreads: 2\n' > "$proc/status"
    printf 'Private_Dirty: 20 kB\nPrivate_Clean: 4 kB\n' > "$proc/smaps"
}

capture_runtime_inventory() {
    PATH="$RUNTIME_SELFTEST_BIN:$PATH" \
        DENEB_RUNTIME_INVENTORY_INIT_DIR="$RUNTIME_SELFTEST_INIT" \
        DENEB_RUNTIME_INVENTORY_PROC_DIR="$RUNTIME_SELFTEST_PROC" \
        DENEB_PYTHON_RUNTIME_SUMMARY="$TMP_DIR/runtime-inventory.md" \
        sh "$RUNTIME_INVENTORY" > "$TMP_DIR/runtime-inventory.out"
}

write_runtime_process 100 /usr/bin/dash S 0 sh unrelated-python /tmp/connector.py compileall
write_runtime_process 101 /usr/bin/python3.13 S 0 /tmp/interpreter-alias -u /home/cygnus/coordinator/coordinator.py
write_runtime_process 102 '/usr/bin/python3.13t (deleted)' S 0 python3 -m compileall '/tmp/folder with spaces'
write_runtime_process 103 /usr/bin/python3.13 S 0 /usr/bin/python3 -W 'ignore' -- /home/cygnus/menu/executor.py
write_runtime_process 104 /usr/bin/python3.13 S 0 python3 '/unrelated path/example.py' /tmp/print_service.py compileall
write_runtime_process 105 /usr/bin/python3.13 S 0 python3 /home/cygnus/connector.py
write_runtime_process 106 /usr/bin/python3.13 S 0 python3 /home/cygnus/marlindriver/print_service.py
write_runtime_process 107 /usr/bin/python3-helper S 0 python3-helper /tmp/connector.py
write_runtime_process 108 "" S 0 unknown
capture_runtime_inventory
grep -F '| `coordinator` | disabled shim | disabled shim |' "$TMP_DIR/runtime-inventory.out" >/dev/null
if grep -F '| `coordinator` | rc 0 | rc 0 |' "$TMP_DIR/runtime-inventory.out" >/dev/null; then
    cat "$TMP_DIR/runtime-inventory.out"
    echo "FAIL: disabled coordinator shim reported as running rc 0" >&2
    exit 1
fi
echo "PASS: runtime inventory reports disabled coordinator shim"

grep -E '^\| `101` \| .* stock coordinator fallback/.* \| 2048 \| 1024 \| 256 \| 2 \| 0 \| 24 \|$' "$TMP_DIR/runtime-inventory.out" >/dev/null
grep -E '^\| `102` \| .* stock startup work' "$TMP_DIR/runtime-inventory.out" >/dev/null
grep -E '^\| `103` \| .* stock UI fallback' "$TMP_DIR/runtime-inventory.out" >/dev/null
grep -E '^\| `104` \| .* unclassified Python runtime' "$TMP_DIR/runtime-inventory.out" >/dev/null
grep -E '^\| `105` \| .* unexpected regression in Deneb-native DF path' "$TMP_DIR/runtime-inventory.out" >/dev/null
grep -E '^\| `106` \| .* unexpected regression in Deneb-native print-service path' "$TMP_DIR/runtime-inventory.out" >/dev/null
grep -F 'Inventory incomplete. Could not inspect all live processes (1 unresolved).' "$TMP_DIR/runtime-inventory.out" >/dev/null
if grep -Eq '^\| `(100|107|108)` \|' "$TMP_DIR/runtime-inventory.out"; then
    echo "FAIL: runtime inventory listed a non-Python or uninspectable executable" >&2
    exit 1
fi
echo "PASS: runtime inventory identifies interpreters and classifies their structured arguments"

RUNTIME_SELFTEST_PROC="$TMP_DIR/runtime-inventory-no-python"
write_runtime_process 201 "" Z 0 dead
write_runtime_process 202 "" I 2097152 kworker
capture_runtime_inventory
grep -F '| none | none | no live Python process found |' "$TMP_DIR/runtime-inventory.out" >/dev/null
write_runtime_process 203 "" S 0 unknown
capture_runtime_inventory
grep -F 'Inventory incomplete. Could not inspect all live processes (1 unresolved).' "$TMP_DIR/runtime-inventory.out" >/dev/null
if grep -Fq 'no live Python process found' "$TMP_DIR/runtime-inventory.out"; then
    echo "FAIL: runtime inventory reported absence when an executable could not be inspected" >&2
    exit 1
fi
echo "PASS: runtime inventory distinguishes complete scans from unreadable processes"

RUNTIME_SELFTEST_PROC="$TMP_DIR/runtime-inventory-transition"
write_runtime_process 204 /usr/bin/dash S 0 python3 -
DENEB_TEST_READLINK="$(command -v readlink)"
export DENEB_TEST_READLINK
cat > "$RUNTIME_SELFTEST_BIN/readlink" <<'EOF'
#!/bin/sh
target=$("$DENEB_TEST_READLINK" "$1") || exit 1
if [ "$target" = /usr/bin/dash ]; then
    ln -sfn /usr/bin/python3 "$1"
fi
printf '%s\n' "$target"
EOF
chmod +x "$RUNTIME_SELFTEST_BIN/readlink"
capture_runtime_inventory
grep -F 'Inventory incomplete. Could not inspect all live processes (1 unresolved).' "$TMP_DIR/runtime-inventory.out" >/dev/null
if grep -Fq 'no live Python process found' "$TMP_DIR/runtime-inventory.out"; then
    echo "FAIL: runtime inventory reported absence after a live executable changed" >&2
    exit 1
fi
echo "PASS: runtime inventory detects a live process switching executable"

RUNTIME_SELFTEST_PROC="$TMP_DIR/runtime-inventory-missing"
capture_runtime_inventory
grep -F 'Inventory incomplete. Could not enumerate the process directory.' "$TMP_DIR/runtime-inventory.out" >/dev/null
if grep -Fq 'no live Python process found' "$TMP_DIR/runtime-inventory.out"; then
    echo "FAIL: runtime inventory reported absence without a process directory" >&2
    exit 1
fi
echo "PASS: runtime inventory detects an unavailable process directory"

RUNTIME_SELFTEST_PROC="$TMP_DIR/runtime-inventory-listing"
write_runtime_process 205 /usr/bin/python3 S 0 python3 -m compileall
DENEB_TEST_LS="$(command -v ls)"
export DENEB_TEST_LS
cat > "$RUNTIME_SELFTEST_BIN/ls" <<'EOF'
#!/bin/sh
"$DENEB_TEST_LS" "$@" || exit $?
if [ "$#" -eq 2 ] && [ "$2" = "$DENEB_RUNTIME_INVENTORY_PROC_DIR" ]; then
    chmod a-r "$2"
fi
EOF
chmod +x "$RUNTIME_SELFTEST_BIN/ls"
if ! capture_runtime_inventory; then
    chmod u+r "$RUNTIME_SELFTEST_PROC"
    exit 1
fi
chmod u+r "$RUNTIME_SELFTEST_PROC"
grep -E '^\| `205` \| .* stock startup work' "$TMP_DIR/runtime-inventory.out" >/dev/null
echo "PASS: runtime inventory uses the checked PID listing after directory read access changes"
echo "deneb-printsvc native audit selftest passed"
