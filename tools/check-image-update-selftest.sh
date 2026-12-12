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
sign_fixture() {
    printf '{"board":"%s","firmware_offset":327680,"firmware_size":32702464,"os":"%s","controller":"2.0.1"}' "$1" "$2" > metadata
    cat image metadata > signed
    printf '%08dDENEB001' "$(stat -c %s metadata)" >> signed
    openssl pkeyutl -sign -inkey private -rawin -in signed -out signature
    cat signed signature > update
}
check() { bash "$here/check-image-update.sh" "$@" >result 2>&1; }
refuse() {
    if check update public 1.9.9 2.0.1; then fail "accepted $1"; fi
    grep -Fq "$1" result || { cat result; exit 1; }
}
fixture ultimaker_um2-connect
sign_fixture ultimaker,um2-connect 1.10.0
check update public 1.9.9 2.0.1
grep -Fq 'OS=upgrade controller=keep' result
check update public 1.10.1 1.9.9
grep -Fq 'OS=keep controller=upgrade' result
check update public 1.10.0 2.0.2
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
fixture onion_omega2p
sign_fixture ultimaker,um2-connect 1.10.0
refuse 'printer profile'
echo 'PASS: signed offline update framing, independent versions and refusal cases'
