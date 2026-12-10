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
package_path=$dist_dir/$plugin_id.curapackage

command -v zip >/dev/null 2>&1 || die "zip is required to build the Cura package"
[ -f "$package_json" ] || die "Missing package metadata: $package_json"

# The top-level package_id line, without its indentation. The first key line
# of the file sets the top-level indentation, so a nested key is not read.
package_id_line=$(awk '
    /^[ \t]*"/ {
        match($0, /^[ \t]*/)
        if (!seen) { indent = RLENGTH; seen = 1 }
        if (RLENGTH == indent && $0 ~ /^[ \t]*"package_id"[ \t]*:/) {
            sub(/^[ \t]*/, "")
            sub(/[ \t\r]*$/, "")
            print
        }
    }' "$package_json")
case "$package_id_line" in
    "\"package_id\": \"$plugin_id\","|"\"package_id\": \"$plugin_id\"") ;;
    *) die "package_id in $package_json must match plugin id '$plugin_id'" ;;
esac

# Each run stages and zips under its own name, and the finished archive is
# renamed into place: a failed or concurrent build leaves the last good
# package alone.
mkdir -p "$dist_dir"
stage_dir=$(mktemp -d "$dist_dir/cura-plugin-stage.XXXXXX")
staged_package=$stage_dir.curapackage
trap 'rm -rf "$stage_dir" "$staged_package"' EXIT
staged_plugin_dir=$stage_dir/files/plugins/$plugin_id
mkdir -p "$staged_plugin_dir"

cp "$package_json" "$stage_dir/package.json"
(cd "$plugin_source" && find . -mindepth 1 -maxdepth 1 \
    ! -name package.json ! -name __pycache__ -exec cp -R {} "$staged_plugin_dir/" \;)
rm -f "$staged_plugin_dir/package.json"

# -D stores no directory entries and -X no extra file attributes.
(cd "$stage_dir" && zip -q -r -D -X "$staged_package" .)
mv -f "$staged_package" "$package_path"

printf 'Cura package: %s\n' "$package_path"
