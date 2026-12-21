#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/rehearse-install-selftest.sh
source "$here/rehearse-install-selftest.sh"
rootfs=
if (( $# )); then
    [[ $# == 2 && $1 == --rootfs ]] || fail 'usage: check-image-update-selftest.sh [--rootfs DIR]'
    rootfs=$(realpath -e -- "$2")
    [[ -d $rootfs && $rootfs != / ]] || fail 'expected an image root directory'
fi
umask 077
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
openssl genpkey -algorithm ED25519 -out private
openssl pkey -in private -pubout -out public
controller_path=usr/share/deneb/motion-controller/stock/cygnus-marlin.hex
mkdir -p "tree/$(dirname "$controller_path")"
cp "$here/../motion-controller/stock/cygnus-marlin.hex" "tree/$controller_path"
mkdir -p tree/etc/deneb && echo 1.10.0 > tree/etc/deneb/version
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
expect_failure() {
    if check "${@:2}"; then fail "accepted $1"; fi
    grep -Fq "$1" result || { cat result; exit 1; }
}
refuse() {
    expect_failure "$1" update public 1.9.9 2022.4.4
    if (( $# > 1 )); then classified update "$2"; fi
}
# check-image-update.sh takes its verdicts from the shared C rules. Check
# the kind as well as the message, through the same host driver.
openssl pkey -pubin -in public -outform DER -out public.der
mkdir classifier-scratch
# The printer verifies with OpenWrt's usign and the image's key file. With
# DENEB_USIGN naming a usign binary, such as the one the OpenWrt build makes
# from the image's usign source, every file below must get the same full
# result from both verifiers.
usign=${DENEB_USIGN:-}
usign_checks=0
if [[ -n $usign ]]; then
    [[ -f $usign && -x $usign ]] || fail "DENEB_USIGN is not an executable file: $usign"
    bash "$here/../image/update-key.sh" public 'Deneb update test key' > public.usign
fi
classified() {
    local result usign_result
    result=$(install_file_check classifier-scratch classify "$1" public.der classifier-scratch) || true
    grep -Fxq "kind=$2" <<< "$result" || fail "C classifier: $1 is ${result%%$'\n'*}, expected $2"
    if [[ -n $usign ]]; then
        usign_result=$(install_file_check classifier-scratch classify-usign "$1" "$usign" public.usign) || true
        [[ $usign_result == "$result" ]] ||
            fail "usign verifier: $1 is ${usign_result%%$'\n'*}, openssl gives ${result%%$'\n'*}"
        usign_checks=$((usign_checks + 1))
    fi
}
# Add the group order L to the signature's S. usign alone accepts the
# result. RFC 8032 and openssl refuse it, and so must the printer.
malleate() {
    local -a s l=(237 211 245 92 26 99 18 88 214 156 247 162 222 249 222 20 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 16)
    local carry=0 out='' i v
    read -ra s <<< "$(tail -c 32 "$1" | od -An -v -tu1 | tr '\n' ' ')"
    for ((i = 0; i < 32; i++)); do
        v=$((s[i] + l[i] + carry))
        carry=$((v >> 8))
        out+=$(printf '\\x%02x' $((v & 255)))
    done
    head -c -32 "$1"
    printf '%b' "$out"
}
product ultimaker_um2-connect
bash "$here/prepare-image-update.sh" image private 1.10.0 2022.4.4 output
cp output/test.deneb update
classified update deneb-signed-valid
# A correct file under an unrelated name, and a wrong file under the update name.
cp update notes.txt
classified notes.txt deneb-signed-valid
cp image Deneb.deneb
classified Deneb.deneb raw-openwrt
# A damaged, cut or malleated signature, and a signature by another key.
cp update signature-flipped.deneb
printf '%b' "\\$(printf '%03o' "$(( $(tail -c 1 update | od -An -tu1) ^ 1 ))")" |
    dd of=signature-flipped.deneb bs=1 seek=$(( $(stat -c %s update) - 1 )) conv=notrunc status=none
classified signature-flipped.deneb deneb-bad-signature
head -c -1 update > signature-cut.deneb
classified signature-cut.deneb unknown
{ head -c -64 update; head -c 64 /dev/zero; } > signature-zero.deneb
classified signature-zero.deneb deneb-bad-signature
malleate update > signature-malleated.deneb
classified signature-malleated.deneb deneb-bad-signature
openssl genpkey -algorithm ED25519 -out other
head -c -64 update > other-signed
openssl pkeyutl -sign -inkey other -rawin -in other-signed -out other-signature
cat other-signed other-signature > other-key.deneb
classified other-key.deneb deneb-bad-signature
# Replay: an older signed release renamed as the newer one keeps its own
# signed version, so the version rule still sees the older release. The
# older image reports its own version, as prepare-image-update.sh requires.
mv image image-1.10.0
echo 1.9.0 > tree/etc/deneb/version
product ultimaker_um2-connect
bash "$here/prepare-image-update.sh" image private 1.9.0 2022.4.4 older
echo 1.10.0 > tree/etc/deneb/version
mv image-1.10.0 image
cp older/test.deneb Deneb-1.10.0.deneb
classified Deneb-1.10.0.deneb deneb-signed-valid
grep -Fxq os=1.9.0 <<< "$(install_file_check classifier-scratch classify Deneb-1.10.0.deneb public.der classifier-scratch)" ||
    fail 'renamed release changed its signed version'
check Deneb-1.10.0.deneb public 1.9.9 2022.4.4 || { cat result; fail 'renamed older release refused'; }
grep -Fq 'OS=keep controller=keep' result || fail 'renamed older release offered as an upgrade'
if [[ -n $usign ]]; then
    # A verifier that cannot run gives no verdict on the file.
    usign_result=$(install_file_check classifier-scratch classify-usign update "$usign" missing.pub) && fail 'missing key accepted'
    grep -Fxq kind=read-error <<< "$usign_result" || fail 'missing key gave a verdict'
fi
check update public 1.9.9 2022.4.4
grep -Fq 'OS=upgrade controller=keep' result
check update public 1.10.1 1.9.9
grep -Fq 'OS=keep controller=upgrade' result
check update public 1.10.0 2022.4.5
grep -Fq 'OS=keep controller=keep' result
# The installed versions follow the same C version rule.
expect_failure 'version components' update public 1.9 2022.4.4
expect_failure 'version components' update public 1.9.9 2022.04.4

# Model a preboot capture with the original image, independently of the
# checker's unpacking. Include the final fwtool byte, exclude the next byte.
truncate -s 33554432 before.bin preboot.bin
dd if=image of=preboot.bin bs=65536 seek=5 conv=notrunc status=none
bytes=$(stat -c %s image)
end=$((0x50000 + bytes))
printf X | dd of=preboot.bin bs=1 seek="$end" conv=notrunc status=none
readback=(--compare-preboot update public before.bin preboot.bin)
check "${readback[@]}"
grep -Fq "Signed Deneb OS 1.10.0, payload SHA-256 $(sha256sum < image | cut -c1-64)." result
grep -Fq "Protected regions unchanged. All $bytes payload bytes match Deneb." result
grep -Fq 'Firmware tail after payload unchecked.' result
grep -Fxq 'payload=changed_to_deneb Previous firmware payload differed. Boot unverified.' result
dd if=image of=before.bin bs=65536 seek=5 conv=notrunc status=none
check "${readback[@]}"
grep -Fxq 'payload=unchanged Deneb already matched. No write shown.' result
for offset in 0x4ffff 0x50000 "$((end - 1))" 0x1f80000; do
    cp before.bin preboot.bin
    # Flip one bit so even a matching marker byte cannot hide the change.
    byte=$(od -An -tu1 -j "$offset" -N1 before.bin)
    printf '%b' "\\$(printf '%03o' "$((byte ^ 1))")" |
        dd of=preboot.bin bs=1 seek="$((offset))" conv=notrunc status=none
    case $offset in
        0x4ffff) reason='factory data differs' ;;
        0x1f80000) reason='user partition differs' ;;
        *) reason='readback firmware payload differs from Deneb' ;;
    esac
    expect_failure "$reason" "${readback[@]}"
done
expect_failure 'supply separate' --compare-preboot update public before.bin before.bin
truncate -s 33554431 preboot.bin
expect_failure '32 MiB after dump' "${readback[@]}"
expect_failure 'usage:' --compare-preboot update public before.bin
printf X | dd of=update bs=1 seek=35 conv=notrunc status=none
expect_failure 'invalid signature' "${readback[@]}"
echo 'PASS: signed Deneb preboot comparison, protected regions and exact payload boundaries'
refuse 'invalid signature' deneb-bad-signature
cp image update
refuse 'invalid signature' raw-openwrt
tar -cf update image
refuse 'invalid signature' unknown
sign_fixture onion,omega2p 1.10.0
refuse 'invalid update metadata' wrong-board-or-layout
sign_fixture ultimaker,um2-connect 01.2.3
refuse 'version components' wrong-board-or-layout
product onion_omega2p
sign_fixture ultimaker,um2-connect 1.10.0
refuse 'printer profile' wrong-board-or-layout
sign_fixture ultimaker,um2-connect 1.10.0 wrong
refuse "controller package version" wrong-board-or-layout
sign_fixture ultimaker,um2-connect 1.10.0 duplicate
refuse 'invalid update metadata' wrong-board-or-layout
printf x >> "tree/$controller_path"
product ultimaker_um2-connect
sign_fixture ultimaker,um2-connect 1.10.0
refuse 'unexpected controller content'
# The C classifier cannot read SquashFS. It relies on the signed
# controller pin, so only this host check catches changed controller bytes.
rm "tree/$controller_path"
product ultimaker_um2-connect
sign_fixture ultimaker,um2-connect 1.10.0
if check update public 1.9.9 2022.4.4; then fail 'accepted missing controller'; fi
echo 'PASS: signed offline update framing, independent versions and refusal cases'
if (( usign_checks )); then
    echo "PASS: usign and openssl gave the same result for all $usign_checks files"
else
    echo 'SKIP: comparing the printer'\''s usign verifier requires DENEB_USIGN'
fi

# Rehearse the Deneb contribution to OpenWrt's normal config backup. Use
# synthetic files only. These fixtures must never select paths on the host.
keep="$here/../image/files/lib/upgrade/keep.d/deneb"
deneb=(etc/deneb/{booted-version,card.cid,setup-v1.complete,tls/server.pem,touch-sound,startup-sound,reject-job-warnings,web-auth.conf})
files=("${deneb[@]}" etc/config/{deneb,dropbear,network,system,wireless}
       etc/shadow etc/dropbear/authorized_keys etc/dropbear/dropbear_{ecdsa,ed25519,rsa}_host_key)
boot=(etc/rc.d/K50dropbear etc/rc.d/S19dropbear)
plate=etc/deneb/plate-occupied
printf '/%s\n' "${deneb[@]}" "$plate" "${boot[@]}" www/deneb | sort > expected
sed '/^[[:space:]]*$/d; /^#/d' "$keep" | sort > actual
diff -u expected actual || fail 'unexpected update settings selection'
repo="$here/.."
cc -DDENEB_ADMIN_ROOT='"."' -I"$repo/common/print" "$repo/web/tests/admin_pages_fixture.c" \
    "$repo/common/print/"{admin_settings,background_action}.c -o pages

# OpenWrt includes every package's keep.d list. An extra one can bring
# back a receipt even when Deneb's own list is unchanged.
stage_settings_lists() {
    local root=$1 source list
    mkdir -p old/{etc,lib/upgrade/keep.d}
    for source in "$root/etc/sysupgrade.conf" "$root"/lib/upgrade/keep.d/*; do
        list=${source#"$root/"}
        [[ -f $source && ! -L $source ]] || fail "expected a regular settings list /$list"
        # Only relative fixture paths may reach find.
        awk '/^#/ || /^[[:space:]]*$/ { print; next }
             !/^\/[a-zA-Z0-9_][a-zA-Z0-9_.\/-]*$/ || /\.\./ { exit 1 }
             { print substr($0, 2) }' "$source" > "old/$list" ||
            fail "unreadable file or unsupported path in installed settings list /$list"
    done
}
select_settings() {
    # OpenWrt sorts the output even when some optional paths are absent.
    (cd old && sh -c '. ../selector; list_static_conffiles "" | sort -u') > selected || fail 'settings selector failed'
    diff -u approved selected
}
if [[ -n $rootfs ]]; then
    # Run only the reviewed list_static_conffiles function from the built
    # sysupgrade. Pin the function before redirecting its inputs into old/.
    sed -n '/^list_static_conffiles() {$/,/^}$/p' "$rootfs/sbin/sysupgrade" > selector
    echo '4e12848e721644cd588c2c2e128c323c0adfd051dcd3ae03745d38d697dec1c0  selector' |
        sha256sum -c - || fail 'review the changed OpenWrt settings selector'
    sed -i 's@/etc/sysupgrade.conf /lib/upgrade/keep.d/\*@./etc/sysupgrade.conf ./lib/upgrade/keep.d/*@' selector
    stage_settings_lists "$rootfs"
    [[ ! -e $rootfs/$plate && ! -L $rootfs/$plate ]] || fail 'preinstalled plate occupancy marker'
    for list in base-files base-files-essential deneb; do
        [[ -f old/lib/upgrade/keep.d/$list ]] || fail "missing settings list $list"
    done
    [[ -s $rootfs/usr/share/deneb/www/index.html && -d $rootfs/usr/share/deneb/empty ]] ||
        fail 'missing Web visibility target, migrate saved links before changing the layout'
fi
mkdir -p old/{etc/{config,deneb/tls,dropbear,rc.d},www,usr/share/deneb/empty,home/3D}
for path in "${files[@]}"; do printf 'saved %s\n' "$path" > "old/$path"; done
: > old/etc/deneb/setup-v1.complete
for path in "${boot[@]}"; do ln -s ../init.d/dropbear "old/$path"; done
ln -s ../usr/share/deneb/empty old/www/deneb
touch old/etc/deneb/{lighttpd.conf,card.cid.tmp} old/home/3D/unrelated old/usr/share/deneb/empty/page
# Even a matching receipt must stay behind. Model both committed and
# interrupted verification, a staged card approval and private runtime data.
# The old image's version file stays behind too: the new image brings its own.
excluded=(etc/deneb/{motion-controller-firmware.sha256,.motion-controller-firmware.sha256.new,.card-123.tmp,update-notice,.booted-version.tmp,.touch-sound.tmp,.startup-sound.tmp,.reject-job-warnings.tmp,version}
          tmp/deneb-cluster-print-job.json var/run/deneb-web-pair home/3D/deneb-print-history.json)
mkdir -p old/{tmp,var/run}
sha256sum < "$repo/motion-controller/stock/cygnus-marlin.hex" | cut -c1-64 > "old/${excluded[0]}"
cp "old/${excluded[0]}" "old/${excluded[1]}"
for path in "${excluded[@]:2}"; do printf 'private fixture\n' > "old/$path"; done

# The offline test rehearses the expected archive. Image CI also requires
# the installed OpenWrt selector to produce exactly that set of paths.
for new in ssh-on ssh-off; do
    if [[ $new == ssh-off ]]; then
        for path in "${boot[@]}"; do rm "old/$path"; done
        ln -sfn ../usr/share/deneb/www old/www/deneb
        echo "option enable '0'" > old/etc/config/dropbear
        echo 0 > old/etc/deneb/touch-sound
        echo 1 > old/etc/deneb/startup-sound
        echo 1 > old/etc/deneb/reject-job-warnings
        toggle=off
    else
        echo "option enable '1'" > old/etc/config/dropbear
        echo 1 > old/etc/deneb/touch-sound
        echo 0 > old/etc/deneb/startup-sound
        echo 0 > old/etc/deneb/reject-job-warnings
        toggle=on
    fi
    paths=("${files[@]}" www/deneb)
    # The installed service claims the plate with an empty private file.
    # Exercise both an occupied plate and an already cleared one.
    if [[ $new == ssh-on ]]; then
        : > "old/$plate"
        paths+=("${boot[@]}" "$plate")
    else
        rm "old/$plate"
    fi
    printf '%s\n' "${paths[@]}" | sort > approved
    if [[ -n $rootfs ]]; then
        select_settings || fail 'installed settings selection differs'
    else
        cp approved selected
    fi
    tar czf settings.tgz -C old -T selected
    mkdir -p "$new"/{www,etc/config,usr/share/deneb/www,usr/share/deneb/empty}
    ln -s ../usr/share/deneb/www "$new/www/deneb"
    echo defaults > "$new/etc/config/deneb"
    tar xzf settings.tgz -C "$new"
    if [[ -f old/$plate ]]; then
        [[ -f $new/$plate && ! -L $new/$plate && ! -s $new/$plate &&
           $(stat -c %a "$new/$plate") == 600 ]] || fail 'lost or changed plate occupancy marker'
    else
        [[ ! -e $new/$plate && ! -L $new/$plate ]] || fail 'invented plate occupancy marker'
    fi
    for path in "${files[@]}"; do
        cmp "old/$path" "$new/$path"
        [[ $(stat -c %a "$new/$path") == 600 ]] || fail "changed permissions on $path"
    done
    for path in "${boot[@]}" www/deneb; do
        if [[ -L old/$path ]]; then
            [[ -L $new/$path && $(readlink "$new/$path") == "$(readlink "old/$path")" ]] ||
                fail "changed update link $path"
        else
            [[ ! -L $new/$path && ! -e $new/$path ]] || fail "unexpected update link $path"
        fi
    done
    for path in "${excluded[@]}"; do
        [[ ! -e $new/$path && ! -L $new/$path ]] || fail "restored private state /$path"
    done
    (cd "$new" && find . \( -type f -o -type l \) -printf '%P\n' | sort) | diff -u approved -
    # Read the old target using the new release's actual visibility code,
    # then switch it to the opposite state and read it again.
    mkdir "$new/tmp"
    (cd "$new" && test -d www/deneb && ../pages "$toggle" && test -d www/deneb) ||
        fail 'restored Web visibility cannot be read or changed'
    echo "PASS: plate occupancy matches the pre-update state ($new)"
done
echo 'PASS: setup, touch sounds, job warning settings, card receipt, service links and Web visibility survive a host archive round trip'

# Exercise a package added after the base image was reviewed. Omitting
# extra lists would silently hide all of these unapproved files.
mkdir -p probe/{etc,lib/upgrade/keep.d}
: > probe/etc/sysupgrade.conf
printf '/%s\n' "${excluded[@]}" > probe/lib/upgrade/keep.d/extra
stage_settings_lists probe
printf '%s\n' "${excluded[@]}" | diff -u - old/lib/upgrade/keep.d/extra
if [[ -n $rootfs ]]; then
    if select_settings > unexpected; then fail 'accepted extra settings from another package'; fi
    for path in "${excluded[@]}"; do
        grep -Fxq "+$path" unexpected || fail "missed unexpected backup path /$path"
    done
    echo 'PASS: the installed settings selector exposed every extra package selection'
else
    echo 'SKIP: checking the installed settings selector requires --rootfs DIR'
fi
