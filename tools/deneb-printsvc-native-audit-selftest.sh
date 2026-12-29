#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# Negative fixtures for deneb-printsvc-native-audit.

set -eu

# Integration runs in the source tree and sources this driver. The native
# self-test also runs on its own, without a source tree or the .sh suffix.
case ${0##*/} in
    deneb-printsvc-integration-audit-selftest.sh|deneb-printsvc-integration-audit-selftest)
        suite=integration ;;
    *) suite=native ;;
esac
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
TMP_DIR="${TMPDIR:-/tmp}/deneb-$suite-audit-selftest.$$"
case "$TMP_DIR" in /*) ;; *) TMP_DIR="$PWD/$TMP_DIR" ;; esac
AUDIT="$SCRIPT_DIR/deneb-printsvc-$suite-audit"
if [ -f "$AUDIT.sh" ]; then AUDIT="$AUDIT.sh"; fi

# Never adopt or remove an existing directory when a PID is reused.
mkdir -m 700 "$TMP_DIR"
trap 'rm -rf "$TMP_DIR"' EXIT HUP INT TERM

accept_fixture() {
    sh "$AUDIT" "$2" "$3" > "$TMP_DIR/${4:-$1-valid}.log"
    echo "PASS: valid $1 fixture accepted"
}

expect_failure() {
    if sh "$AUDIT" "$2" "$3" > "$TMP_DIR/$1.out" 2>&1 || ! grep -q '^FAIL: ' "$TMP_DIR/$1.out"; then
        cat "$TMP_DIR/$1.out"
        echo "FAIL: expected $suite audit failure: $1" >&2
        exit 1
    fi
    echo "PASS: expected $suite audit failure: $1"
}

# Give each rejection its own copy. Only the edit runs inside it, so an
# edit failure stops the test before the audit can see a partial fixture.
# reject_copy MODE TEMPLATE LABEL_PREFIX CASE COMMAND [ARG ...]
reject_copy() {
    template=$2
    label=$3$4
    fixture="$TMP_DIR/$label"
    cp -R "$template" "$fixture"
    (
        cd "$fixture"
        shift 4
        "$@"
    )
    expect_failure "$label" "$1" "$fixture"
}

# Read the unmodified copy once, including when several patterns must go.
# Each additional pattern has its own -e, even for text starting with '-'.
omit_lines() {
    file=$1
    shift
    grep -v -e "$@" "$template/$file" > "$file"
}

append_lines() {
    file=$1
    shift
    printf '%s\n' "$@" >> "$file"
}

if [ "$suite" = integration ]; then return; fi

RUNTIME_INVENTORY="${SCRIPT_DIR}/deneb-python-runtime-inventory.sh"
if [ ! -f "$RUNTIME_INVENTORY" ]; then
    RUNTIME_INVENTORY="${SCRIPT_DIR}/deneb-runtime-inventory"
fi

# Only the executable stand-ins run. Source and package excerpts stay data.
write_script() {
    printf '%s\n' '#!/bin/sh' > "$1"
    cat >> "$1"
    if [ "${2:-}" = executable ]; then chmod +x "$1"; fi
}

# The audit reads files, never compiles or runs them. Keep its required
# lines and ordering in stand-alone excerpts so each omission below tests
# one requirement even when the self-test runs from an installed package.
# The same four tools are staged without the source tree's .sh suffix.
write_smoke_tools() {
    write_script "$1/deneb-printsvc-smoke$2" <<'EOF'
PHYSICAL_OK="${DENEB_PRINTSVC_SMOKE_PHYSICAL_OK:-0}"
PHYSICAL_BUNDLE_OK="${DENEB_PRINTSVC_SMOKE_PHYSICAL_BUNDLE_OK:-0}"
ABORT_SETTLE_TIMEOUT="${DENEB_PRINTSVC_SMOKE_ABORT_SETTLE_TIMEOUT:-60}"
guarded_prehome() {
    summary "phase=$1 action=z_home rc=0 reason=pre_physical_home"
}
physical_safety_plan() {
    summary "phase=$1-safety kind=physical axes=$axes required_home=$required_home travel=$travel stop_conditions=$stop_conditions rc=0"
}
write_active_fixture
write_preheat_abort_fixture
write_representative_fixture
wait_for_abort_idle
summary "phase=physical-safety-gate rc=2 reason=missing_physical_ok"
summary "phase=physical-bundle-safety-gate rc=2 reason=missing_physical_bundle_ok count=2"
summary "phase=representative-fixture-safety-gate rc=2 reason=requires_all_axis_home"
EOF
    write_script "$1/deneb-printsvc-stability$2" <<'EOF'
deneb-printsvc-smoke --native-no-restart
echo "--complete-job requires --physical-ok"
EOF
    write_script "$1/deneb-active-physical-soak-runner$2" <<'EOF'
deneb-printsvc-smoke --native-no-restart --heat --motion --macro home \
    --complete-job "$FIXTURE"
EOF
    write_script "$1/deneb-printsvc-stock-baseline$2" <<'EOF'
ALLOW_STOCK_SWITCH="${DENEB_PRINTSVC_STOCK_BASELINE_OK:-0}"
restore_native() {
    /etc/init.d/deneb-printsvc restart
}
/home/deneb/backups/deneb-ui/init/printserver.orig
/rom/etc/init.d/printserver
wait_for_stock_api_ready "stock-api-ready"
EOF
}

# Paths that the audit checks for existence or for unwanted dependencies.
# Keep source and staged names relative to the fixture being populated.
placeholder_files() (
    cd "$1" || exit 1
    shift
    touch "$@"
)

write_valid_package() {
    root="$1"
    mkdir -p "$root/deneb-printsvc-macros"
    placeholder_files "$root" deneb-printsvc deneb-dfsvc digitalfactory.init \
        deneb-printsvc-smoke-verify deneb-printsvc-smoke-compare deneb-printsvc-smoke-selftest \
        deneb-printsvc-cli-selftest deneb-printsvc-init-selftest \
        deneb-printsvc-native-audit deneb-printsvc-native-audit-selftest deneb-printsvc-integration-audit \
        LVGL_LICENSE_TLSF.txt LODEPNG_LICENSE.txt
    write_smoke_tools "$root" ""
    printf '%s\n' '#!/bin/sh' '# DENEB_COORDINATOR_DISABLED' > "$root/deneb-runtime-inventory"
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

    echo 'return deneb_print_backend_route(DENEB_PRINT_BACKEND_NATIVE);' > "$root/common/print/print_backend_route.c"
    echo '- [x] Accepted bounded hardware evidence covers native route ownership,' > "$root/UM2C_MODDING_CHECKLIST.md"
    cat > "$root/docs/PRINTSVC_EVIDENCE_LEDGER.md" <<'EOF'
| Gate | Status | Authoritative evidence | Notes |
| --- | --- | --- | --- |
| Observe-only firmware/temperature parity | Proven for paired stock/native capture | /tmp/deneb-stock-d82245c.summary, /tmp/deneb-native-d82245c-observe.summary | Observe-only telemetry proof. |
| Short repeated-job stability | Proven for five bounded Z-only completion jobs | /tmp/deneb-84376b4-stability-complete5.summary | Short repeated native completion proof. |
| Active physical soak memory behavior | Investigated, not promotion-complete | /tmp/deneb-a6fe410-long-active-soak.summary | Longer soak still required. |
EOF
    cat > "$root/common/print/print_backend_route.h" <<'EOF'
#define DENEB_PRINTSVC_STATUS_URL "tcp://127.0.0.1:5555"
#define DENEB_PRINTSVC_COMMAND_URL "tcp://127.0.0.1:5556"
EOF
    cat > "$root/common/print/digital_factory_service.h" <<'EOF'
#ifdef DENEB_IMAGE_STORAGE
#define DENEB_DF_INIT "/etc/init.d/deneb-dfsvc"
#else
#define DENEB_DF_INIT "/etc/init.d/digitalfactory"
#endif
EOF
    cat > "$root/web/src/df_bridge.c" <<'EOF'
int enable_rc = system(DENEB_DF_INIT " enable >/dev/null 2>&1");
int start_rc = system(DENEB_DF_INIT " start >/dev/null 2>&1");
if (enable_rc == 0 && start_rc == 0)
    return 0;
remove(DF_PAIR_REQUEST_FILE);
return -1; /* digitalfactory-start-failed */
EOF
    echo 'uci -q get ultimaker.option.cluster_id' > "$root/dfsvc/init/digitalfactory.init"
    echo 'add_executable(deneb-ui src/main.c)' > "$root/ui/CMakeLists.txt"
    write_script "$root/ui/build-package.sh" <<'EOF'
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
    write_script "$root/tools/build-update-release.sh" <<'EOF'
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
    printf '%s\n' '#!/bin/sh' '# DENEB_COORDINATOR_DISABLED' > "$root/tools/deneb-python-runtime-inventory.sh"
    write_script "$root/tools/deneb-printsvc-release-gate-selftest.sh" <<'EOF'
rm -rf "$PACKAGE_STAGING"
DENEB_PACKAGE_VERSION_OVERRIDE="$PACKAGE_VERSION"
nightly_invalid_stock_summary
nightly_invalid_native_summary
EOF
    write_smoke_tools "$root/tools" .sh
    write_script "$root/tools/deneb-printsvc-smoke-selftest.sh" <<'EOF'
smoke_requires_physical_ack
smoke_rejects_physical_bundle
verify_rejects_missing_physical_safety
generated bounded Z active fixture
generated low-temperature preheat-abort fixture
generated bounded representative XYZ fixture
smoke_rejects_representative_without_all_axis_home
EOF
    write_script "$root/ui/installer/update.sh" <<'EOF'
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
/usr/bin/deneb-api digital-factory connect
/usr/bin/deneb-api digital-factory disconnect
EOF
    echo 'add_executable(deneb-api src/main.c src/df_bridge.c)' > "$root/web/CMakeLists.txt"
    cat > "$root/web/src/main.c" <<'EOF'
if (!strcmp(argv[1], "digital-factory"))
    return deneb_df_bridge_run("status", 3, 0, 0);
EOF
    cat > "$root/web/init/deneb-web.init" <<'EOF'
API_SOCK=/var/run/deneb-api.sock
/etc/init.d/deneb-api start
procd_open_instance web
EOF

    placeholder_files "$root" web/src/df_bridge.h dfsvc/src/main.c ui/src/main.c web/src/api_http.c \
        printsvc/init/deneb-printsvc.init web/init/deneb-api.init web/init/deneb-mdns.init
    placeholder_files "$root" ui/src/native_client.c ui/init/deneb-ui.init web/src/native_client.c printsvc/src/native_service.c
}

VALID="$TMP_DIR/valid"
write_valid_package "$VALID"
accept_fixture package --package-dir "$VALID" valid

VALID_SOURCE="$TMP_DIR/source-valid"
write_valid_source "$VALID_SOURCE"
accept_fixture source --source "$VALID_SOURCE"

reject_source() {
    reject_copy --source "$VALID_SOURCE" rejects_source_ "$@"
}

reject_package() {
    reject_copy --package-dir "$VALID" rejects_ "$@"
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

move_release_step_last() {
    file=tools/build-update-release.sh
    omit_lines "$file" "$1"
    grep -e "$1" "$template/$file" >> "$file"
}

# Change one release rule at a time so an earlier refusal cannot mask it.
reject_source missing_release_channel omit_lines tools/build-update-release.sh 'case "\$release_channel" in'
reject_source missing_wrapper_preflight omit_lines tools/build-update-release.sh \
    'Non-experimental release builds require --printsvc-stock-summary and --printsvc-native-summary'
reject_source missing_native_checksum omit_lines tools/build-update-release.sh 'write-package-checksum'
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
    '/etc/init.d/deneb-api restart' -e '/etc/init.d/deneb-web restart'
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
reject_package missing_prehome_gate omit_lines deneb-printsvc-smoke 'guarded_prehome' -e 'pre_physical_home'
reject_package missing_physical_plan omit_lines deneb-printsvc-smoke 'physical_safety_plan' \
    -e 'axes=\$axes required_home=\$required_home travel=\$travel stop_conditions=\$stop_conditions'
reject_package missing_safe_fixtures omit_lines deneb-printsvc-smoke \
    'write_active_fixture' -e 'write_preheat_abort_fixture' -e 'write_representative_fixture'
reject_package missing_abort_wait omit_lines deneb-printsvc-smoke \
    'wait_for_abort_idle' -e 'DENEB_PRINTSVC_SMOKE_ABORT_SETTLE_TIMEOUT'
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
expect_failure rejects_archive_driver_artifact --archive "$TMP_DIR/archive-bad.deneb"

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
write_script "$RUNTIME_SELFTEST_INIT/coordinator" executable <<'EOF'
# DENEB_COORDINATOR_DISABLED
exit 0
EOF
write_script "$RUNTIME_SELFTEST_BIN/wget" executable <<'EOF'
exit 1
EOF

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

expect_incomplete_scan() {
    capture_runtime_inventory
    grep -F "Inventory incomplete. Could not $1." "$TMP_DIR/runtime-inventory.out" >/dev/null
    if grep -Fq 'no live Python process found' "$TMP_DIR/runtime-inventory.out"; then
        echo "FAIL: runtime inventory reported absence with $RUNTIME_SELFTEST_PROC" >&2
        exit 1
    fi
}

RUNTIME_SELFTEST_PROC="$TMP_DIR/runtime-inventory-no-python"
write_runtime_process 201 "" Z 0 dead
write_runtime_process 202 "" I 2097152 kworker
capture_runtime_inventory
grep -F '| none | none | no live Python process found |' "$TMP_DIR/runtime-inventory.out" >/dev/null
write_runtime_process 203 "" S 0 unknown
expect_incomplete_scan 'inspect all live processes (1 unresolved)'
echo "PASS: runtime inventory distinguishes complete scans from unreadable processes"

RUNTIME_SELFTEST_PROC="$TMP_DIR/runtime-inventory-transition"
write_runtime_process 204 /usr/bin/dash S 0 python3 -
DENEB_TEST_READLINK="$(command -v readlink)"
export DENEB_TEST_READLINK
write_script "$RUNTIME_SELFTEST_BIN/readlink" executable <<'EOF'
target=$("$DENEB_TEST_READLINK" "$1") || exit 1
if [ "$target" = /usr/bin/dash ]; then
    ln -sfn /usr/bin/python3 "$1"
fi
printf '%s\n' "$target"
EOF
expect_incomplete_scan 'inspect all live processes (1 unresolved)'
echo "PASS: runtime inventory detects a live process switching executable"

RUNTIME_SELFTEST_PROC="$TMP_DIR/runtime-inventory-missing"
expect_incomplete_scan 'enumerate the process directory'
echo "PASS: runtime inventory detects an unavailable process directory"

RUNTIME_SELFTEST_PROC="$TMP_DIR/runtime-inventory-listing"
write_runtime_process 205 /usr/bin/python3 S 0 python3 -m compileall
DENEB_TEST_LS="$(command -v ls)"
export DENEB_TEST_LS
write_script "$RUNTIME_SELFTEST_BIN/ls" executable <<'EOF'
"$DENEB_TEST_LS" "$@" || exit $?
if [ "$#" -eq 2 ] && [ "$2" = "$DENEB_RUNTIME_INVENTORY_PROC_DIR" ]; then
    chmod a-r "$2"
fi
EOF
if ! capture_runtime_inventory; then
    chmod u+r "$RUNTIME_SELFTEST_PROC"
    exit 1
fi
chmod u+r "$RUNTIME_SELFTEST_PROC"
grep -E '^\| `205` \| .* stock startup work' "$TMP_DIR/runtime-inventory.out" >/dev/null
echo "PASS: runtime inventory uses the checked PID listing after directory read access changes"
echo "deneb-printsvc native audit selftest passed"
