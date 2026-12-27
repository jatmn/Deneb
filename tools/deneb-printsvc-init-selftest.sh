#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# Shell-only static checks for native print-service init handoff scripts.

set -eu

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="${DENEB_REPO_ROOT:-$(cd "${SCRIPT_DIR}/.." && pwd)}"
INSTALLED_INIT_DIR="${DENEB_INSTALLED_INIT_DIR:-/etc/init.d}"
DEFAULT_PRINTSVC_INIT="${REPO_ROOT}/printsvc/init/deneb-printsvc.init"
DEFAULT_INSTALLER="${REPO_ROOT}/ui/installer/update.sh"
INSTALLED_PRINTSVC_INIT="${INSTALLED_INIT_DIR}/deneb-printsvc"
INSTALLED_PRINTSERVER_INIT="${INSTALLED_INIT_DIR}/printserver"

if [ -n "${DENEB_PRINTSVC_INIT:-}" ]; then
    PRINTSVC_INIT="$DENEB_PRINTSVC_INIT"
elif [ -f "$DEFAULT_PRINTSVC_INIT" ]; then
    PRINTSVC_INIT="$DEFAULT_PRINTSVC_INIT"
else
    PRINTSVC_INIT="$INSTALLED_PRINTSVC_INIT"
fi

if [ -n "${DENEB_INSTALLER:-}" ]; then
    INSTALLER="$DENEB_INSTALLER"
    INSTALLER_REQUIRED=1
elif [ -f "$DEFAULT_INSTALLER" ]; then
    INSTALLER="$DEFAULT_INSTALLER"
    INSTALLER_REQUIRED=1
else
    INSTALLER=""
    INSTALLER_REQUIRED=0
fi

if [ -n "${DENEB_PRINTSERVER_INIT:-}" ]; then
    PRINTSERVER_INIT="$DENEB_PRINTSERVER_INIT"
elif [ -f "$INSTALLED_PRINTSERVER_INIT" ]; then
    PRINTSERVER_INIT="$INSTALLED_PRINTSERVER_INIT"
else
    PRINTSERVER_INIT=""
fi
TMP_DIR="${TMPDIR:-/tmp}/deneb-printsvc-init-selftest.$$"

failures=0

fail() {
    echo "FAIL: $*" >&2
    failures=$((failures + 1))
}

cleanup() {
    rm -rf "$TMP_DIR"
}

trap cleanup EXIT HUP INT TERM
mkdir -p "$TMP_DIR"

pass() {
    echo "PASS: $*"
}

check() {
    label=$1
    shift
    if "$@"; then
        pass "$label"
    else
        fail "$label"
    fi
}

require_file() {
    check "$2" test -f "$1"
}

require_pattern() {
    check "$3" grep -Eq "$2" "$1"
}

reject_pattern() {
    if grep -Eq "$2" "$1"; then
        fail "$3"
    elif [ "$?" -eq 1 ]; then
        pass "$3"
    else
        fail "could not check $1 for $2"
    fi
}

require_order() {
    check "$4" awk -v first="$2" -v second="$3" '
        $0 ~ first && first_line == 0 { first_line = NR }
        $0 ~ second && first_line > 0 && NR > first_line { found = 1; exit }
        END { exit found ? 0 : 1 }
    ' "$1"
}

require_pattern_count() {
    count=$(grep -Ec "$2" "$1") || count=0
    check "$4" test "$count" -ge "$3"
}

check_installer_shim() {
    service=$1
    generated="$TMP_DIR/$service.generated"
    # Match the literal quoted heredoc opener for this service in update.sh.
    if awk -v service="$service" '
        BEGIN { opener = "cat > \"${" service "_init}\" <<\047EOF\047" }
        index($0, opener) { in_shim = 1; next }
        in_shim && /^EOF$/ { found = 1; exit }
        in_shim { print }
        END { exit found ? 0 : 1 }
    ' "$INSTALLER" > "$generated"; then
        pass "installer $service shim heredoc extracted"
        "$2" "$generated" "installer-generated $service shim"
    else
        fail "installer $service shim heredoc extracted"
    fi
}

check_stock_cleanup() {
    require_pattern "$1" '/home/cygnus/marlindriver/print_service\.py' \
        "$2 targets exact stock print_service.py path"
    require_pattern "$1" 'rm -f /var/run/printserver\.pid' \
        "$2 clears stale printserver pid"
}

check_coordinator_disabled_shim() {
    file="$1"
    prefix="$2"

    require_pattern "$file" 'DENEB_COORDINATOR_DISABLED' \
        "$prefix marks stock coordinator disabled"
    require_pattern "$file" 'EXTRA_COMMANDS="restore_stock enable_manual_stock"' \
        "$prefix exposes restore command"
    require_pattern "$file" 'start\(\)' \
        "$prefix defines start command"
    require_pattern "$file" 'stock coordinator disabled by Deneb' \
        "$prefix start does not launch stock coordinator"
    require_pattern "$file" 'restore_stock\(\)' \
        "$prefix defines stock restore command"
    require_pattern "$file" 'cp "\$\{STOCK_COORDINATOR_INIT\}" /etc/init\.d/coordinator' \
        "$prefix restores backed-up stock init"
    require_pattern "$file" '/etc/init\.d/coordinator start' \
        "$prefix starts restored stock init"
}

check_printserver_shim() {
    file="$1"
    prefix="$2"

    require_pattern "$file" 'DENEB_PRINTSERVER_NATIVE_GATE' \
        "$prefix has native gate marker"
    require_pattern "$file" 'stop_stock_print_service\(\)' \
        "$prefix has cleanup helper"
    check_stock_cleanup "$file" "$prefix"
    require_pattern_count "$file" 'stop_stock_print_service' 3 \
        "$prefix has cleanup helper plus start/stop calls"
    require_order "$file" 'logger -t deneb-printserver "native deneb-printsvc owns the print backend"' '^[[:space:]]*stop_stock_print_service$' \
        "$prefix cleans stock service during start"
    require_order "$file" 'rm -f /var/run/printserver\.pid' '^[[:space:]]*stop_stock_print_service$' \
        "$prefix cleans stock service during stop"
    reject_pattern "$file" '/usr/bin/python3|python3 ' \
        "$prefix does not launch Python"
}

require_file "$PRINTSVC_INIT" "native printsvc init exists"
if [ "$INSTALLER_REQUIRED" -eq 1 ]; then
    require_file "$INSTALLER" "installer script exists"
else
    pass "installer script skipped for installed runtime selftest"
fi

if [ "$failures" -eq 0 ]; then
    require_pattern "$PRINTSVC_INIT" 'stop_stock_print_service\(\)' \
        "native init has explicit stock service cleanup helper"
    require_pattern "$PRINTSVC_INIT" '/etc/init\.d/printserver stop' \
        "native init stops stock printserver"
    check_stock_cleanup "$PRINTSVC_INIT" "native init"
    require_pattern "$PRINTSVC_INIT" '^[[:space:]]*stop_stock_print_service$' \
        "native init invokes stock cleanup"
    require_pattern_count "$PRINTSVC_INIT" 'stop_stock_print_service' 2 \
        "native init has cleanup helper plus startup call"
    require_order "$PRINTSVC_INIT" '/etc/init\.d/printserver stop' '^[[:space:]]*stop_stock_print_service$' \
        "native init runs stock cleanup after stopping printserver"
    require_order "$PRINTSVC_INIT" '^[[:space:]]*stop_stock_print_service$' 'procd_open_instance' \
        "native init runs stock cleanup before native procd start"
    reject_pattern "$PRINTSVC_INIT" '/usr/bin/python3|python3 ' \
        "native init does not launch Python"

    if [ "$INSTALLER_REQUIRED" -eq 1 ]; then
        require_pattern "$INSTALLER" 'DENEB_PRINTSERVER_NATIVE_GATE' \
            "installer writes native printserver gate shim"
        require_pattern "$INSTALLER" 'stop_stock_print_service\(\)' \
            "installer shim has explicit stock service cleanup helper"
        check_stock_cleanup "$INSTALLER" "installer shim"
        require_pattern "$INSTALLER" 'native deneb-printsvc owns the print backend' \
            "installer shim declares native ownership"
        require_pattern_count "$INSTALLER" 'stop_stock_print_service' 3 \
            "installer shim has cleanup helper plus start/stop calls"
        require_order "$INSTALLER" 'logger -t deneb-printserver "native deneb-printsvc owns the print backend"' '^[[:space:]]*stop_stock_print_service$' \
            "installer shim cleans stock service during printserver start"
        require_order "$INSTALLER" 'rm -f /var/run/printserver\.pid' '^[[:space:]]*stop_stock_print_service$' \
            "installer shim cleans stock service during printserver stop"
        reject_pattern "$INSTALLER" '/usr/bin/python3 /home/cygnus/marlindriver/print_service\.py' \
            "installer does not launch stock print_service.py"
        require_pattern "$INSTALLER" 'manifest\.txt' \
            "installer requires package manifest"
        require_pattern "$INSTALLER" 'native_printsvc: experimental' \
            "installer checks native printsvc manifest status"
        require_pattern "$INSTALLER" 'native_printsvc_release_gate: non-experimental packages require verified stock/native smoke summaries with strict resource reduction' \
            "installer checks native printsvc release gate"
        require_pattern "$INSTALLER" 'cp /tmp/update/manifest\.txt /etc/deneb/manifest\.txt' \
            "installer preserves package manifest"
        require_pattern "$INSTALLER" 'deneb-printsvc-native-audit --package-dir /tmp/update' \
            "installer runs packaged de-Python audit"
        require_pattern "$INSTALLER" '/tmp/update/deneb-printsvc-native-audit-selftest >' \
            "installer runs staged native audit selftest"
        require_pattern "$INSTALLER" '/tmp/update/deneb-printsvc-init-selftest >' \
            "installer runs staged init handoff selftest"

        check_installer_shim printserver check_printserver_shim
        check_installer_shim coordinator check_coordinator_disabled_shim
    fi

    if [ -n "$PRINTSERVER_INIT" ]; then
        require_file "$PRINTSERVER_INIT" "generated printserver shim exists"
        if [ -f "$PRINTSERVER_INIT" ]; then
            check_printserver_shim "$PRINTSERVER_INIT" "generated printserver shim"
        fi
    fi
fi

if [ "$failures" -ne 0 ]; then
    echo "$failures init selftest failure(s)" >&2
    exit 1
fi

echo "deneb-printsvc init selftest passed"
