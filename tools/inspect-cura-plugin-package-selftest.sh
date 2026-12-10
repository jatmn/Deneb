#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Self-test for tools/inspect-cura-plugin-package.sh: one accepted package
# layout and the layouts it must reject.

set -euo pipefail

repo_root=$(cd "$(dirname "$0")/.." && pwd)
inspect=$repo_root/tools/inspect-cura-plugin-package.sh
command -v zip >/dev/null 2>&1 || { printf 'zip is required\n' >&2; exit 1; }

work=$(mktemp -d "${TMPDIR:-/tmp}/cura-plugin-inspect-XXXXXX")
trap 'rm -rf "$work"' EXIT

plugin=files/plugins/DenebUM2CNetworkPrinting
definition=resources/definitions/deneb_ultimaker2_plus_connect.def.json
meta='{"package_id":"DenebUM2CNetworkPrinting","package_type":"plugin"}'

# write_zip NAME ENTRY BODY [ENTRY BODY]...
# Entry names are stored exactly as given, so a name with backslashes becomes
# one archive member whose name contains backslashes.
write_zip() {
    local name=$1 stage entry
    shift
    stage=$work/stage-$name
    mkdir -p "$stage"
    while [ "$#" -gt 0 ]; do
        entry=$1
        case "$entry" in
            */*) mkdir -p "$stage/${entry%/*}" ;;
        esac
        printf '%s' "$2" > "$stage/$entry"
        shift 2
    done
    (cd "$stage" && zip -q -r -D -X "$work/$name.curapackage" .)
}

expect_pass() {
    if ! bash "$inspect" "$work/$1.curapackage" > "$work/inspect.log" 2>&1; then
        cat "$work/inspect.log" >&2
        printf 'expected Cura package layout to pass: %s\n' "$1" >&2
        exit 1
    fi
}

expect_fail() {
    if bash "$inspect" "$work/$1.curapackage" > "$work/inspect.log" 2>&1; then
        printf 'expected Cura package layout to fail: %s\n' "$1" >&2
        exit 1
    fi
}

write_zip good \
    package.json "$meta" \
    "$plugin/__init__.py" init \
    "$plugin/plugin.json" '{}' \
    "$plugin/$definition" '{}'
expect_pass good

write_zip missing \
    package.json "$meta" \
    "$plugin/__init__.py" init \
    "$plugin/$definition" '{}'
expect_fail missing

write_zip cache \
    package.json "$meta" \
    "$plugin/__init__.py" init \
    "$plugin/plugin.json" '{}' \
    "$plugin/$definition" '{}' \
    "$plugin/__pycache__/x.pyc" cache
expect_fail cache

write_zip nested \
    package.json "$meta" \
    "$plugin/__init__.py" init \
    "$plugin/plugin.json" '{}' \
    "$plugin/$definition" '{}' \
    "$plugin/package.json" "$meta"
expect_fail nested

write_zip identity \
    package.json '{"package_id":"Other","package_type":"plugin"}' \
    "$plugin/__init__.py" init \
    "$plugin/plugin.json" '{}' \
    "$plugin/$definition" '{}'
expect_fail identity

write_zip slashes \
    package.json "$meta" \
    'files\plugins\DenebUM2CNetworkPrinting\__init__.py' init \
    'files\plugins\DenebUM2CNetworkPrinting\plugin.json' '{}' \
    'files\plugins\DenebUM2CNetworkPrinting\resources\definitions\deneb_ultimaker2_plus_connect.def.json' '{}'
expect_fail slashes

printf 'Cura package layout self-test: PASS\n'
