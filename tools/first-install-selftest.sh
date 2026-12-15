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
printf 'test kernel' > raw
printf 'test tree' > tree
cat raw tree | xz --format=lzma -c > kernel
be32 "$(stat -c %s kernel)" | dd of=header bs=1 seek=12 conv=notrunc status=none
be32 "0x$(crc32 kernel)" | dd of=header bs=1 seek=24 conv=notrunc status=none
head -c4 /dev/zero | dd of=header bs=1 seek=4 conv=notrunc status=none
be32 "0x$(crc32 header)" | dd of=header bs=1 seek=4 conv=notrunc status=none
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
pack_candidate() {
    mksquashfs root fs -noappend -no-progress -processors 1 >/dev/null
    cat header kernel fs info > image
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
bash "$here/check-install-candidate.sh" image raw tree root >log
grep -Fq 'verification-only archive signature matches' log
grep -Fq 'verification-only archive matches rebuild' log
grep -Eq '^PASS: signed update \([0-9]+ bytes\) and verification archive \([0-9]+ bytes\) match the audited image$' log
[[ -z $(find scratch -mindepth 1 -print -quit) ]] || fail 'left packaging files after success'

# A correctly framed raw image can fit with too little space for the
# signed update metadata. Exercise a late failure after key generation.
mv image original
cat header kernel fs > image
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
if build --install signed/test.deneb refused >log 2>&1; then fail 'accepted install'; fi
grep -q 'usage:' log
[[ ! -e refused ]]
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
cat >mock/sbin/sysupgrade <<'MOCK'
#!/bin/sh
set -eu
echo called >> "$MOCK_ROOT/calls"
test "$#" = 3 && test "$1" = -T && test "$2" = -n || exit 2
cmp "$3" "$MOCK_ROOT/../legacy"
test ! -e "$MOCK_ROOT/refuse"
MOCK
chmod +x mock/sbin/sysupgrade
# Independent stock 1.5.3 values confirmed on the printer. Check the complete
# generated list before substituting fixture hashes for the private stock tools.
cat > pins <<'PINS'
check /rom/home/atmel_programmer/cygnus-marlin.hex 84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5
check /sbin/sysupgrade 05f4b0e89b081012e324684623cde4561d7ea5c90c2cf52c47a11d6643f2c4b2
check /lib/upgrade/fwtool.sh 70e9c330e937b2c78f3b7779bff3b261ff12574daf707e61af4c29bad3f51b63
check /lib/upgrade/platform.sh 7ee56c2ae8c4a964fe96e7c61e6e14c18074f0639ccdc8fab4fe7f53b2c987d6
check /lib/upgrade/common.sh 188b89e80b93b014afb5a9a09d144ca4b9c6fbb63c32e9396aafe6d604950f95
check /usr/bin/fwtool 0d066546a38bbdb7903fe5a5dee0d11b2971fb0d10c1f9d501eed239776b1423
PINS
grep '^check /' "$script" | diff -u pins -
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
SED
sed -f fixture.sed "$script" > exercise
if grep -Eq '(^|[[:space:]])/sbin/sysupgrade' exercise; then fail 'unmocked sysupgrade'; fi
cp -R verify/extracted mock/tmp/update
refuse() {
    : > mock/calls
    if sh exercise >log 2>&1; then fail "accepted $1"; fi
    grep -Fq "$1" log
    [[ $(cat mock/calls) == "${2:-}" ]]
}
export MOCK_KERNEL=4.14.81
sh exercise
[[ $(cat mock/calls) == called ]]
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
for file in firmware.bin legacy.info; do
    printf X >> "mock/tmp/update/$file"
    refuse "$file digest"
    cp "verify/extracted/$file" mock/tmp/update/
done
touch mock/refuse
refuse 'stock image check' called
echo 'PASS: signed verification package, stock prerequisites, test-only handoff and refusals'
