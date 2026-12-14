#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Generate our own synthetic update. No device access, no downloaded members.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/rehearse-install-selftest.sh
source "$here/rehearse-install-selftest.sh"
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
pack() {
    mksquashfs root fs -noappend -no-progress -processors 1 >/dev/null
    cat header kernel fs info > image
    seal
}
pack
bash "$here/check-install-candidate.sh" image raw tree
if bash "$here/check-install-candidate.sh" image raw raw >log 2>&1; then fail 'wrong DTB'; fi
grep -q 'unexpected kernel or DTB' log
openssl genpkey -algorithm ED25519 -out private
openssl pkey -in private -pubout -out public
sign() { bash "$here/prepare-image-update.sh" image private 1.2.3 2022.4.4 "$1"; }
build() { bash "$here/build-first-install.sh" "$1" "$2" public "$3"; }
if build --install image unsigned >log 2>&1; then fail 'accepted unsigned input'; fi
grep -q 'invalid signature' log
[[ ! -e unsigned ]]
sign preview
build --verify-only preview/test.deneb preview-check
if build --install preview/test.deneb refused >log 2>&1; then fail 'accepted preview'; fi
grep -q 'not built for persistent installation' log
[[ ! -e refused ]]
mkdir -p root/etc/deneb
echo wrong-board > root/etc/deneb/first-install
pack
sign other
if build --install other/test.deneb refused >log 2>&1; then fail 'accepted wrong profile'; fi
grep -q 'not built for persistent installation' log
echo ultimaker,um2-connect-v1 > root/etc/deneb/first-install
pack
sign signed
build --verify-only signed/test.deneb verify
build --install signed/test.deneb install
for dir in verify install; do
    (cd "$dir" && sha256sum --check SHA256SUMS)
    mkdir "$dir/extracted"
    tar -xf "$dir"/*.img -C "$dir/extracted"
    cmp image "$dir/extracted/firmware.bin"
    test -x "$dir/extracted/update.sh"
    sh -n "$dir/extracted/update.sh"
done
cmp verify/extracted/legacy.info install/extracted/legacy.info
if grep -q 'exec /sbin/sysupgrade' verify/extracted/update.sh; then fail 'write in verify package'; fi
# shellcheck disable=SC2016 # Match the literal variable in the generated script.
grep -Fxq 'exec /sbin/sysupgrade -n "$candidate"' install/extracted/update.sh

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
case "$*" in
    "-T -n "*) echo test >> "$MOCK_ROOT/calls"; cmp "$3" "$MOCK_ROOT/../legacy";;
    "-n "*) echo apply >> "$MOCK_ROOT/calls"; cmp "$2" "$MOCK_ROOT/../legacy";;
    *) exit 2;;
esac
test ! -e "$MOCK_ROOT/refuse"
MOCK
chmod +x mock/sbin/sysupgrade
prepare() {
    rm -rf mock/tmp/update
    cp -R "$1/extracted" mock/tmp/update
    # shellcheck disable=SC2016 # Expand the fixture root inside the test script.
    sed -e '/^check \//d' -e 's/$(uname -r)/4.14.81/' \
        -e 's|/tmp/|$MOCK_ROOT/tmp/|g' -e 's|/proc/|$MOCK_ROOT/proc/|g' \
        -e 's|/sbin/sysupgrade|"$MOCK_ROOT/sbin/sysupgrade"|g' "$1/extracted/update.sh" > exercise
    if grep -Eq '(^|[[:space:]])/sbin/sysupgrade' exercise; then fail 'unmocked sysupgrade'; fi
}
refuse() {
    : > mock/calls
    if sh exercise >log 2>&1; then fail "accepted $1"; fi
    grep -Fq "$1" log
    [[ $(cat mock/calls) == "${2:-}" ]]
}
prepare verify
sh exercise
[[ $(cat mock/calls) == test ]]
prepare install
echo generic > mock/tmp/sysinfo/board_name
refuse 'unsupported starting system'
echo omega2p > mock/tmp/sysinfo/board_name
sed -i s/01f30000/01fb0000/ mock/proc/mtd
refuse 'unexpected flash layout'
sed -i s/01fb0000/01f30000/ mock/proc/mtd
printf X >> mock/tmp/update/firmware.bin
refuse 'firmware.bin digest'
prepare install
printf X >> mock/tmp/update/legacy.info
refuse 'legacy.info digest'
prepare install
touch mock/refuse
refuse 'stock image check' test
rm mock/refuse
: > mock/calls
sh exercise
[[ $(cat mock/calls) == $'test\napply' ]]
echo 'PASS: signed first-install transport, strict legacy handoff, simulated clean install and refusals'
