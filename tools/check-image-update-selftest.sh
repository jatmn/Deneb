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

# Rehearse the Deneb contribution to OpenWrt's normal config backup. Use
# synthetic files only. These fixtures must never select paths on the host.
keep="$here/../image/files/lib/upgrade/keep.d/deneb"
deneb=(etc/deneb/{card.cid,setup-v1.complete,tls/server.pem,web-auth.conf})
files=("${deneb[@]}" etc/config/{deneb,dropbear,network,system,wireless}
       etc/shadow etc/dropbear/authorized_keys etc/dropbear/dropbear_{ecdsa,ed25519,rsa}_host_key)
boot=(etc/rc.d/K50dropbear etc/rc.d/S19dropbear)
printf '/%s\n' "${deneb[@]}" "${boot[@]}" www/deneb | sort > expected
sed '/^[[:space:]]*$/d; /^#/d' "$keep" | sort > actual
diff -u expected actual || fail 'unexpected update settings selection'
# The image-policy audit checks these three upstream selections in the rootfs.
mapfile -t paths < <(sed 's,^/,,' actual)
paths+=(etc/config etc/dropbear etc/shadow)
mkdir -p old/{etc/{config,deneb/tls,dropbear,rc.d},www,usr/share/deneb/empty,home/3D}
for path in "${files[@]}"; do printf 'saved %s\n' "$path" > "old/$path"; done
: > old/etc/deneb/setup-v1.complete
for path in "${boot[@]}"; do ln -s ../init.d/dropbear "old/$path"; done
ln -s ../usr/share/deneb/empty old/www/deneb
touch old/etc/deneb/{lighttpd.conf,card.cid.tmp} old/home/3D/unrelated old/usr/share/deneb/empty/page

# As in sysupgrade, select files and symlinks, then pass relative names
# to tar. Skip absent settings. Never carry over a previous release's Web
# files or transient data.
for new in ssh-on ssh-off; do
    if [[ $new == ssh-off ]]; then
        for path in "${boot[@]}"; do rm "old/$path"; done
        ln -sfn ../usr/share/deneb/www old/www/deneb
        echo "option enable '0'" > old/etc/config/dropbear
    else
        echo "option enable '1'" > old/etc/config/dropbear
    fi
    (
        cd old
        for path in "${paths[@]}"; do
            if [[ -L $path || -e $path ]]; then find "$path" \( -type f -o -type l \); fi
        done
    ) | sort -u > selected
    tar czf settings.tgz -C old -T selected
    mkdir -p "$new"/{www,etc/config,usr/share/deneb/www,usr/share/deneb/empty}
    ln -s ../usr/share/deneb/www "$new/www/deneb"
    echo defaults > "$new/etc/config/deneb"
    tar xzf settings.tgz -C "$new"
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
    (cd "$new" && find . \( -type f -o -type l \) -printf '%P\n' | sort) | diff -u selected -
done
echo 'PASS: settings, setup, card receipt, service links and Web visibility survive a host archive round trip'
