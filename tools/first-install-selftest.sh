#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Generate our own synthetic update. No device access, no downloaded members.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/rehearse-install-selftest.sh
source "$here/rehearse-install-selftest.sh"
# Raw reads of the fixture named by $image.
hex_at() { od -An -v -tx1 -j "$1" -N "$2" "$image" | tr -d ' \n'; }
word() { printf '%d' "$((16#$(hex_at "$1" 4)))"; }
umask 077
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cd "$work"
fixture ultimaker_um2-connect
# A kernel and two boards that pass the build's own audit: install.dtb with
# a writable firmware partition, as the installable image has it, and
# installed.dtb with a read-only one, as every other image has it. The
# install builder decompiles them with the stand-in from the same place.
mkdir ramboot
bash "$here/../image/check-ramboot-selftest.sh" --fixtures "$PWD/ramboot" >/dev/null
export DENEB_DTC="$PWD/ramboot/fake-dtc"
cp ramboot/clean.kernel raw
# Write a 64-bit little-endian number into a file.
put_le64() {
    local shift octets=''
    for shift in 0 8 16 24 32 40 48 56; do octets+=$(printf '\\%03o' "$(($3 >> shift & 255))"); done
    printf '%b' "$octets" | dd of="$1" bs=1 seek="$2" conv=notrunc status=none
}
# Bring the image header up to date with the packed kernel.
seal_kernel() {
    be32 "$(stat -c %s kernel)" | dd of=header bs=1 seek=12 conv=notrunc status=none
    be32 "0x$(crc32 kernel)" | dd of=header bs=1 seek=24 conv=notrunc status=none
    head -c4 /dev/zero | dd of=header bs=1 seek=4 conv=notrunc status=none
    be32 "0x$(crc32 header)" | dd of=header bs=1 seek=4 conv=notrunc status=none
}
# Put a board behind the kernel. xz leaves the unpacked size in the LZMA
# header unknown, OpenWrt's lzma states it.
use_board() {
    cp "ramboot/$1.dtb" tree
    cat raw tree > unpacked
    xz --format=lzma -c unpacked > kernel
    put_le64 kernel 5 "$(stat -c %s unpacked)"
    seal_kernel
}
use_board install
path=usr/share/deneb/motion-controller/stock/cygnus-marlin.hex
mkdir -p "root/$(dirname "$path")"
cp "$here/../motion-controller/stock/cygnus-marlin.hex" "root/$path"
mkdir -p root/{usr/bin,usr/sbin,usr/libexec,etc/init.d,etc/config,etc/deneb,lib/preinit}
for member in usr/bin/deneb-{printsvc,storage-status,ui,api,mdns,dfsvc} usr/sbin/deneb-motion-firmware-verify \
              etc/init.d/deneb-{printsvc,ui,api,web,mdns,dfsvc} usr/libexec/deneb-web-certificate; do
    printf 'fixture %s\n' "$member" > "root/$member"
    chmod 755 "root/$member"
done
defaults=(etc/config/{network,wireless,dropbear,deneb} etc/deneb/lighttpd.conf
          lib/preinit/{00_preinit.conf,10_indicate_preinit,30_failsafe_wait,40_run_failsafe_hook})
for member in "${defaults[@]}"; do
    printf 'fixture %s\n' "$member" > "root/$member"
done
echo 1.2.3 > root/etc/deneb/version
mkdir root/etc/rc.d
ln -s ../init.d/deneb-printsvc root/etc/rc.d/S94deneb-printsvc
ln -s ../init.d/deneb-ui root/etc/rc.d/S96deneb-ui
ln -s ../init.d/deneb-web root/etc/rc.d/S98deneb-web
ln -s ../init.d/deneb-mdns root/etc/rc.d/S99deneb-mdns
# End the image as OpenWrt's pad-rootfs step does: fill the last 64 KiB
# flash block with 0xff and put a JFFS2 end marker on the next one.
end_marker() {
    local size
    size=$(stat -c %s image)
    head -c "$((-size & 0xffff))" /dev/zero | tr '\0' '\377' >> image
    printf '\336\255\300\336' >> image
}
pack_candidate() {
    mksquashfs root fs -noappend -nopad -no-progress -processors 1 >/dev/null
    cat header kernel fs > image
    end_marker
    cat info >> image
    seal
}
reject_payload() {
    if bash "$here/check-install-candidate.sh" image raw tree root >log 2>&1; then
        fail "expected rejection for $1"
    fi
    grep -Fq "$1" log || { cat log >&2; fail "expected $1"; }
}
# Correct service files are insufficient if the packaged boot links differ.
link=root/etc/rc.d/S94deneb-printsvc
for change in missing extra redirected regular; do
    mv "$link" original-link
    case $change in
        missing) ;;
        extra) cp -P original-link "$link"; ln -s ../init.d/deneb-api root/etc/rc.d/S97deneb-api ;;
        redirected) ln -s ../init.d/deneb-api "$link" ;;
        regular) touch "$link" ;;
    esac
    pack_candidate
    rm -f "$link" root/etc/rc.d/S97deneb-api
    mv original-link "$link"
    reject_payload 'installed service links'
done
# A large listing can also trigger SIGPIPE in the reader.
printf -v target '%01024d' 0
for number in {1..96}; do ln -s "$target" "root/etc/rc.d/extra$number"; done
pack_candidate
rm root/etc/rc.d/extra{1..96}
reject_payload 'oversized installed service links listing'
member=usr/bin/deneb-printsvc
mv "root/$member" saved
pack_candidate
mv saved "root/$member"
reject_payload "cannot read SquashFS member: $member"
# Repack a diverging first-boot configuration with valid image framing.
# Restore the audited directory before checking the embedded bytes.
for changed in "${defaults[@]}" usr/libexec/deneb-web-certificate; do
    cp -p "root/$changed" saved
    printf X | dd of="root/$changed" bs=1 conv=notrunc status=none
    pack_candidate
    mv saved "root/$changed"
    reject_payload "installed payload mismatch: $changed"
done
pack_candidate
mkdir scratch
export TMPDIR="$PWD/scratch"
bash "$here/check-install-candidate.sh" image raw tree >log
if grep -Fq 'signed update' log; then fail 'packaged a preview'; fi
# The kernel erases the old settings only if the end marker is on the first
# flash block after the SquashFS. Leave it out, then put it one block late.
cat header kernel fs info > image
seal
reject_payload 'no JFFS2 end marker at'
cat header kernel fs > image
truncate -s +64K image
end_marker
cat info >> image
seal
reject_payload 'no JFFS2 end marker at'
# A SquashFS that ends exactly on a block has the marker right there. The
# next block is one too late. Without compression a filler grows the
# filesystem byte for byte.
filler=1
for _ in 1 2 3; do
    head -c "$filler" /dev/zero | tr '\0' x > root/filler
    mksquashfs root fs -noappend -nopad -noI -noId -noD -noF -no-progress -processors 1 >/dev/null
    cat header kernel fs > image
    size=$(stat -c %s image)
    if (( (size & 0xffff) == 0 )); then break; fi
    filler=$((filler + (-size & 0xffff)))
done
rm root/filler
(( (size & 0xffff) == 0 )) || fail 'cannot end the fixture filesystem on a flash block'
cp image boundary
end_marker
cat info >> image
seal
bash "$here/check-install-candidate.sh" image raw tree >log
grep -Fq "$(printf 'JFFS2 end marker at %#x,' "$size")" log
mv boundary image
truncate -s +64K image
end_marker
cat info >> image
seal
reject_payload 'no JFFS2 end marker at'
# The bootloader needs the unpacked size, and room below its own copy.
for stated in -1 "$(($(stat -c %s unpacked) - 1))" "$(($(stat -c %s unpacked) + 1))"; do
    put_le64 kernel 5 "$stated"
    seal_kernel
    pack_candidate
    if [[ $stated == -1 ]]; then
        reject_payload 'the LZMA header states 18446744073709551615 unpacked bytes'
    else
        reject_payload 'unexpected kernel or DTB'
    fi
done
cp raw saved
truncate -s "$((0xc00000 - $(stat -c %s tree)))" raw
use_board install
pack_candidate
reject_payload "kernel and DTB unpack to $((0xc00000)) bytes"
truncate -s -1 raw
use_board install
pack_candidate
bash "$here/check-install-candidate.sh" image raw tree >log
grep -Fq "unpack to $((0xc00000 - 1)) of less than $((0xc00000)) bytes" log
mv saved raw
use_board install
pack_candidate
# The claim is checked only where the install archive is built.
if bash "$here/check-install-candidate.sh" --installable image raw tree >log 2>&1; then
    fail 'accepted an installable claim without the audit that checks it'
fi
grep -Fq 'usage:' log
bash "$here/check-install-candidate.sh" --installable image raw tree root >log
grep -Fq 'verification-only archive signature matches' log
grep -Fq 'verification-only archive matches rebuild' log
grep -Eq '^PASS: signed update \([0-9]+ bytes\) and verification archive \([0-9]+ bytes\) match the audited image$' log
grep -Fq 'install archive signature matches' log
grep -Fq 'install archive matches rebuild' log
grep -Eq '^PASS: install archive \([0-9]+ bytes\) matches the audited image[.] HOST only, removed here, nothing written$' log
[[ -z $(find scratch -mindepth 1 -print -quit) ]] || fail 'left packaging files after success'
# Only an image declared installable yields an install archive, and only one
# whose own device tree leaves the firmware partition writable.
reject_payload 'built an install archive for an image that was not declared installable'
[[ -z $(find scratch -mindepth 1 -print -quit) ]] || fail 'left packaging files after an undeclared image'
use_board installed
pack_candidate
bash "$here/check-install-candidate.sh" image raw tree root >log
grep -Fq 'verification-only archive matches rebuild' log
grep -Fxq 'PASS: no install archive: the firmware partition of this image is read-only' log
if grep -Fq 'install archive signature matches' log; then fail 'packaged a read-only image for installation'; fi
if bash "$here/check-install-candidate.sh" --installable image raw tree root >log 2>&1; then
    fail 'accepted a read-only image as installable'
fi
grep -Fq '(firmware) is read-only in an installable image' log
[[ -z $(find scratch -mindepth 1 -print -quit) ]] || fail 'left packaging files after a read-only image'
# A compiler that is missing is another reason, and passes for neither case.
DENEB_DTC=$PWD/missing-dtc reject_payload 'refused this image for another reason'
cp image read-only-image
use_board install
pack_candidate

# A correctly framed raw image can fit with too little space for the
# signed update metadata. Exercise a late failure after key generation.
mv image original
cat header kernel fs > image
end_marker
truncate -s "$((0x1f30000 - 16 - $(stat -c %s info)))" image
cat info >> image
seal
reject_payload 'invalid update size'
[[ -z $(find scratch -mindepth 1 -print -quit) ]] || fail 'left packaging files after failure'
mv original image
mv "root/$member" saved
reject_payload "expected regular installed file: $member"
mv saved "root/$member"
chmod 644 "root/$member"
reject_payload "installed file is not executable: $member"
chmod 755 "root/$member"
# The embedded file has one extra byte after a matching prefix.
cp -p "root/$member" saved
head -c -1 saved > "root/$member"
reject_payload "installed payload mismatch: $member"
mv saved "root/$member"
for member in usr/bin/deneb-printsvc etc/init.d/deneb-web usr/sbin/deneb-motion-firmware-verify; do
    cp -p "root/$member" saved
    printf 'changed\n' >> "root/$member"
    reject_payload "installed payload mismatch: $member"
    mv saved "root/$member"
done
if bash "$here/check-install-candidate.sh" image raw raw >log 2>&1; then fail 'wrong DTB'; fi
grep -q 'unexpected kernel or DTB' log
openssl genpkey -algorithm ED25519 -out private
openssl pkey -in private -pubout -out public
build() { bash "$here/build-first-install.sh" "$1" "$2" public "${@:3}"; }
if build --verify-only image unsigned >log 2>&1; then fail 'accepted unsigned input'; fi
grep -q 'invalid signature' log
[[ ! -e unsigned ]]
bash "$here/prepare-image-update.sh" image private 1.2.3 2022.4.4 signed
bash "$here/prepare-image-update.sh" read-only-image private 1.2.3 2022.4.4 signed-read-only
for mode in --write --verify --install-only ''; do
    if build "$mode" signed/test.deneb refused >log 2>&1; then fail "accepted mode $mode"; fi
    grep -q 'usage:' log
    [[ ! -e refused ]]
done
build --verify-only signed/test.deneb verify
(cd verify && sha256sum --check SHA256SUMS)
archive=verify/Deneb_verify_only.img
compare() { bash "$here/check-first-install.sh" "$@"; }
reject_archive() {
    local reason=$1
    shift
    if compare "$@" >log 2>&1; then fail "accepted $reason"; fi
    grep -Fq "$reason" log || { cat log >&2; fail "expected $reason"; }
}
# Require an independent deterministic rebuild, even without a sidecar.
cp "$archive" copy.img
compare copy.img signed/test.deneb public >log
grep -Fq "SHA-256 $(sha256sum < copy.img | cut -c1-64)" log
ln -s copy.img link.img
reject_archive 'regular files' link.img signed/test.deneb public
ln signed/test.deneb alias.img
reject_archive 'separate files' alias.img signed/test.deneb public
reject_archive 'invalid signature' copy.img image public
openssl genpkey -algorithm ED25519 -out wrong.key
openssl pkey -in wrong.key -pubout -out wrong.pub
reject_archive 'invalid signature' copy.img signed/test.deneb wrong.pub

# Only the signed inner update's key may authenticate its wrapper. Verify
# the detached signature independently of the builder and the signed input.
invalid='invalid archive signature'
if build --verify-only signed/test.deneb refused --sign-archive >log 2>&1; then
    fail 'accepted --sign-archive without a key argument'
fi
grep -Fq 'usage:' log
[[ ! -e refused ]]
ln -s private linked.key
cp private ./-
for key in missing.key linked.key . -; do
    if build --verify-only signed/test.deneb refused --sign-archive "$key" >log 2>&1; then
        fail "accepted signing key path $key"
    fi
    grep -Fq 'expected a regular signing key' log
    [[ ! -e refused ]]
done
if build --verify-only signed/test.deneb refused --sign-archive wrong.key >log 2>&1; then
    fail 'signed the archive with a different key'
fi
grep -Fq "$invalid" log
[[ ! -e refused ]]
build --verify-only signed/test.deneb detached --sign-archive private
sig=detached/Deneb_verify_only.img.sig
cmp "$archive" "${sig%.sig}"
(cd detached && sha256sum --check SHA256SUMS)
sha=$(sha256sum < copy.img | cut -c1-64)
printf 'Deneb first-install verify-only v1\nsha256=%s\n' "$sha" > record
openssl pkeyutl -verify -pubin -inkey public -rawin -in record -sigfile "$sig"
compare --signature copy.img "$sig" public >log
grep -Fq "signature matches ($(stat -c %s copy.img) bytes, SHA-256 $sha)" log
reject_archive "$invalid" --signature copy.img "$sig" wrong.pub
reject_archive 'regular files' --signature copy.img missing.sig public
head -c 63 "$sig" > short.sig
reject_archive "$invalid size" --signature copy.img short.sig public
{ cat "$sig"; printf x; } > long.sig
reject_archive "$invalid size" --signature copy.img long.sig public
head -c 64 /dev/zero > bad.sig
reject_archive "$invalid" --signature copy.img bad.sig public
truncate -s $((0x2000000 + 1)) oversized.img
reject_archive 'invalid archive size' --signature oversized.img "$sig" public
openssl genpkey -algorithm X25519 | openssl pkey -pubout -out exchange.pub
reject_archive 'expected Ed25519 key' --signature copy.img "$sig" exchange.pub
truncate -s 4097 wrong.pub
reject_archive 'oversized public key' copy.img signed/test.deneb wrong.pub
reject_archive 'oversized public key' --signature copy.img "$sig" wrong.pub
differs='archive differs'
# A newer package signs a newer image. Keep the 1.2.3 image for later checks.
mv image saved-image
echo 1.2.4 > root/etc/deneb/version
pack_candidate
bash "$here/prepare-image-update.sh" image private 1.2.4 2022.4.4 newer >/dev/null
echo 1.2.3 > root/etc/deneb/version
mv saved-image image
reject_archive "$differs" copy.img newer/test.deneb public
head -c -1 "$archive" > altered.img
reject_archive "$differs" altered.img signed/test.deneb public
cp "$archive" altered.img
printf X >> altered.img
reject_archive "$differs" altered.img signed/test.deneb public
reject_archive "$invalid" --signature altered.img "$sig" public

# The archive names no owner, so its bytes do not depend on the host's names.
[[ $(tar -tvf "$archive" | awk '{ print $2 }' | sort -u) == 0/0 ]] || fail 'archive holds owner names from this host'
mkdir verify/extracted
tar -xf verify/Deneb_verify_only.img -C verify/extracted
cmp image verify/extracted/firmware.bin
script=verify/extracted/update.sh
test -x "$script"
sh -n "$script"
if grep -Eq "@[A-Z_]+@" "$script"; then fail "unexpanded placeholder"; fi
grep -Fxq 'mode=verify-only' verify/extracted/manifest.txt
cat > expected-call <<'CALL'
/sbin/sysupgrade -T -n "$candidate" || fail 'stock image check'
CALL
grep 'sysupgrade' "$script" | grep -v '^check ' | diff -u expected-call -
if grep -Eq 'trap - EXIT|trap .. PIPE|set [+]e|sleep' "$script"; then fail 'verification package holds install steps'; fi

# A receiving host with both signed inputs can bind the transferred files
# to one independently authenticated rebuild. Nothing on stdout on refusal.
reject_handoff() {
    local reason=$1
    shift
    if compare --handoff "$@" >members 2>log; then fail "accepted $reason"; fi
    grep -Fq "$reason" log || { cat log >&2; fail "expected $reason"; }
    [[ ! -s members ]] || fail 'published member digests on rejection'
}
reject_handoff 'usage:' copy.img "$sig" public
reject_handoff 'separate files' copy.img "$sig" signed/test.deneb alias.img
reject_handoff "$invalid" copy.img bad.sig signed/test.deneb public
reject_handoff 'invalid signature' copy.img "$sig" image public
reject_handoff "$differs" copy.img "$sig" newer/test.deneb public
if compare --handoff copy.img "$sig" signed/test.deneb public >/dev/full 2>log; then
    fail 'handoff succeeded with a full output device'
fi
grep -Fq 'cannot write handoff manifest' log || { cat log >&2; fail 'expected a manifest write failure'; }
if grep -q '^PASS:' log; then fail 'reported success after a manifest write failure'; fi
TAR_OPTIONS=--invalid-option compare --handoff copy.img "$sig" signed/test.deneb public >members 2>log
grep -Fq "matches signature and rebuild ($(stat -c %s copy.img) bytes, SHA-256 $sha)" log
(
    cd verify/extracted
    sha256sum update.sh manifest.txt firmware.bin legacy.info | cmp - ../../members
    sha256sum --strict --check ../../members
    cp update.sh ../original
    printf X | dd of=update.sh bs=1 conv=notrunc status=none
    if sha256sum --strict --check ../../members >/dev/null 2>&1; then fail 'changed staged entry'; fi
    mv ../original update.sh
)

# Compare a separate host copy without relying on a checksum file from it.
staged='staged copy'
cp -R verify/extracted "$staged"
inputs=(copy.img "$sig" signed/test.deneb public)
reject_staged() {
    local reason=$1
    shift
    if compare --staged "$@" >result 2>log; then fail "accepted $reason"; fi
    grep -Fq "$reason" log || { cat log >&2; fail "expected $reason"; }
    [[ ! -s result ]] || fail 'published staged result on rejection'
}
reject_staged 'usage:' "${inputs[@]}"
reject_staged 'usage:' "${inputs[@]}" ''
reject_staged "$invalid" copy.img bad.sig signed/test.deneb public "$staged"
reject_staged 'invalid signature' copy.img "$sig" image public "$staged"
reject_staged "$differs" copy.img "$sig" newer/test.deneb public "$staged"
reject_staged 'expected a staging directory' "${inputs[@]}" copy.img
ln -s "$staged" linked
ln -s verify linked-parent
reject_staged 'symlink in staging' "${inputs[@]}" linked/
reject_staged 'symlink in staging' "${inputs[@]}" linked-parent/extracted
names='unexpected staged member names'
touch "$staged/"$'.hidden\nfile'
reject_staged "$names" "${inputs[@]}" "$staged"
rm "$staged/"$'.hidden\nfile'
touch "$staged"/extra{1..8}
reject_staged "$names" "${inputs[@]}" "$staged"
rm "$staged"/extra{1..8}
(
    # The child checker calls this exported function.
    # shellcheck disable=SC2317
    dd() {
        if [[ $1 == "if=./staged copy/update.sh" ]]; then return 1; fi
        command dd "$@"
    }
    export -f dd
    reject_staged 'cannot read staged file: update.sh' "${inputs[@]}" "$staged"
)
mv "$staged/update.sh" saved
reject_staged "$names" "${inputs[@]}" "$staged"
cp saved "$staged/UPDATE.SH"
reject_staged "$names" "${inputs[@]}" "$staged"
rm "$staged/UPDATE.SH"
regular='expected a regular staged file without links: update.sh'
ln -s ../saved "$staged/update.sh"
reject_staged "$regular" "${inputs[@]}" "$staged"
rm "$staged/update.sh"
ln saved "$staged/update.sh"
reject_staged "$regular" "${inputs[@]}" "$staged"
rm "$staged/update.sh"
mkfifo "$staged/update.sh"
reject_staged "$regular" "${inputs[@]}" "$staged"
rm "$staged/update.sh"
mkdir "$staged/update.sh"
reject_staged "$regular" "${inputs[@]}" "$staged"
rmdir "$staged/update.sh"
mv saved "$staged/update.sh"
for member in update.sh manifest.txt firmware.bin legacy.info; do
    printf X | dd of="$staged/$member" bs=1 conv=notrunc status=none
    reject_staged "staged file differs: $member" "${inputs[@]}" "$staged"
    cp "verify/extracted/$member" "$staged/"
done
TAR_OPTIONS=--invalid-option compare --staged "${inputs[@]}" "$PWD/$staged/" >result
grep -Fq "staged files match the signed verification-only archive and rebuild ($(stat -c %s copy.img) bytes, SHA-256 $sha)" result
diff -r verify/extracted "$staged"
[[ -z $(find scratch -mindepth 1 -print -quit) ]] || fail 'left staged check files'

# Change a single byte of each member without altering the tar headers.
for member in update.sh firmware.bin; do
    offset=$(tar --block-number -tf "$archive" "$member" | awk 'NR == 1 { print ($2+1)*512 }')
    cmp -n "$(stat -c %s "verify/extracted/$member")" -i "$offset:0" "$archive" "verify/extracted/$member"
    cp "$archive" altered.img
    printf X | dd of=altered.img bs=1 seek="$offset" conv=notrunc status=none
    reject_archive "$differs" altered.img signed/test.deneb public
    reject_archive "$invalid" --signature altered.img "$sig" public
done

# The old fwtool reads the outer information record. Its CRC includes the
# unmodified inner printer image. Normal Deneb updates must reject this alias.
cat image verify/extracted/legacy.info > legacy
(
    image=legacy
    size=$(stat -c %s legacy)
    [[ $(word "$((size-4))") == "$(stat -c %s verify/extracted/legacy.info)" ]]
    head -c -16 legacy > body
    (( (16#$(crc32 body) ^ 0xffffffff) == $(word "$((size-12))") ))
    [[ $(hex_at "$((size-16))" 4) == 46577830 && $(hex_at "$((size-8))" 4) == 01000000 ]]
    tail -c +9 verify/extracted/legacy.info | head -c -16 |
        jq -e '.supported_devices == ["omega2p"]' >/dev/null
)
if bash "$here/check-install-layout.sh" legacy >log 2>&1; then fail 'accepted legacy image'; fi
grep -q 'printer profile required' log

# Exercise only the generated, local entry points with all absolute device
# paths redirected into a fixture. Never invoke a host sysupgrade.
mkdir -p mock/{proc,tmp/sysinfo,sbin}
export MOCK_ROOT="$work/mock"
cat > mock/proc/mtd <<'MTD'
dev:    size   erasesize  name
mtd0: 00030000 00010000 "u-boot"
mtd1: 00010000 00010000 "u-boot-env"
mtd2: 00010000 00010000 "factory"
mtd3: 01f30000 00010000 "firmware"
mtd4: 0018df66 00010000 "kernel"
mtd5: 01da209a 00010000 "rootfs"
mtd6: 00af0000 00010000 "rootfs_data"
mtd7: 00080000 00010000 "user"
MTD
printf 'tmpfs /tmp tmpfs rw 0 0\n' > mock/proc/mounts
echo omega2p > mock/tmp/sysinfo/board_name
# Record each call as test or write. A test may alter the image. A write may
# report an error, close the script's output, and end the calling script the
# way init does once it takes over.
cat >mock/sbin/sysupgrade <<'MOCK'
#!/bin/sh
set -eu
case "$#:${1-}:${2-}" in
    3:-T:-n) kind=test file=$3 ;;
    2:-n:*) kind=write file=$2 ;;
    *) echo bad >> "$MOCK_ROOT/calls"; exit 2 ;;
esac
echo "$kind" >> "$MOCK_ROOT/calls"
cmp "$file" "$MOCK_ROOT/../legacy"
if [ "$kind" = test ]; then
    test ! -e "$MOCK_ROOT/refuse"
    if [ -e "$MOCK_ROOT/alter" ]; then printf X >> "$file"; fi
    exit 0
fi
printf '%s\n' "$file" > "$MOCK_ROOT/written"
# Leave no process behind: a later case would meet it.
if [ -e "$MOCK_ROOT/takeover" ]; then kill -TERM "$PPID"; exit 0; fi
if [ -s "$MOCK_ROOT/hangup" ]; then
    reader=$(cat "$MOCK_ROOT/hangup")
    kill -KILL "$reader"
    # Its end of the pipe is closed once it is gone or waits to be collected.
    while [ -e "/proc/$reader/stat" ] &&
          [ "$(cut -d' ' -f3 "/proc/$reader/stat" 2>/dev/null)" != Z ]; do :; done
fi
test ! -e "$MOCK_ROOT/write-error"
MOCK
# Record only completed waits. The first tries can fail, and one can end the
# calling script the way init does while it waits.
cat >mock/sleep <<'MOCK'
#!/bin/sh
echo try >> "$MOCK_ROOT/tries"
tries=$(wc -l < "$MOCK_ROOT/tries")
if [ -e "$MOCK_ROOT/sleep-fails" ] && [ "$tries" -le 3 ]; then exit 1; fi
if [ -e "$MOCK_ROOT/takeover-waiting" ] && [ "$tries" -eq 3 ]; then kill -TERM "$PPID"; exit 0; fi
echo sleep >> "$MOCK_ROOT/calls"
MOCK
# Append the whole record, or all but its last byte.
cat >mock/cat <<'MOCK'
#!/bin/sh
if [ -e "$MOCK_ROOT/short-append" ]; then head -c -1 "$1"; else cat "$1"; fi
MOCK
chmod +x mock/sbin/sysupgrade mock/sleep mock/cat
# Independent stock 1.5.3 values confirmed on the printer. Check the complete
# generated list before substituting fixture hashes for the private stock tools.
cat > pins <<'PINS'
check /rom/home/atmel_programmer/cygnus-marlin.hex 84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5
check /sbin/sysupgrade 05f4b0e89b081012e324684623cde4561d7ea5c90c2cf52c47a11d6643f2c4b2
check /lib/upgrade/fwtool.sh 70e9c330e937b2c78f3b7779bff3b261ff12574daf707e61af4c29bad3f51b63
check /lib/upgrade/platform.sh 7ee56c2ae8c4a964fe96e7c61e6e14c18074f0639ccdc8fab4fe7f53b2c987d6
check /lib/upgrade/common.sh 188b89e80b93b014afb5a9a09d144ca4b9c6fbb63c32e9396aafe6d604950f95
check /usr/bin/fwtool 0d066546a38bbdb7903fe5a5dee0d11b2971fb0d10c1f9d501eed239776b1423
check /lib/upgrade/ubnt.sh 55de17e9154d601177112eba14ac7c156881b0639d4f0d180ce8effb233c7288
check /lib/upgrade/stage2 4a5b36527bd8eab786a6c3fbe14fbd03b938141c4dad97fb3eb9fd43d5cded1d
check /lib/functions.sh 1deceb798ac1d424a875cd4bf5f7a9f00ae659e84268ecbf34575f5b94989d10
check /lib/functions/system.sh 31e34f270a98bd545514b89842ae25a6e57fafd6e86f5666653aa9da84bce53a
check /lib/functions/leds.sh 379fc437787d940d0596ed5520dc85f718482e3031efcb22a6851f045398ae67
check /etc/diag.sh ad103dce60983776cf6a71d583b13de1c5db36d730ae8dafecec111cfc73e33f
check /usr/share/libubox/jshn.sh c5056cf87f47d12625a5695cfc1f5b48df4807b9095665dd9c682ca977d1eb59
check /usr/bin/jshn 14f80095e222a29fdb9e49479f76ace6bb1ea15196cfd9fb3b9c630db2448546
check /bin/ubus d948267ff9d50c06b2c7f35b7015488246b9ef6c1f05cf207d6281a6f4f7d3d2
check /bin/busybox 9636a618cd01b2d52a167d776337fa72361cbc90e293795b82c260cbe6e8c591
check /sbin/procd cf33adc8347499014b74cc34c03ca561e5940c15f242bfbff8cdd98aabd1a02a
check /sbin/upgraded bbaf4e616baf2e3e5f2cb19bd143c1c6ebb8ab7bce7fe6dc52569bb87f03f140
check /sbin/mtd 5a7dc7d63f50c3a95d11778c8c7f8b4fe352e7a2ac99d564559b857a8813a4bb
check /lib/config/uci.sh 4670c7f276291b2162aae67dc258bb5401ef0f71390bc6b3d085dbb78a9f7ecc
check /lib/libc.so ef16713348727a3f3a9c0dc163ef6afa607320cde5f77ba5d14c18b3a1d10d38
check /lib/libgcc_s.so.1 c569ea328c7509e52f8bb8cc18356f8b5b1a57e0c0990ad73a6e900e05349339
check /lib/libubox.so 63a8f429df4750d800510fbfed79cbbf4da102658827483f9c41eb7e94d85883
check /lib/libubus.so aa021cc6e43cef8dac6eaa538a993017490d75b10750ee359a887e7d2be83ae8
check /lib/libblobmsg_json.so 4dedede2371fda826fe8c8aeb08487071e8e47fc1f09b220e207a74aecbb53d5
check /lib/libjson_script.so 9f4428da8d1abdb0720661a38cd0418da028e7067bd23b7929ffb811e7903276
check /usr/lib/libjson-c.so.2.0.2 354d39ec202d93e6bb1d8e1c28d4c6e6b1a23a9750891377f90dcb5d2abf15c7
PINS
grep '^check /' "$script" | diff -u pins -
grep -Fxq 'unset FAILSAFE REQUIRE_IMAGE_METADATA IPKG_INSTROOT DEBUG LD_PRELOAD LD_LIBRARY_PATH' "$script"
while read -r _ file pin; do
    mkdir -p "mock$(dirname "$file")"
    case "$file" in
        /rom/*) cp "root/$path" "mock$file" ;;
        /sbin/sysupgrade) ;; # Recorder above
        *) printf 'fixture %s\n' "$file" > "mock$file" ;;
    esac
    printf 's/%s/%s/g\n' "$pin" "$(sha256sum < "mock$file" | cut -c1-64)" >> fixture.sed
done < pins
# Redirect every check and the invocation itself. Keep the actual kernel
# comparison and supply a fixture value in place of the host's uname.
cat >> fixture.sed <<'SED'
s/$(uname -r)/$MOCK_KERNEL/
s|/tmp/|$MOCK_ROOT/tmp/|g
s|/proc/|$MOCK_ROOT/proc/|g
s@^check /\([^ ]*\) @check "$MOCK_ROOT/\1" @
s@^/sbin/sysupgrade @"$MOCK_ROOT/sbin/sysupgrade" @
s@ls -A /lib/upgrade@ls -A "$MOCK_ROOT/lib/upgrade"@
s@^cat legacy.info >> @"$MOCK_ROOT/cat" legacy.info >> @
s@^    sleep 5 @    "$MOCK_ROOT/sleep" 5 @
SED
mkdir mock/lib/upgrade/keep.d
unmocked='(^|[[:space:]])/sbin/sysupgrade|[[:space:]]/lib/upgrade|^cat legacy|^    sleep '
sed -f fixture.sed "$script" > exercise-verify
if grep -Eq "$unmocked" exercise-verify; then fail 'unmocked updater path'; fi

# The install package. Only an explicit --install builds it, under its own
# name and with its own signature record.
build --install signed/test.deneb install --sign-archive private
install=install/Deneb_install.img
(cd install && sha256sum --check SHA256SUMS)
[[ $(find install -type f | sort) == $'install/Deneb_install.img\ninstall/Deneb_install.img.sig\ninstall/SHA256SUMS' ]]
compare --install "$install" signed/test.deneb public >log
grep -Fq "install archive matches rebuild ($(stat -c %s "$install") bytes" log
compare --install --signature "$install" "$install.sig" public >log
grep -Fq 'install archive signature matches' log
# Neither package passes as the other, by content or by signature.
reject_archive "$differs" "$install" signed/test.deneb public
reject_archive "$differs" --install copy.img signed/test.deneb public
reject_archive "$invalid" --signature "$install" "$install.sig" public
reject_archive "$invalid" --install --signature copy.img "$sig" public
reject_archive 'usage:' --signature --install "$install" "$install.sig" public
# An install package takes only the image that can keep its settings. The
# verification package takes either. The checker's rebuild refuses as well.
takes_only='an install package takes only the installable image'
if build --install signed-read-only/test.deneb refused --sign-archive private >log 2>&1; then
    fail 'packaged a read-only image for installation'
fi
grep -Fq '(firmware) is read-only in an installable image' log
grep -Fq "$takes_only" log
[[ ! -e refused ]]
build --verify-only signed-read-only/test.deneb verify-read-only
reject_archive "$takes_only" --install "$install" signed-read-only/test.deneb public
# Without a device tree compiler nothing is audited and nothing is built.
if DENEB_DTC=$PWD/missing-dtc build --install signed/test.deneb refused >log 2>&1; then
    fail 'built an install package without auditing the device tree'
fi
grep -Fq "$takes_only" log
[[ ! -e refused ]]
mkdir install/extracted
tar -xf "$install" -C install/extracted
cmp image install/extracted/firmware.bin
cmp verify/extracted/legacy.info install/extracted/legacy.info
grep -Fxq 'mode=install' install/extracted/manifest.txt
script=install/extracted/update.sh
test -x "$script"
sh -n "$script"
if grep -Eq "@[A-Z_]+@" "$script"; then fail "unexpanded placeholder"; fi
# The same steps as the verification package up to its last line.
lines=$(($(wc -l < verify/extracted/update.sh) - 1))
head -n "$lines" verify/extracted/update.sh > common
head -n "$lines" "$script" | cmp - common
tail -n 1 verify/extracted/update.sh | grep -Fxq "echo 'Deneb: stock image check passed'"
if grep -Fq 'stock image check passed' "$script"; then fail 'install package reports only a check'; fi
cat > expected-call <<'CALL'
/sbin/sysupgrade -T -n "$candidate" || fail 'stock image check'
/sbin/sysupgrade -n "$candidate"
CALL
grep 'sysupgrade' "$script" | grep -v '^check \|^#' | diff -u expected-call -
# The warning comes before the script gives up its right to stop.
tail -n +"$((lines + 1))" "$script" | grep -v '^#' | head -n 4 > order
diff -u - order <<'ORDER'
echo 'Deneb: writing the image. Do not switch the printer off.'
set +e
trap - EXIT
/sbin/sysupgrade -n "$candidate"
ORDER
compare --install --staged "$install" "$install.sig" signed/test.deneb public "$PWD/install/extracted" >result
grep -Fq 'staged files match the signed install archive and rebuild' result
sed -f fixture.sed "$script" > exercise-install
if grep -Eq "$unmocked" exercise-install; then fail 'unmocked install path'; fi

# Each run moves the image out of the package directory. Start every run
# from a fresh copy and with no staging directory left from the last one.
stage() {
    rm -rf mock/tmp/update mock/tmp/deneb-install.*
    cp -R "$package" mock/tmp/update
}
begin() {
    : > mock/calls
    : > mock/tries
    rm -f mock/written
}
left() { find mock/tmp -maxdepth 1 -name 'deneb-install.*' | wc -l; }
refuse() {
    begin
    if "${shell[@]}" "$exercise" >log 2>&1; then fail "accepted $1"; fi
    grep -Fq "$1" log || { cat log >&2; fail "expected $1"; }
    [[ $(cat mock/calls) == "${2:-}" ]] || fail "unexpected calls after refusing: $1"
    [[ $(left) == 0 ]] || fail "left a staged image after refusing: $1"
    stage
}
# Standard output that is closed, or that accepts nothing.
unreadable() {
    case $1 in
        closed) "${shell[@]}" "$exercise" >&- 2>log ;;
        full) "${shell[@]}" "$exercise" >/dev/full 2>log ;;
    esac
}
mkfifo pipe
verify_runs() {
    package=verify/extracted exercise=exercise-verify
    stage
    begin
    "${shell[@]}" "$exercise" >log
    grep -Fxq 'Deneb: stock image check passed' log
    [[ $(cat mock/calls) == test ]]
    # One copy in RAM: the image left the package directory and was removed.
    [[ ! -e mock/tmp/update/firmware.bin && $(left) == 0 ]] || fail 'kept a copy of the image'
    "${shell[@]}" "$exercise" >log 2>&1 && fail 'ran twice on one extraction'
    grep -Fq 'firmware.bin must be a regular file' log
    stage
    for output in closed full; do
        begin
        if unreadable "$output"; then fail "reported a check on $output output"; fi
        [[ $(cat mock/calls) == test && $(left) == 0 ]] || fail "left an image on $output output"
        stage
    done
    begin
    if "${shell[@]}" "$exercise" extra >log 2>&1; then fail 'accepted an argument'; fi
    grep -Fq 'unexpected arguments' log
    [[ ! -s mock/calls && -e mock/tmp/update/firmware.bin ]] || fail 'acted on an argument'
    MOCK_KERNEL=6.12.112 refuse 'unsupported kernel'
    while read -r _ file _; do
        mv "mock$file" backup
        refuse "$file must be a regular file"
        printf 'altered\n' > "mock$file"
        refuse "$file digest"
        mv backup "mock$file"
    done < pins
    echo generic > mock/tmp/sysinfo/board_name
    refuse 'unsupported starting system'
    echo omega2p > mock/tmp/sysinfo/board_name
    sed -i s/01f30000/01fb0000/ mock/proc/mtd
    refuse 'unexpected flash layout'
    sed -i s/01fb0000/01f30000/ mock/proc/mtd
    printf 'ext4 /tmp ext4 rw 0 0\n' > mock/proc/mounts
    refuse 'expected /tmp in RAM'
    printf 'tmpfs /tmp tmpfs rw 0 0\n' > mock/proc/mounts
    mv mock/tmp/update mock/tmp/real
    ln -s real mock/tmp/update
    refuse 'unexpected package link'
    rm -rf mock/tmp/real
    for file in firmware.bin legacy.info; do
        printf X >> "mock/tmp/update/$file"
        refuse "Deneb refused: $file digest"
    done
    # The updater sources every script in its directory.
    for extra in extra.sh .hidden.sh note; do
        touch "mock/lib/upgrade/$extra"
        refuse 'unexpected updater files'
        rm "mock/lib/upgrade/$extra"
    done
    rmdir mock/lib/upgrade/keep.d
    refuse 'unexpected updater files'
    mkdir mock/lib/upgrade/keep.d
    # The staged image is checked after it is put together and again after
    # the stock check, which is given a writable file.
    touch mock/short-append
    refuse '/firmware.bin digest'
    rm mock/short-append
    touch mock/alter
    refuse '/firmware.bin digest' test
    rm mock/alter
    touch mock/refuse
    refuse 'stock image check' test
    rm mock/refuse
}
# The staged image as the write request left it.
staged_image() {
    [[ $(left) == 1 ]] || fail "expected one staged image after: $1"
    [[ $(cat mock/written) == "$(find "$work/mock/tmp" -maxdepth 1 -name 'deneb-install.*')/firmware.bin" ]]
    cmp "$(cat mock/written)" legacy || fail "staged image changed or removed after: $1"
}
printf -v waits 'sleep\n%.0s' {1..36}
# The updater returned and nothing took over: the script waits out the full
# time, keeps the image and never reports success.
waited_out() {
    [[ $status == 1 ]] || fail "expected failure when the write does not start ($1), got $status"
    [[ $(cat mock/calls) == $'test\nwrite\n'"${waits%$'\n'}" ]] || fail "unexpected calls ($1)"
    staged_image "$1"
}
install_runs() {
    package=install/extracted exercise=exercise-install
    stage
    # Every refusal before the write request leaves no image and asks for no write.
    MOCK_KERNEL=6.12.112 refuse 'unsupported kernel'
    printf 'altered\n' >> mock/sbin/mtd
    refuse '/sbin/mtd digest'
    printf 'fixture /sbin/mtd\n' > mock/sbin/mtd
    printf X >> mock/tmp/update/firmware.bin
    refuse 'Deneb refused: firmware.bin digest'
    touch mock/alter
    refuse '/firmware.bin digest' test
    rm mock/alter
    touch mock/refuse
    refuse 'stock image check' test
    rm mock/refuse
    # So does output that cannot show the warning not to switch off.
    for output in closed full; do
        begin
        if unreadable "$output"; then fail "asked for a write on $output output"; fi
        [[ $(cat mock/calls) == test && $(left) == 0 && ! -e mock/written ]] ||
            fail "asked for a write or left an image on $output output"
        stage
    done
    # Output that nobody reads any more ends the script before the request.
    begin
    "${shell[@]}" "$exercise" >pipe 2>log &
    exec 3<pipe
    exec 3<&-
    status=0
    wait "$!" || status=$?
    [[ $status != 0 && $(cat mock/calls) == test && ! -e mock/written ]] ||
        fail "asked for a write on abandoned output, status $status"
    stage

    # Init takes over: the script ends by signal and the image stays for the writer.
    for moment in takeover takeover-waiting; do
        begin
        touch "mock/$moment"
        status=0
        # The outer shell would report the signal on our stderr.
        { "${shell[@]}" "$exercise" >log 2>&1 || status=$?; } 2>/dev/null
        rm "mock/$moment"
        [[ $status == 143 ]] || { cat log >&2; fail "expected the script to end by SIGTERM ($moment), got $status"; }
        expected=$'test\nwrite'
        if [[ $moment == takeover-waiting ]]; then expected+=$'\nsleep\nsleep'; fi
        [[ $(cat mock/calls) == "$expected" ]] || fail "unexpected calls ($moment)"
        grep -Fxq 'Deneb: writing the image. Do not switch the printer off.' log
        if grep -Fq 'did not start' log; then fail "reported a failed start after the $moment"; fi
        staged_image "$moment"
        stage
    done
    # The updater returns, with or without an error, and nothing takes over.
    for outcome in write-error returned; do
        begin
        if [[ $outcome == write-error ]]; then touch mock/write-error; fi
        status=0
        "${shell[@]}" "$exercise" >log 2>&1 || status=$?
        rm -f mock/write-error
        waited_out "$outcome"
        grep -Fq 'Deneb refused: the write did not start. Switch the printer off and on again' log
        [[ $(grep -c 'returned an error' log) == $([[ $outcome == write-error ]] && echo 1 || echo 0) ]]
        stage
    done
    # A wait that cannot start does not shorten the time.
    begin
    touch mock/sleep-fails
    status=0
    "${shell[@]}" "$exercise" >log 2>&1 || status=$?
    rm mock/sleep-fails
    waited_out 'failed waits'
    [[ $(wc -l < mock/tries) == 39 ]] || fail 'counted a failed wait'
    stage
    # After the request, messages that cannot be written end nothing: full
    # error output, and output whose reader went away during the request.
    begin
    touch mock/write-error
    status=0
    "${shell[@]}" "$exercise" >log 2>/dev/full || status=$?
    waited_out 'full error output'
    stage
    begin
    cat pipe > log &
    echo "$!" > mock/hangup
    # The write request ends this reader. Its end is not worth a report.
    disown
    status=0
    "${shell[@]}" "$exercise" >pipe 2>&1 || status=$?
    rm mock/hangup mock/write-error
    waited_out 'abandoned output'
    stage
}
# The printer runs BusyBox ash. Run every case under it where it exists.
shells=(sh)
if command -v busybox >/dev/null; then
    shells+=('busybox ash')
elif [[ -n ${GITHUB_ACTIONS:-} ]]; then
    fail 'CI runs the package scripts under BusyBox ash as well'
fi
export MOCK_KERNEL=4.14.81
for entry in "${shells[@]}"; do
    read -ra shell <<< "$entry"
    verify_runs
    install_runs
done
printf 'PASS: signed verification and install packages, stock prerequisites, handoff to the stock updater and refusals (%s)\n' \
    "$(IFS=,; echo "${shells[*]}")"
