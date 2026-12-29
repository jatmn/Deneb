#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/check-stock-recovery.sh
source "$here/check-stock-recovery.sh"
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
# Distinguish missing fields (usage) from malformed data and execution errors.
reject() {
    local status=0 expected=$1 reason=$2
    shift 2
    ( "$@" ) 2>"$tmp/error" || status=$?
    if [[ $status != "$expected" ]] || ! grep -Fq -- "$reason" "$tmp/error"; then
        cat "$tmp/error" >&2
        fail "expected exit $expected with $reason (got $status) from: $*"
    fi
}
printf abc > "$tmp/data"
sha=ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad
check_file "$tmp/data" 3 "$sha"
reject 1 'wrong file length' check_file "$tmp/data" 4 "$sha"
printf abd > "$tmp/data"
reject 1 'SHA-256 mismatch' check_file "$tmp/data" 3 "$sha"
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
reject 1 'SHA-256 mismatch' verify_archive "${bad_digest[@]}" 352441c2 "$tmp/test.img"
reject_ram() { reject "$1" "$2" verify_archive "${ram[@]}" "${@:3}"; }
reject_ram 2 'usage:' 352441c2 "$sha"
reject_ram 2 'usage:' 3 352441c2
reject_ram 2 'usage:' 3 352441c2 "$sha" extra
# The archive and staged file precede all three RAM fields in these cases.
for bytes in '' a0f501 4; do
    reject_ram 1 'exact full-length RAM CRC' "$bytes" 352441c2 "$sha"
done
reject_ram 1 'exact full-length RAM CRC' 3 352441c3 "$sha"
for digest in "0${sha:1}" "${sha:1}" "${sha}0"; do
    reject_ram 1 'RAM SHA-256 mismatch' 3 352441c2 "$digest"
done
reject 1 'payload length or CRC-32 differs' verify_archive "${fixture[@]}" 352441c3 "$tmp/test.img"
reject 1 'wrong file length' verify_archive "${fixture[@]}" 352441c2 "$tmp/test.img" "$tmp/test.img"
cp "$tmp/data" "$tmp/abc"
ln -s abc "$tmp/link"
reject 1 'expected a regular file' check_file "$tmp/link" 3 "$sha"
reject 1 'wrong file length' bash "$here/check-stock-recovery.sh" "$tmp/data"
truncate -s 21263973 "$tmp/data"
reject 1 'SHA-256 mismatch' bash "$here/check-stock-recovery.sh" "$tmp/data"
check_ram 0x14400B3 458213e4 "$sha" 14400b3 458213e4 "$sha"
reject 1 'exact full-length RAM CRC' check_ram 14400b2 458213e4 "$sha" 14400b3 458213e4 "$sha"
for crc in 458213e 458213e5 458213e4extra; do
    reject 1 'exact full-length RAM CRC' check_ram 14400b3 "$crc" "$sha" 14400b3 458213e4 "$sha"
done
echo 'PASS: recovery file and exact CRC-32 and SHA-256 checks'

# A synthetic stock payload, with markers on both sides of the overlay
# boundary. Never use or retain any printer data in this test.
cd "$tmp"
put_byte() { dd of="$1" bs=1 count=1 seek="$2" conv=notrunc status=none <<< "$3"; }
restore_byte() { dd if="$1" of="$2" bs=1 count=1 skip="$3" seek="$3" conv=notrunc status=none; }
truncate -s 21233843 omega2.bin
put_byte omega2.bin 21233663 K
put_byte omega2.bin 21233664 T
put_byte omega2.bin 21233842 Z
tar -czf stock.img ./omega2.bin
outer=$(sha256sum < stock.img)
raw=$(sha256sum < omega2.bin)
stock=("$tmp" "$(stat -c %s stock.img)" "${outer%% *}" 21233843 "${raw%% *}" "$(crc32 omega2.bin)")
flash=("${stock[@]}" --compare-flash stock.img before.bin after.bin)
preboot=("${stock[@]}" --compare-preboot stock.img before.bin after.bin)
truncate -s 33554432 before.bin after.bin
dd if=omega2.bin of=after.bin bs=65536 seek=5 conv=notrunc status=none
put_byte after.bin $((0x1490000)) O
put_byte after.bin $((0x1f80000 - 1)) V
verify_archive "${flash[@]}" > log
[[ $(tail -n1 log) == 'prefix=changed_to_stock Previous firmware prefix differed. Boot unverified.' ]]
cp after.bin before.bin
put_byte before.bin $((0x1490000)) B
verify_archive "${flash[@]}" > log
[[ $(tail -n1 log) == 'prefix=unchanged Stock already matched. No write shown.' ]]

compare=(compare_flash "$tmp" before.bin after.bin)
sequence=("${compare[@]}" --compare-sequence stock preboot.bin)
reject_both() {
    reject 1 "$1" "${compare[@]}" --compare-flash
    reject 1 "${2:-$1}" "${compare[@]}" --compare-preboot
}
reject_sequence() {
    reject 1 "$1" "${sequence[@]}" > log
    if grep -Eq 'trailer=|payload=' log; then fail 'reported a rejected sequence'; fi
}

# Only the overlapping trailer differs from the before dump. A byte just
# beyond the payload also changes, outside either comparison's scope.
put_byte after.bin $((0x1490000)) T
put_byte after.bin $((0x1490000 + 179)) P
verify_archive "${preboot[@]}" > log
grep -Fxq 'Protected regions unchanged. All 21233843 payload bytes match stock. Capture time unverified.' log
trailer_only='payload=trailer_only Stock prefix already matched. Payload changes confined to the 179-byte trailer. Boot unverified.'
[[ $(tail -n1 log) == "$trailer_only" ]]
put_byte before.bin $((0x1490000)) T
verify_archive "${preboot[@]}" > log
[[ $(tail -n1 log) == 'payload=unchanged Stock already matched. No write shown.' ]]

# Changing only the last trailer byte leaves the stock prefix intact.
put_byte before.bin $((0x1490000 + 178)) X
"${compare[@]}" --compare-preboot > log
[[ $(tail -n1 log) == "$trailer_only" ]]
# A failed read must never be classified as a change.
(
    cmp() {
        if [[ $2 == -n && $3 == "$error_length" ]]; then return 2; fi
        command cmp "$@"
    }
    error_length=21233664
    # Prove the injected error is specific to the selected read length.
    cmp -s -n 179 before.bin before.bin
    status=0
    cmp -s -n "$error_length" before.bin before.bin || status=$?
    [[ $status == 2 ]] || fail 'prefix read error was not injected'
    reject 1 'cannot compare the previous firmware prefix' "${compare[@]}" --compare-preboot > log
    if grep -q '^payload=' log; then fail 'claimed a result on a prefix read error'; fi
    cp after.bin preboot.bin
    error_length=179
    reject_sequence 'cannot compare trailer'
    error_length=$((0x1f80000 - 0x1490000 - 179))
    reject_sequence 'cannot compare overlay_tail'
)
put_byte before.bin $((0x1490000 - 1)) X
for marker in X Z; do
    put_byte before.bin $((0x1490000 + 178)) "$marker"
    "${compare[@]}" --compare-preboot > log
    [[ $(tail -n1 log) == 'payload=changed_to_stock Previous firmware payload differed. Boot unverified.' ]]
done
put_byte before.bin $((0x1490000 - 1)) K
cp before.bin after.bin
for offset in 0 89 178; do
    put_byte after.bin "$((0x1490000 + offset))" X
    reject 1 'readback firmware payload differs' "${compare[@]}" --compare-preboot
    "${compare[@]}" --compare-flash > log
    [[ $(tail -n1 log) == 'prefix=unchanged Stock already matched. No write shown.' ]]
    restore_byte before.bin after.bin "$((0x1490000 + offset))"
done
echo 'PASS: preboot comparison includes exactly the full stock payload'

# At this point before.bin matches stock. Vary the two intervals independently.
cp before.bin preboot.bin
put_byte before.bin $((0x148ffff)) X
put_byte after.bin $((0x1490000 + 178)) X
verify_archive "${stock[@]}" --compare-sequence stock.img before.bin preboot.bin after.bin > log
grep -Fxq 'PREBOOT to AFTER  trailer=changed overlay_tail=unchanged' log
[[ $(tail -n1 log) == 'payload=changed_to_stock Previous firmware payload differed. Boot unverified.' ]]

restore_byte preboot.bin before.bin $((0x148ffff))
put_byte before.bin $((0x1490000 + 178)) X
put_byte after.bin $((0x1f80000 - 1)) X
"${sequence[@]}" > log
grep -Fxq 'PREBOOT to AFTER  trailer=changed overlay_tail=changed' log
[[ $(tail -n1 log) == "$trailer_only" ]]
restore_byte preboot.bin before.bin $((0x1490000 + 178))
cp preboot.bin after.bin
"${sequence[@]}" > log
grep -Fxq 'PREBOOT to AFTER  trailer=unchanged overlay_tail=unchanged' log
put_byte after.bin $((0x1490000 + 179)) X
"${sequence[@]}" > log
grep -Fxq 'PREBOOT to AFTER  trailer=unchanged overlay_tail=changed' log
[[ $(tail -n1 log) == 'payload=unchanged Stock already matched. No write shown.' ]]

reject_offset() {
    put_byte "$capture.bin" "$1" X
    reject_sequence "$2"
    cp before.bin "$capture.bin"
}
for capture in preboot after; do
    reject_offset "$((0x4ffff))" "$capture dump bootloader"
    reject_offset "$((0x148ffff))" 'differs from stock'
    reject_offset "$((0x1f80000))" "$capture dump user partition"
done
put_byte preboot.bin $((0x1490000 + 178)) X
reject_sequence 'readback firmware payload differs'
truncate -s 33554431 preboot.bin
reject_sequence '32 MiB preboot dump'
ln -sf abc preboot.bin
reject_sequence 'regular preboot dump'
for original in before.bin after.bin; do
    ln -f "$original" preboot.bin
    reject_sequence 'separate preboot dump'
done
rm preboot.bin
echo 'PASS: full preboot payload, post-boot prefix and overlay changes across three captures'

for offset in 0 0x30000 0x4ffff 0x50000 0x148ffff 0x1f80000 0x1ffffff; do
    put_byte after.bin "$((offset))" X
    if ((offset < 0x50000)); then
        reject_both 'bootloader, environment or factory data differs'
    elif ((offset < 0x1490000)); then
        reject_both 'readback firmware prefix differs' 'readback firmware payload differs'
    else
        reject_both 'user partition differs'
    fi
    restore_byte before.bin after.bin "$((offset))"
done
for bytes in 33554431 33554433; do
    truncate -s "$bytes" after.bin
    reject_both '32 MiB after dump'
done
rm after.bin
ln -s abc after.bin
reject_both 'regular after dump'
ln before.bin same.bin
truncate -s 0 short.bin
dumps=(before.bin after.bin extra extra)
for mode in --compare-flash --compare-preboot --compare-sequence; do
    expected=2
    if [[ $mode == --compare-sequence ]]; then expected=3; fi
    for count in "$((expected - 1))" "$((expected + 1))"; do
        reject 2 'usage:' verify_archive \
            "${stock[@]}" "$mode" stock.img "${dumps[@]:0:count}"
    done
done
for mode in --compare-flash --compare-preboot; do
    reject 1 'separate before and after dumps' compare_flash "$tmp" before.bin before.bin "$mode"
    reject 1 'separate before and after dumps' compare_flash "$tmp" before.bin same.bin "$mode"
    reject 1 '32 MiB before dump' compare_flash "$tmp" short.bin before.bin "$mode"
done
echo 'PASS: offline protected regions, restored stock prefix and overlay boundary'
