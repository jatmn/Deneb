#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Private, supervised compatibility check only. Never run a member of the input.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/check-image-update.sh
source "$here/check-image-update.sh"

digest() { sha256sum < "$1" | cut -c1-64; }

# Bind the detached signature to this archive format and purpose. Cover all
# bytes including tar headers and padding, without parsing any input member.
archive_record() {
    printf 'Deneb first-install verify-only v1\nsha256=%s\n' "$1"
}

verify_archive_signature() {
    local dir=$1
    [[ $(stat -c %s "$dir/archive.sig") == 64 ]] || fail 'invalid archive signature size'
    openssl pkeyutl -verify -keyform DER -pubin -inkey "$dir/key" -rawin \
        -in "$dir/record" -sigfile "$dir/archive.sig" >/dev/null 2>&1 ||
        fail 'invalid archive signature'
}

if [[ ${BASH_SOURCE[0]} != "$0" ]]; then return 0; fi
[[ ${1-} == --verify-only && ( $# == 4 || ( $# == 6 && $5 == --sign-archive ) ) ]] ||
    fail 'usage: build-first-install.sh --verify-only SIGNED_UPDATE TRUSTED_PUBLIC_KEY NEW_DIRECTORY [--sign-archive TEST_PRIVATE_KEY]'
umask 077
unset TAR_OPTIONS
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
verify_signed_update "$2" "$3" "$scratch"

# Add a second fwtool information record for the installed 18.06 reader.
# CRC covers all preceding bytes, including the original printer metadata.
# shellcheck source=tools/fwtool-trailer.sh
source "$here/fwtool-trailer.sh"
(
    cd "$scratch"
    mv payload firmware.bin
    head -c 8 /dev/zero > legacy.info
    printf '%s\n' '{"metadata_version":"1.0","supported_devices":["omega2p"]}' >> legacy.info
    cat firmware.bin legacy.info > staged
    append_fwtool_trailer staged legacy.info legacy.info
    cat firmware.bin legacy.info > staged
    (( $(stat -c %s staged) <= 0x1f30000 )) || fail 'legacy trailer crosses firmware boundary'
    sed -e "s/@CONTROLLER@/$controller_digest/g" \
        -e "s/@PAYLOAD@/$(digest firmware.bin)/g" \
        -e "s/@INFO@/$(digest legacy.info)/g" \
        -e "s/@STAGED@/$(digest staged)/g" \
        "$here/../packages/first-install/update.sh" > update.sh
    chmod 0755 update.sh
    printf 'name=Deneb\nversion=%s\nmode=%s\n' "$os_version" "${1#--}" > manifest.txt
    tar --format=ustar --owner=0 --group=0 --mtime=@0 -cf package \
        update.sh manifest.txt firmware.bin legacy.info
    [[ $(tar -tf package) == $'update.sh\nmanifest.txt\nfirmware.bin\nlegacy.info' ]] ||
        fail 'unexpected package members'
)
name=Deneb_verify_only.img
archive_sha=$(digest "$scratch/package")
if (( $# == 6 )); then
    [[ -f $6 && ! -L $6 && $6 != - ]] || fail 'expected a regular signing key'
    archive_record "$archive_sha" > "$scratch/record"
    openssl pkeyutl -sign -rawin -inkey "$6" -in "$scratch/record" -out "$scratch/archive.sig"
    # Use the exact public key that authenticated the inner update.
    verify_archive_signature "$scratch"
fi
mkdir -- "$4"
cp -- "$scratch/package" "$4/.package"
printf '%s  %s\n' "$archive_sha" "$name" > "$4/SHA256SUMS"
if (( $# == 6 )); then
    cp -- "$scratch/archive.sig" "$4/$name.sig"
    printf '%s  %s.sig\n' "$(digest "$scratch/archive.sig")" "$name" >> "$4/SHA256SUMS"
fi
cmp "$scratch/package" "$4/.package"
mv -- "$4/.package" "$4/$name"
(cd -- "$4" && sha256sum -c SHA256SUMS)
