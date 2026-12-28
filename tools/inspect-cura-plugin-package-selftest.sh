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

# Each test supplies a package identity and the exact payload members.
# Backslashes in an entry name must survive as literal bytes.
check_layout() {
    local expected=$1 name=$2 metadata=$3 stage entry
    shift 3
    stage=$work/stage-$name
    mkdir -p "$stage"
    printf '%s' "$metadata" > "$stage/package.json"
    while [ "$#" -gt 0 ]; do
        entry=$1
        case "$entry" in
            */*) mkdir -p "$stage/${entry%/*}" ;;
        esac
        printf '%s' "$2" > "$stage/$entry"
        shift 2
    done
    (cd "$stage" && zip -q -r -D -X "$work/$name.curapackage" .)
    local result=pass
    bash "$inspect" "$work/$name.curapackage" > "$work/inspect.log" 2>&1 || result=fail
    if [[ $result != "$expected" ]]; then
        if [[ $result == fail ]]; then cat "$work/inspect.log" >&2; fi
        printf 'expected Cura package layout to %s: %s\n' "$expected" "$name" >&2
        exit 1
    fi
}

payload=(
    "$plugin/__init__.py" init
    "$plugin/plugin.json" '{}'
    "$plugin/$definition" '{}'
)
check_layout pass good "$meta" "${payload[@]}"
check_layout fail missing "$meta" "$plugin/__init__.py" init "$plugin/$definition" '{}'
check_layout fail cache "$meta" "${payload[@]}" "$plugin/__pycache__/x.pyc" cache
check_layout fail nested "$meta" "${payload[@]}" "$plugin/package.json" "$meta"
check_layout fail identity '{"package_id":"Other","package_type":"plugin"}' "${payload[@]}"
check_layout fail slashes "$meta" \
    'files\plugins\DenebUM2CNetworkPrinting\__init__.py' init \
    'files\plugins\DenebUM2CNetworkPrinting\plugin.json' '{}' \
    'files\plugins\DenebUM2CNetworkPrinting\resources\definitions\deneb_ultimaker2_plus_connect.def.json' '{}'

printf 'Cura package layout self-test: PASS\n'
