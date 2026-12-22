#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Compare the candidate with the local kernel and board-audited device tree.
# With an installed rootfs, also check the services and use a temporary key
# to build and verify the signed update and the verification archive.
# --installable declares the image with a writable firmware partition. For
# it the install archive is built, compared and removed here, and nothing
# runs it. For every other image the builder must refuse to make one.
# The install builder needs a device tree compiler: dtc or DENEB_DTC.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/check-image-update.sh
source "$here/check-image-update.sh"
installable=0
if [[ ${1-} == --installable ]]; then
    installable=1
    shift
fi
[[ $# == 4 || ( $# == 3 && $installable == 0 ) ]] ||
    fail 'usage: check-install-candidate.sh SYSUPGRADE RAW_KERNEL AUDITED_DTB [INSTALLED_ROOTFS]
       check-install-candidate.sh --installable SYSUPGRADE RAW_KERNEL AUDITED_DTB INSTALLED_ROOTFS'
for file in "$1" "$2" "$3"; do
    [[ -f $file && -s $file && ! -L $file ]] || fail 'missing regular build product'
done
umask 077
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
head -c $((0x1f30000 + 1)) -- "$1" > "$tmp/image"
verify_layout "$tmp/image" "$tmp"
verify_controller "$tmp/image" "$tmp"
# The kernel runs from after the 64-byte uImage header to the filesystem.
dd if="$tmp/image" of="$tmp/kernel" iflag=count_bytes,skip_bytes skip=64 \
    count="$((squashfs_offset - 64))" status=none
cat -- "$2" "$3" > "$tmp/expected"
timeout 30 xz --memlimit-decompress=64MiB --format=lzma -dc "$tmp/kernel" |
    cmp - "$tmp/expected" || fail 'unexpected kernel or DTB'
echo 'PASS: printer SquashFS contains the pinned controller file and matches the kernel and audited DTB'

if [[ $# == 4 ]]; then
    # Match the first-boot inputs audited by check-image-policy.sh and
    # build.sh against the final filesystem, including the preinit hooks
    # that run before network startup. Never mount it or run a member.
    [[ -d $4 && ! -L $4 ]] || fail 'expected audited installed root directory'
    for member in usr/bin/deneb-{printsvc,storage-status,ui,api,mdns,dfsvc} usr/sbin/deneb-motion-firmware-verify \
                  etc/init.d/deneb-{printsvc,ui,api,web,mdns,dfsvc} usr/libexec/deneb-web-certificate \
                  etc/config/{network,wireless,dropbear,deneb} etc/deneb/{lighttpd.conf,version} \
                  lib/preinit/{00_preinit.conf,10_indicate_preinit,30_failsafe_wait,40_run_failsafe_hook}; do
        expected="$4/$member"
        [[ -f $expected && ! -L $expected ]] || fail "expected regular installed file: $member"
        # Preinit sources its hooks. Only programs and init scripts need +x.
        if [[ $member == usr/* || $member == etc/init.d/* ]]; then
            [[ -x $expected ]] || fail "installed file is not executable: $member"
        fi
        # Bound the scratch file even for an oversized member. Keep read
        # failures distinct from cmp exiting early on different bytes.
        bytes=$(stat -c %s -- "$expected")
        read_squashfs "$tmp/image" "$squashfs_offset" -cat "$member" |
            head -c "$((bytes + 1))" > "$tmp/member" || fail "cannot read SquashFS member: $member"
        cmp -s "$tmp/member" "$expected" || fail "installed payload mismatch: $member"
    done
    # Compare every start/stop link with the audited tree. Listing numeric
    # metadata reads the link targets without following or extracting them.
    links="$4/etc/rc.d"
    [[ -d $links && ! -L $links ]] || fail 'missing installed service links'
    find "$links" -mindepth 1 -maxdepth 1 -printf '%y %f %l\n' | sort > "$tmp/links"
    [[ -s $tmp/links ]] || fail 'empty installed service links'
    # A normal OpenWrt list is only a few KiB. Bound the sort input too.
    list_ok=1
    read_squashfs "$tmp/image" "$squashfs_offset" -lln etc/rc.d | head -c 65537 > "$tmp/list" || list_ok=0
    # A truncated producer may also report SIGPIPE. Diagnose the size first.
    bytes=$(stat -c %s "$tmp/list")
    (( bytes <= 65536 )) || fail 'oversized installed service links listing'
    (( list_ok )) || fail 'cannot read installed service links'
    awk '
        $1 ~ /^d/ && $6 ~ /^squashfs-root(\/etc(\/rc\.d)?)?$/ && NF == 6 { next }
        $1 !~ /^l/ || NF != 8 || $7 != "->" || !sub(/^squashfs-root\/etc\/rc\.d\//, "", $6) { exit 1 }
        { print "l", $6, $8 }
    ' "$tmp/list" | sort | cmp -s - "$tmp/links" || fail 'installed service links differ from audited root'
    size=$(stat -c %s "$tmp/image")
    printf 'PASS: installed services match, %d of %d firmware bytes used (%d bytes left before partition end)\n' \
        "$size" "$((0x1f30000))" "$((0x1f30000 - size))"

    # Exercise both packaging paths on the snapshot that passed every audit.
    # This throwaway key has no release authority. Sign the version the image
    # reports, as image/version.sh metadata gives it: 0.0.0 for a test build.
    unset TAR_OPTIONS
    openssl genpkey -algorithm ED25519 -out "$tmp/private"
    openssl pkey -in "$tmp/private" -pubout -out "$tmp/public"
    signed_version=$(deneb_version_metadata "$(image_version "$tmp/image" "$tmp")")
    bash "$here/prepare-image-update.sh" "$tmp/image" "$tmp/private" "$signed_version" 2022.4.4 "$tmp/update-dir"
    update="$tmp/update-dir/test.deneb"
    mkdir "$tmp/verified"
    verify_signed_update "$update" "$tmp/public" "$tmp/verified"
    cmp -s "$tmp/image" "$tmp/verified/payload" || fail 'signed update differs from audited image'

    bash "$here/build-first-install.sh" --verify-only "$update" "$tmp/public" "$tmp/first" \
        --sign-archive "$tmp/private"
    if (( installable )); then
        bash "$here/build-first-install.sh" --install "$update" "$tmp/public" "$tmp/install" \
            --sign-archive "$tmp/private"
    elif bash "$here/build-first-install.sh" --install "$update" "$tmp/public" "$tmp/install" \
            --sign-archive "$tmp/private" > "$tmp/refusal" 2>&1; then
        fail 'built an install archive for an image that was not declared installable'
    elif [[ -e $tmp/install ]] ||
         ! grep -Fq '(firmware) is read-only in an installable image' "$tmp/refusal"; then
        cat "$tmp/refusal" >&2
        fail 'the install builder refused this image for another reason than its read-only firmware partition'
    fi
    rm -- "$tmp/private"
    archive="$tmp/first/Deneb_verify_only.img"
    bash "$here/check-first-install.sh" --signature "$archive" "$archive.sig" "$tmp/public"
    bash "$here/check-first-install.sh" "$archive" "$update" "$tmp/public"
    # Stream only the known firmware member of the verified local rebuild.
    tar -xOf "$archive" firmware.bin | cmp -s - "$tmp/image" ||
        fail 'first-install firmware differs from audited image'
    printf 'PASS: signed update (%s bytes) and verification archive (%s bytes) match the audited image\n' \
        "$(stat -c %s "$update")" "$(stat -c %s "$archive")"
    if (( ! installable )); then
        echo 'PASS: no install archive: the firmware partition of this image is read-only'
        exit 0
    fi
    # The same image in the package that would write it. Each package must
    # fail the other's checks, so one can never stand in for the other.
    install="$tmp/install/Deneb_install.img"
    bash "$here/check-first-install.sh" --install --signature "$install" "$install.sig" "$tmp/public"
    bash "$here/check-first-install.sh" --install "$install" "$update" "$tmp/public"
    if bash "$here/check-first-install.sh" "$install" "$update" "$tmp/public" >/dev/null 2>&1 ||
       bash "$here/check-first-install.sh" --signature "$install" "$install.sig" "$tmp/public" >/dev/null 2>&1 ||
       bash "$here/check-first-install.sh" --install --signature "$archive" "$archive.sig" "$tmp/public" >/dev/null 2>&1; then
        fail 'a first-install archive passed as the other kind'
    fi
    tar -xOf "$install" firmware.bin | cmp -s - "$tmp/image" ||
        fail 'install archive firmware differs from audited image'
    printf 'PASS: install archive (%s bytes) matches the audited image. HOST only, removed here, nothing written\n' \
        "$(stat -c %s "$install")"
fi
