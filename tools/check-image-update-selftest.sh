#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/rehearse-install-selftest.sh
source "$here/rehearse-install-selftest.sh"
umask 077
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
openssl genpkey -algorithm ED25519 -out private
openssl pkey -in private -pubout -out public
controller_path=usr/share/deneb/motion-controller/stock/cygnus-marlin.hex
mkdir -p "tree/$(dirname "$controller_path")"
cp "$here/../motion-controller/stock/cygnus-marlin.hex" "tree/$controller_path"
product() {
    fixture "$1"
    mksquashfs tree fs -noappend -no-progress -processors 1 >/dev/null
    cat header kernel fs info > image
    seal
}
sign_fixture() {
    jq -cnS --arg board "$1" --arg os "$2" \
        '{board:$board,firmware_offset:327680,firmware_size:32702464,os:$os,controller:"2022.4.4",
          controller_sha256:"84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5"}' > metadata
    if [[ ${3:-} == wrong ]]; then sed -i "s/2022.4.4/2022.4.5/" metadata; fi
    if [[ ${3:-} == duplicate ]]; then sed -i 's/^{/{"os":"1.0.0",/' metadata; fi
    cat image metadata > signed
    printf '%08dDENEB002' "$(stat -c %s metadata)" >> signed
    openssl pkeyutl -sign -inkey private -rawin -in signed -out signature
    cat signed signature > update
}
check() { bash "$here/check-image-update.sh" "$@" >result 2>&1; }
refuse() {
    if check update public 1.9.9 2022.4.4; then fail "accepted $1"; fi
    grep -Fq "$1" result || { cat result; exit 1; }
}
product ultimaker_um2-connect
bash "$here/prepare-image-update.sh" image private 1.10.0 2022.4.4 output
cp output/test.deneb update
check update public 1.9.9 2022.4.4
grep -Fq 'OS=upgrade controller=keep' result
check update public 1.10.1 1.9.9
grep -Fq 'OS=keep controller=upgrade' result
check update public 1.10.0 2022.4.5
grep -Fq 'OS=keep controller=keep' result
printf X | dd of=update bs=1 seek=35 conv=notrunc status=none
refuse 'invalid signature'
cp image update
refuse 'invalid signature'
tar -cf update image
refuse 'invalid signature'
sign_fixture onion,omega2p 1.10.0
refuse 'invalid update metadata'
sign_fixture ultimaker,um2-connect 01.2.3
refuse 'version components'
product onion_omega2p
sign_fixture ultimaker,um2-connect 1.10.0
refuse 'printer profile'
sign_fixture ultimaker,um2-connect 1.10.0 wrong
refuse "controller package version"
sign_fixture ultimaker,um2-connect 1.10.0 duplicate
refuse 'invalid update metadata'
printf x >> "tree/$controller_path"
product ultimaker_um2-connect
sign_fixture ultimaker,um2-connect 1.10.0
refuse 'unexpected controller content'
rm "tree/$controller_path"
product ultimaker_um2-connect
sign_fixture ultimaker,um2-connect 1.10.0
if check update public 1.9.9 2022.4.4; then fail 'accepted missing controller'; fi
echo 'PASS: signed offline update framing, independent versions and refusal cases'
