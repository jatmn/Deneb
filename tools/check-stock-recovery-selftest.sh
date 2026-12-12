#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/check-stock-recovery.sh
source "$here/check-stock-recovery.sh"
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
reject() {
    if ( "$@" ) 2>/dev/null; then fail "accepted invalid input to $1"; fi
}
printf abc > "$tmp/data"
sha=ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad
check_file "$tmp/data" 3 "$sha"
reject check_file "$tmp/data" 4 "$sha"
printf abd > "$tmp/data"
reject check_file "$tmp/data" 3 "$sha"
ln -s data "$tmp/link"
reject check_file "$tmp/link" 3 "$sha"
reject bash "$here/check-stock-recovery.sh" "$tmp/data"
truncate -s 21263973 "$tmp/data"
reject bash "$here/check-stock-recovery.sh" "$tmp/data"
check_ram 0x14400B3 458213e4
reject check_ram 14400b2 458213e4
reject check_ram 14400b3 458213e
reject check_ram 14400b3 458213e5
reject check_ram 14400b3 '458213e4extra'
echo 'PASS: recovery file and exact CRC checks'
