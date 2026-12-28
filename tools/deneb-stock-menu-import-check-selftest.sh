#!/bin/sh
# SPDX-License-Identifier: MPL-2.0

set -eu

script_dir=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)
fixture=$(mktemp -d "${TMPDIR:-/tmp}/deneb-stock-menu-import-check.XXXXXX")
trap 'rm -rf -- "$fixture"' EXIT
trap 'exit 1' HUP INT TERM

run_check() {
    if ! output=$(bash "$script_dir/deneb-stock-menu-import-check.sh" --repo-root "$1" 2>&1); then
        printf 'Scanner failed for %s\n%s\n' "$1" "$output" >&2
        exit 1
    fi
    shift
    for line in "$@" '=== Check complete ==='; do
        if ! printf '%s\n' "$output" | grep -Fxq -- "$line"; then
            printf 'Missing output line: %s\n%s\n' "$line" "$output" >&2
            exit 1
        fi
    done
}

for root in "$fixture/Stock workspace" "$fixture/Stock [6.6]" "$fixture/Stock\workspace"; do
    stock="$root/rootfs/home/cygnus"
    mkdir -p "$stock/coordinator" "$stock/menu"
    printf '%s\n' 'from cygnus.menu.menu_settings import MACHINE_CONFIG' > "$stock/coordinator/stock consumer.py"
    printf '%s\n' 'from cygnus.menu.menu_settings import MAX_NUMBER_LVGL_OBJECT' > "$stock/menu/screen.py"

    run_check "$root" \
        '  SURVIVING: coordinator/stock consumer.py' \
        '  PRUNED-UI: menu/screen.py' \
        '  INFO: Constant still required by surviving services: menu_settings.MACHINE_CONFIG' \
        '  INFO: Constant only used by pruned UI (candidate for future removal): menu_settings.MAX_NUMBER_LVGL_OBJECT' \
        '    - MACHINE_CONFIG'
done

root="$fixture/Stock workspace"
stock="$root/rootfs/home/cygnus"
rm -- "$stock/coordinator/stock consumer.py"
run_check "$root" \
    '  WARNING: No surviving import of menu_settings constants found.' \
    '  INFO: Constant only used by pruned UI (candidate for future removal): menu_settings.MAX_NUMBER_LVGL_OBJECT' \
    '    (none — retained for defensive/import-chain compatibility)'

rm -- "$stock/menu/screen.py"
printf '%s\n' 'from cygnus.menu.menu_settings import MACHINE_CONFIG' > "$stock/coordinator/stock consumer.py"
run_check "$root" \
    '  INFO: Constant still required by surviving services: menu_settings.MACHINE_CONFIG' \
    '    - MACHINE_CONFIG'

printf '%s\n' 'Stock menu import check selftest passed.'
