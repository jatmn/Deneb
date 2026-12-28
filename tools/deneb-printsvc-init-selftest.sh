#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
#
# Shell-only static checks for native print-service init handoff scripts.

set -eu

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="${DENEB_REPO_ROOT:-$(cd "${SCRIPT_DIR}/.." && pwd)}"
INSTALLED_INIT_DIR="${DENEB_INSTALLED_INIT_DIR:-/etc/init.d}"
# Explicit paths must be checked even when absent. Auto-detection
# prefers the checkout, then checks the installed service scripts.
PRINTSVC_INIT="${DENEB_PRINTSVC_INIT:-}"
INSTALLER="${DENEB_INSTALLER:-}"
PRINTSERVER_INIT="${DENEB_PRINTSERVER_INIT:-}"
if [ -z "$PRINTSVC_INIT" ]; then
    PRINTSVC_INIT="$REPO_ROOT/printsvc/init/deneb-printsvc.init"
    [ -f "$PRINTSVC_INIT" ] || PRINTSVC_INIT="$INSTALLED_INIT_DIR/deneb-printsvc"
fi
if [ -z "$INSTALLER" ] && [ -f "$REPO_ROOT/ui/installer/update.sh" ]; then
    INSTALLER="$REPO_ROOT/ui/installer/update.sh"
fi
if [ -z "$PRINTSERVER_INIT" ] && [ -f "$INSTALLED_INIT_DIR/printserver" ]; then
    PRINTSERVER_INIT="$INSTALLED_INIT_DIR/printserver"
fi
TMP_DIR="${TMPDIR:-/tmp}/deneb-printsvc-init-selftest.$$"

failures=0

fail() {
    echo "FAIL: $*" >&2
    failures=$((failures + 1))
}

trap 'rm -rf "$TMP_DIR"' EXIT HUP INT TERM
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

# Give every pattern its own result, including after an earlier failure.
require_patterns() {
    source_file=$1
    subject=$2
    shift 2
    while [ "$#" -gt 0 ]; do
        check "$subject $2" grep -Eq "$1" "$source_file"
        shift 2
    done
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

require_commands() {
    # Probe through each brace, excluding any following commands. An inner
    # brace leaves the function incomplete, while a trailing && can hide its end.
    if awk -v first="$2" -v second="$3" -v action="${5:-}" -v order="${6:-ordered}" '
        function syntax(text,    shell) {
            shell = "sh -n 2>/dev/null"
            print text | shell
            return close(shell)
        }
        # Two consecutive "then" keywords cannot start a command. Inside a
        # string, here-document or argument list they are just more text.
        function command(pattern,    pos) {
            if (!match(line, pattern) || RSTART > length(lines[n])) return 0
            pos = start + RSTART - 1
            return syntax(substr(script, 1, pos) "then then " substr(script, pos + 1)) == invalid
        }
        { lines[NR] = $0; script = script $0 ORS }
        END {
            invalid = syntax("then then")
            if (!invalid || syntax(script)) exit 1
            header = "^[[:space:]]*" action "[[:space:]]*[(][[:space:]]*[)]"
            for (n = 1; n <= NR; n++) {
                start = offset
                line = lines[n]
                offset += length(line) + 1
                if (action && !body && !command(header)) continue
                # Fold only simple argument continuations for matching.
                # Syntax probes always see the original physical lines.
                for (j = n; j < NR && line ~ /^([^#\047\\]|\\.|\047[^\047]*\047)*\\$/; )
                    line = substr(line, 1, length(line) - 1) lines[++j]
                if (!seen && command(first)) seen = n
                if ((order == "either" || (seen && n > seen)) && command(second)) found = 1
                if (!action) continue
                rest = lines[n]
                while ((brace = index(rest, "}")) != 0) {
                    body = body substr(rest, 1, brace)
                    if (!syntax(body)) exit !(seen && found)
                    rest = substr(rest, brace + 1)
                }
                body = body rest ORS
            }
            exit action || !seen || !found
        }
    ' "$1"; then
        pass "$4"
    else
        fail "$4"
    fi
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

# BusyBox awk processes backslash escapes in -v arguments. Use [.] for literal dots.
# Probe the command utility itself when it invokes an external program.
invoke='(command[[:space:]]+(-p[[:space:]]+)?(--[[:space:]]+)?)?'
arg_end='([[:space:];&|<>]|$)'
pid_removal='^[[:space:]]*([{][[:space:]]+)*rm[[:space:]]+-f[[:space:]]+/var/run/printserver[.]pid'"$arg_end"
cleanup_call='^[[:space:]]*stop_stock_print_service$'

check_stock_helper() {
    driver='/home/cygnus/marlindriver/print_service[.]py'
    filter='^[[:space:]]*(ps[^#|]*[|][[:space:]]*)?grep[[:space:]]+(-[^[:space:]#]+[[:space:]]+)*'
    require_commands "$1" "$filter('$driver'|\"$driver\"|$driver)$arg_end" "$pid_removal" \
        "$2 cleanup helper targets exact stock print_service.py path and clears stale printserver pid" \
        stop_stock_print_service either
}

check_coordinator_disabled_shim() {
    require_patterns "$1" "$2" \
        'DENEB_COORDINATOR_DISABLED' "marks stock coordinator disabled" \
        'EXTRA_COMMANDS="restore_stock enable_manual_stock"' "exposes restore command" \
        'start\(\)' "defines start command" \
        'stock coordinator disabled by Deneb' "start does not launch stock coordinator" \
        'restore_stock\(\)' "defines stock restore command" \
        'cp "\$\{STOCK_COORDINATOR_INIT\}" /etc/init\.d/coordinator' "restores backed-up stock init" \
        '/etc/init\.d/coordinator start' "starts restored stock init"
}

check_printserver_shim() {
    file="$1"
    prefix="$2"

    require_patterns "$file" "$prefix" 'DENEB_PRINTSERVER_NATIVE_GATE' "has native gate marker"
    check_stock_helper "$file" "$prefix"
    count=$(grep -c 'stop_stock_print_service' "$file") || count=0
    check "$prefix has cleanup helper plus start/stop calls" test "$count" -ge 3
    require_commands "$file" "$invoke"'(/(usr/)?s?bin/)?logger -t deneb-printserver "native deneb-printsvc owns the print backend"' "$cleanup_call" \
        "$prefix cleans stock service during start" start
    require_commands "$file" "$pid_removal" "$cleanup_call" \
        "$prefix cleans stock service during stop after removing the stale printserver pid" stop
    reject_pattern "$file" '/usr/bin/python3|python3 ' \
        "$prefix does not launch Python"
}

require_file "$PRINTSVC_INIT" "native printsvc init exists"
if [ -n "$INSTALLER" ]; then
    require_file "$INSTALLER" "installer script exists"
else
    pass "installer script skipped for installed runtime selftest"
fi

if [ "$failures" -eq 0 ]; then
    check_stock_helper "$PRINTSVC_INIT" "native init"
    require_commands "$PRINTSVC_INIT" "$invoke"'/etc/init[.]d/printserver stop' "$cleanup_call" \
        "native init runs stock cleanup after stopping printserver"
    require_commands "$PRINTSVC_INIT" "$cleanup_call" 'procd_open_instance' \
        "native init runs stock cleanup before native procd start"
    reject_pattern "$PRINTSVC_INIT" '/usr/bin/python3|python3 ' \
        "native init does not launch Python"

    if [ -n "$INSTALLER" ]; then
        reject_pattern "$INSTALLER" '/usr/bin/python3 /home/cygnus/marlindriver/print_service\.py' \
            "installer does not launch stock print_service.py"
        require_patterns "$INSTALLER" installer \
            'manifest\.txt' "requires package manifest" \
            'native_printsvc: experimental' "checks native printsvc manifest status" \
            'native_printsvc_release_gate: non-experimental packages require verified stock/native smoke summaries with strict resource reduction' "checks native printsvc release gate" \
            'cp /tmp/update/manifest\.txt /etc/deneb/manifest\.txt' "preserves package manifest" \
            'deneb-printsvc-native-audit --package-dir /tmp/update' "runs packaged de-Python audit" \
            '/tmp/update/deneb-printsvc-native-audit-selftest >' "runs staged native audit selftest" \
            '/tmp/update/deneb-printsvc-init-selftest >' "runs staged init handoff selftest"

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
