#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Build dist/DenebUM2CNetworkPrinting.curapackage from the Cura plugin source.
#
# usage: tools/build-cura-plugin.sh

set -euo pipefail

die() {
    printf '%s\n' "$*" >&2
    exit 1
}

repo_root=$(cd "$(dirname "$0")/.." && pwd)
plugin_id=DenebUM2CNetworkPrinting
plugin_source=$repo_root/cura/plugins/$plugin_id
package_json=$plugin_source/package.json
dist_dir=$repo_root/dist
stage_dir=$dist_dir/cura-plugin-stage
package_path=$dist_dir/$plugin_id.curapackage

command -v zip >/dev/null 2>&1 || die "zip is required to build the Cura package"
[ -f "$package_json" ] || die "Missing package metadata: $package_json"

case "$(tr -d '[:space:]' < "$package_json")" in
    *"\"package_id\":\"$plugin_id\""*) ;;
    *) die "package_id in $package_json must match plugin id '$plugin_id'" ;;
esac

staged_plugin_dir=$stage_dir/files/plugins/$plugin_id
rm -rf "$stage_dir"
mkdir -p "$staged_plugin_dir"

cp "$package_json" "$stage_dir/package.json"
(cd "$plugin_source" && find . -mindepth 1 -maxdepth 1 \
    ! -name package.json ! -name __pycache__ -exec cp -R {} "$staged_plugin_dir/" \;)
rm -f "$staged_plugin_dir/package.json"

rm -f "$package_path" "$dist_dir/$plugin_id.zip"
# -D stores no directory entries and -X no extra file attributes.
(cd "$stage_dir" && zip -q -r -D -X "$package_path" .)
rm -rf "$stage_dir"

printf 'Cura package: %s\n' "$package_path"
