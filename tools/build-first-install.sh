#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Build the one-file first-install package from a signed Deneb update.
# --verify-only asks the stock system to check the image and stops.
# --install also hands the image to the stock updater, which writes flash.
# Build an install package only for a write the owner has approved, and
# only from the installable image: --install audits the kernel and device
# tree inside the signed image and needs a device tree compiler for that,
# dtc on PATH or the one DENEB_DTC names.
# Never run a member of the input.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/check-image-update.sh
source "$here/check-image-update.sh"

digest() { sha256sum < "$1" | cut -c1-64; }

# The output name tells the two packages apart on a USB stick.
archive_name() {
    case $1 in
        verify-only) echo Deneb_verify_only.img ;;
        install) echo Deneb_install.img ;;
        *) fail 'unknown package mode' ;;
    esac
}

# Bind the detached signature to this archive format and purpose. Cover all
# bytes including tar headers and padding, without parsing any input member.
# The mode is part of the record, so a signature made for a verification
# package never authenticates an install package.
archive_record() {
    printf 'Deneb first-install %s v1\nsha256=%s\n' "$1" "$2"
}

verify_archive_signature() {
    local dir=$1
    [[ $(stat -c %s "$dir/archive.sig") == 64 ]] || fail 'invalid archive signature size'
    openssl pkeyutl -verify -keyform DER -pubin -inkey "$dir/key" -rawin \
        -in "$dir/record" -sigfile "$dir/archive.sig" >/dev/null 2>&1 ||
        fail 'invalid archive signature'
}

# An install package is for the image that can keep its settings, and for
# no other. Unpack the kernel of this exact image and put it through the
# build's own audit of the installed kernel and device tree: the firmware
# partition writable, the other four read-only.
require_installable_image() {
    local image=$1 dir=$2/audit
    mkdir -- "$dir"
    dd if="$image" of="$dir/kernel" iflag=count_bytes,skip_bytes skip=64 \
        count="$((squashfs_offset - 64))" status=none
    timeout 30 xz --memlimit-decompress=64MiB --format=lzma -dc "$dir/kernel" > "$dir/unpacked" ||
        fail 'cannot unpack the kernel of the signed image'
    bash "$here/../image/check-ramboot.sh" --installed-components --writable-firmware \
        --image "$dir/unpacked" --embedded-dtb --dtc "${DENEB_DTC:-dtc}" >/dev/null ||
        fail 'an install package takes only the installable image, built with --install-image'
    rm -r -- "$dir"
}

if [[ ${BASH_SOURCE[0]} != "$0" ]]; then return 0; fi
[[ ( ${1-} == --verify-only || ${1-} == --install ) && ( $# == 4 || ( $# == 6 && $5 == --sign-archive ) ) ]] ||
    fail 'usage: build-first-install.sh --verify-only|--install SIGNED_UPDATE TRUSTED_PUBLIC_KEY NEW_DIRECTORY [--sign-archive PRIVATE_KEY]'
mode=${1#--}
umask 077
unset TAR_OPTIONS
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
verify_signed_update "$2" "$3" "$scratch"
if [[ $mode == install ]]; then require_installable_image "$scratch/payload" "$scratch"; fi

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
    # Both packages run the same script up to the stock image check. The
    # install package then continues where the verification package ends.
    template=$here/../packages/first-install
    last="echo 'Deneb: stock image check passed'"
    [[ $(tail -n 1 "$template/update.sh") == "$last" ]] || fail 'unexpected end of the package script'
    if [[ $mode == install ]]; then
        sed '$d' "$template/update.sh" | cat - "$template/install-tail.sh" > script
    else
        cp -- "$template/update.sh" script
    fi
    sed -e "s/@CONTROLLER@/$controller_digest/g" \
        -e "s/@PAYLOAD@/$(digest firmware.bin)/g" \
        -e "s/@INFO@/$(digest legacy.info)/g" \
        -e "s/@STAGED@/$(digest staged)/g" \
        script > update.sh
    rm script
    chmod 0755 update.sh
    printf 'name=Deneb\nversion=%s\nmode=%s\n' "$os_version" "$mode" > manifest.txt
    # No owner names: tar would take them from this host, and a rebuild on
    # a host that names user or group 0 differently would not match.
    tar --format=ustar --owner=0 --group=0 --numeric-owner --mtime=@0 -cf package \
        update.sh manifest.txt firmware.bin legacy.info
    [[ $(tar -tf package) == $'update.sh\nmanifest.txt\nfirmware.bin\nlegacy.info' ]] ||
        fail 'unexpected package members'
)
name=$(archive_name "$mode")
archive_sha=$(digest "$scratch/package")
if (( $# == 6 )); then
    [[ -f $6 && ! -L $6 && $6 != - ]] || fail 'expected a regular signing key'
    archive_record "$mode" "$archive_sha" > "$scratch/record"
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
