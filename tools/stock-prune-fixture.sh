#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Source only the requested installer function. Run its file operations and
# init commands relative to a private tree, never the installer's main body.
load_prune() {
    unset CDPATH
    installer="$(dirname "$0")/../ui/installer/update.sh"
    fixture=$(mktemp -d)
    fixture=$(cd "$fixture" && pwd)
    trap 'rm -rf "$fixture"' EXIT
    trap 'exit 1' HUP INT TERM
    awk -v name="$1" '
        $0 == name "() {" { copy = 1 }
        /^[[:space:]]*#/ { next }
        copy {
            # Only allow the known roots, fixture suffixes and /dev/null.
            paths = $0
            gsub(/\/(rom\/)?etc\/init\.d\/compile_all|\/home\/cygnus(\/menu|\/__pycache__)?|\/dev\/null/, "", paths)
            gsub(/\$[{](menu_dir|DENEB_BACKUP_DIR)[}]\//, "", paths)
            if (paths ~ /\// || $0 ~ /\.\./) {
                print "unmapped installer path: " $0 > "/dev/stderr"
                exit 1
            }
            gsub(/\/(rom\/)?etc\/init\.d\/compile_all|\/home\/cygnus/, ".&")
            print
            if ($0 == "}") { complete = 1; exit }
        }
        END { if (!complete) exit 1 }
    ' "$installer" > "$fixture/prune.sh"
    cd "$fixture" || exit 1
    # shellcheck disable=SC1091
    . ./prune.sh
}

log() { printf '%s\n' "$*"; }
