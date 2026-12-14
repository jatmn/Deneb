#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Private, supervised initial install only. Never run a member of the input.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/check-image-update.sh
source "$here/check-image-update.sh"
[[ $# == 4 && ( $1 == --verify-only || $1 == --install ) ]] ||
    fail 'usage: build-first-install.sh --verify-only|--install SIGNED_UPDATE TRUSTED_PUBLIC_KEY NEW_DIRECTORY'
umask 077
scratch=$(mktemp -d)
trap 'rm -rf -- "$scratch"' EXIT
verify_signed_update "$2" "$3" "$scratch"
if [[ $1 == --install ]]; then
    # Signing a development preview for the stock check must never turn
    # it into an installable image. Only a future persistent profile can
    # opt in, inside the authenticated filesystem.
    image=$scratch/payload
    offset=$((64 + $(word 12)))
    (
        ulimit -v 262144
        timeout -k 2 15 unsquashfs -processors 1 -data-queue 4 -frag-queue 4 \
            -no-wildcards -offset "$offset" -cat "$image" etc/deneb/first-install
    ) | head -c 64 > "$scratch/profile" || fail 'image not built for persistent installation'
    printf 'ultimaker,um2-connect-v1\n' | cmp -s - "$scratch/profile" ||
        fail 'image not built for persistent installation'
fi

# Add a second fwtool information record for the installed 18.06 reader.
# CRC covers all preceding bytes, including the original printer metadata.
be32() {
    local n=$1 shift octet
    for shift in 24 16 8 0; do
        printf -v octet '%03o' "$((n >> shift & 255))"
        printf '%b' "\\$octet"
    done
}
digest() { sha256sum < "$1" | cut -c1-64; }
(
    cd "$scratch"
    mv payload firmware.bin
    head -c 8 /dev/zero > legacy.info
    printf '%s\n' '{"metadata_version":"1.0","supported_devices":["omega2p"]}' >> legacy.info
    length=$(stat -c %s legacy.info)
    cat firmware.bin legacy.info > staged
    crc=$(crc32 staged)
    {
        printf FWx0
        be32 "$((16#$crc ^ 0xffffffff))"
        be32 0x01000000
        be32 "$((length + 16))"
    } >> legacy.info
    cat firmware.bin legacy.info > staged
    (( $(stat -c %s staged) <= 0x1f30000 )) || fail 'legacy trailer crosses firmware boundary'
    sed -e "s/@CONTROLLER@/$controller_digest/g" \
        -e "s/@PAYLOAD@/$(digest firmware.bin)/g" \
        -e "s/@INFO@/$(digest legacy.info)/g" \
        -e "s/@STAGED@/$(digest staged)/g" \
        "$here/../packages/first-install/update.sh" > update.sh
    if [[ $1 == --install ]]; then
        # Only a separately built install package can dispatch a write.
        # Do not remove the RAM copy after the asynchronous ubus handoff.
        cat >> update.sh <<'APPLY'
trap - EXIT
exec /sbin/sysupgrade -n "$candidate"
APPLY
    fi
    chmod 0755 update.sh
    printf 'name=Deneb\nversion=%s\nmode=%s\n' "$os_version" "${1#--}" > manifest.txt
    tar --format=ustar --owner=0 --group=0 --mtime=@0 -cf package \
        update.sh manifest.txt firmware.bin legacy.info
    [[ $(tar -tf package) == $'update.sh\nmanifest.txt\nfirmware.bin\nlegacy.info' ]] ||
        fail 'unexpected package members'
)
name=Deneb_verify_only.img
if [[ $1 == --install ]]; then name=Deneb_install.img; fi
mkdir -- "$4"
cp -- "$scratch/package" "$4/.package"
printf '%s  %s\n' "$(digest "$scratch/package")" "$name" > "$4/SHA256SUMS"
cmp "$scratch/package" "$4/.package"
mv -- "$4/.package" "$4/$name"
(cd -- "$4" && sha256sum -c SHA256SUMS)
