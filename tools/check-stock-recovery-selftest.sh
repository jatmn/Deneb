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
printf abc > "$tmp/data"
cp "$tmp/data" "$tmp/omega2.bin"
tar -C "$tmp" -czf "$tmp/test.img" ./omega2.bin
outer=$(sha256sum < "$tmp/test.img")
fixture=("$tmp" "$(stat -c %s "$tmp/test.img")" "${outer%% *}" 3 "$sha")
ram=("${fixture[@]}" 352441c2 "$tmp/test.img" "$tmp/data")
verify_archive "${ram[@]}" 3 352441c2 "$sha"
verify_archive "${ram[@]}" 0x3 0x352441C2 "${sha^^}"
# Change only the expected archive digest. The member and its CRC still match.
bad_digest=("${fixture[@]}")
bad_digest[2]=$(printf '%064d' 0)
reject verify_archive "${bad_digest[@]}" 352441c2 "$tmp/test.img"
# Exercise the optional RAM comparison through the full verifier.
# Kernel digests alone, an empty count and the previous load's size all fail.
reject verify_archive "${ram[@]}" 352441c2 "$sha"
reject verify_archive "${ram[@]}" '' 352441c2 "$sha"
reject verify_archive "${ram[@]}" a0f501 352441c2 "$sha"
reject verify_archive "${ram[@]}" 4 352441c2 "$sha"
reject verify_archive "${ram[@]}" 3 352441c3 "$sha"
# A matching length and CRC alone must never suffice.
reject verify_archive "${ram[@]}" 3 352441c2
reject verify_archive "${ram[@]}" 3 352441c2 "0${sha:1}"
reject verify_archive "${ram[@]}" 3 352441c2 "${sha:1}"
reject verify_archive "${ram[@]}" 3 352441c2 "${sha}0"
reject verify_archive "${ram[@]}" 3 352441c2 "$sha" extra
reject verify_archive "${fixture[@]}" 352441c3 "$tmp/test.img"
reject verify_archive "${fixture[@]}" 352441c2 "$tmp/test.img" "$tmp/test.img"
cp "$tmp/data" "$tmp/abc"
ln -s abc "$tmp/link"
reject check_file "$tmp/link" 3 "$sha"
reject bash "$here/check-stock-recovery.sh" "$tmp/data"
truncate -s 21263973 "$tmp/data"
reject bash "$here/check-stock-recovery.sh" "$tmp/data"
check_ram 0x14400B3 458213e4 "$sha" 14400b3 458213e4 "$sha"
reject check_ram 14400b2 458213e4 "$sha" 14400b3 458213e4 "$sha"
reject check_ram 14400b3 458213e "$sha" 14400b3 458213e4 "$sha"
reject check_ram 14400b3 458213e5 "$sha" 14400b3 458213e4 "$sha"
reject check_ram 14400b3 '458213e4extra' "$sha" 14400b3 458213e4 "$sha"
echo 'PASS: recovery file and exact CRC-32 and SHA-256 checks'
