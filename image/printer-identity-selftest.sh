#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Host test of the first-boot step that gives a printer its ID and name
# (image/files/etc/uci-defaults/20-deneb-identity). It runs the step the
# way OpenWrt's /etc/init.d/boot does, on copies of the image's own
# settings files. A stand-in takes uci's place. A real uci on PATH is
# tested as well.
set -euo pipefail

script_dir=$(cd "$(dirname "$0")" && pwd)
repo_root=$(cd "$script_dir/.." && pwd)
step=20-deneb-identity
hook="$script_dir/files/etc/uci-defaults/$step"
tmp=$(mktemp -d)
tmp=$(cd "$tmp" && pwd)
trap 'rm -rf -- "$tmp"' EXIT

fail() {
    printf 'FAIL: %s\n' "$*" >&2
    exit 1
}
[[ -f $hook ]] || fail "the image has no first-boot step for the printer's ID and name"

# 1. The step uses the settings the services read.
for reader in common/print/printer_identity.c web/src/api_cluster.c dfsvc/src/main.c; do
    for key in ultimaker.option.host_guid deneb.system.guid; do
        grep -Fq "\"$key\"" "$repo_root/$reader" || fail "$reader does not read $key"
        [[ $(grep -v '^[[:space:]]*#' "$hook" | tr -d '\n') == *"get $key "* ]] || fail "the step does not check $key"
    done
done
echo 'PASS: the step checks the settings the services read'

# 2. Run it.
root="$tmp/root"
net="$root/net/eth0"
real_uci=$(command -v uci || true)

make_uci() {
    mkdir -p "$root/bin"
    if [[ $uci == real ]]; then
        # -t, not -P: with -P, uci accepts a commit and writes nothing.
        printf '#!/bin/sh\nexec "%s" -c "%s" -C "%s" -t "%s" "$@"\n' \
            "$real_uci" "$root/config" "$root/none" "$root/delta" > "$root/bin/uci"
    else
        # Reads the settings files, keeps changes beside them.
        cat > "$root/bin/uci" <<'STANDIN'
#!/bin/sh
root=$(cd "$(dirname "$0")/.." && pwd)
if [ "$1" = -q ]; then shift; fi
package=${2%%.*}
options() {
    awk -v q="'" '
        $1 == "config" {
            section = $3 == "" ? "@" $2 "[" count[$2]++ "]" : $3
            gsub(q, "", section)
            print section "=" $2
        }
        $1 == "option" { value = $3; gsub(q, "", value); print section "." $2 "=" value }
    ' "$root/config/$1"
    cat "$root/saved/$1" "$root/delta/$1" 2> /dev/null
}
# The last change of an option counts. "-NAME" is a deleted one.
current() {
    options "$1" | awk '
        /^-/ { delete value[substr($0, 2)]; next }
        { at = index($0, "="); value[substr($0, 1, at - 1)] = substr($0, at + 1) }
        END { for (name in value) print name "=" value[name] }'
}
case "$1" in
get)
    current "$package" | awk -v key="${2#*.}=" '
        index($0, key) == 1 { value = substr($0, length(key) + 1); found = 1 }
        END { if (found) print value; exit !found }'
    ;;
show) current "$2" | sed "s/^/$2./; s/=\(.*\)/='\1'/" ;;
set)
    [ ! -e "$root/set-fails" ] || exit 1
    echo "${2#*.}" >> "$root/delta/$package"
    ;;
delete)
    [ ! -e "$root/set-fails" ] || exit 1
    echo "-${2#*.}" >> "$root/delta/$package"
    ;;
commit)
    [ ! -e "$root/commit-fails" ] || exit 1
    for file in "$root"/delta/*; do
        [ -e "$file" ] && [ "${file##*/}" = "${2:-${file##*/}}" ] || continue
        cat "$file" >> "$root/saved/${file##*/}"
        rm "$file"
    done
    ;;
*) exit 1 ;;
esac
STANDIN
    fi
    chmod +x "$root/bin/uci"
}

# usage: make_root [ADDRESS [TYPE]]  (no address: no Ethernet port)
make_root() {
    rm -rf -- "$root"
    mkdir -p "$root/config" "$root/saved" "$root/delta" "$root/uci-defaults"
    cp "$script_dir"/files/etc/config/{system,network} "$root/config/"
    cp "$script_dir/packages/deneb-ui/files/deneb.config" "$root/config/deneb"
    cp "$script_dir/packages/deneb-dfsvc/files/ultimaker.config" "$root/config/ultimaker"
    make_uci
    if [[ -n ${1-} ]]; then
        mkdir -p "$net"
        echo "$1" > "$net/address"
        echo "${2-0}" > "$net/addr_assign_type"
    fi
    new_image
}
# An update brings the step back and keeps the settings.
new_image() {
    sed "s|^ETHERNET=.*|ETHERNET=$net|" "$hook" > "$root/uci-defaults/$step"
    grep -Fxq "ETHERNET=$net" "$root/uci-defaults/$step" || fail "could not redirect the step's path"
}
# uci_apply_defaults of OpenWrt 25.12, which sources each file in a subshell.
boot() {
    # shellcheck disable=SC2016
    PATH="$root/bin:$PATH" $shell -c 'cd "$1" || exit
        applied=""
        for file in $(ls); do
            ( . "./$(basename $file)" ) && applied="$applied $file"
        done
        uci commit
        rm -f $applied' sh "$root/uci-defaults" > "$root/log" 2>&1 || fail "$label: the boot stopped"
}
value() {
    "$root/bin/uci" -q get "$1" || echo unset
}
# usage: expect ID NAME gone|again [LOG]
expect() {
    local id name state=gone
    id=$(value deneb.system.guid)
    name=$(value 'system.@system[0].hostname')
    [[ $id == "$1" ]] || fail "$label: ID is $id, expected $1"
    [[ $name == "$2" ]] || fail "$label: name is $name, expected $2"
    if [[ -e $root/uci-defaults/$step ]]; then state=again; fi
    [[ -z $(find "$root/delta" -type f -size +0) ]] || fail "$label: changes were not saved"
    [[ $state == "$3" ]] || fail "$label: next boot is $state, expected $3"
    if [[ -n ${4-} ]]; then
        grep -Fq -- "$4" "$root/log" || fail "$label: log lacks: $4"
    else
        [[ ! -s $root/log ]] || fail "$label: unexpected output: $(< "$root/log")"
    fi
}
expect_wifi_name() {
    local wifi
    wifi=$(value network.wwan.hostname)
    [[ $wifi == "$1" ]] || fail "$label: the Wi-Fi name is $wifi, expected $1"
}
set_option() {
    "$root/bin/uci" set "$1" && "$root/bin/uci" commit "${1%%.*}"
}

run_cases() {
    local id=00000000-0000-0000-0000-40a36bc0ffee name=Deneb-2C-FFEE bad key
    label="$shell, $uci uci"

    make_root 40:a3:6b:c0:ff:ee
    [[ $(value 'system.@system[0].hostname') == deneb ]] || fail "$label: the image's default name is not deneb"
    boot
    expect "$id" "$name" gone
    [[ $name =~ ^[A-Za-z][A-Za-z0-9-]{0,62}$ ]] || fail "$name is not a valid hostname"
    boot
    expect "$id" "$name" gone
    # The same settings after an update, even with another address.
    new_image
    echo 40:a3:6b:c0:00:01 > "$net/address"
    boot
    expect "$id" "$name" gone

    # Leading zeros stay. A programmed local address is used, as it is by
    # UltiMaker's firmware.
    make_root 00:03:7f:00:00:0a
    boot
    expect 00000000-0000-0000-0000-00037f00000a Deneb-2C-000A gone
    make_root 02:11:22:33:44:55
    boot
    expect 00000000-0000-0000-0000-021122334455 Deneb-2C-4455 gone

    # An ID under either key stays, and the default name is still replaced.
    make_root 40:a3:6b:c0:ff:ee
    set_option ultimaker.option.host_guid=11111111-2222-3333-4444-555555555555
    boot
    expect unset "$name" gone
    [[ $(value ultimaker.option.host_guid) == 11111111-2222-3333-4444-555555555555 ]] ||
        fail "$label: host_guid changed"
    make_root 40:a3:6b:c0:ff:ee
    set_option deneb.system.guid=11111111-2222-3333-4444-555555555555
    boot
    expect 11111111-2222-3333-4444-555555555555 "$name" gone

    # A name the owner set stays, also when it is the default's word.
    make_root 40:a3:6b:c0:ff:ee
    set_option 'system.@system[0].hostname=Workshop'
    boot
    expect "$id" Workshop gone
    for key in network.wwan.hostname network.lan.hostname; do
        make_root 40:a3:6b:c0:ff:ee
        set_option "$key=deneb"
        boot
        expect "$id" deneb gone
        [[ $(value "$key") == deneb ]] || fail "$label: $key changed"
        # Another name there does not make "deneb" a choice.
        make_root 40:a3:6b:c0:ff:ee
        set_option "$key=Ultimaker-2C"
        boot
        expect "$id" "$name" gone
        expect_wifi_name unset
    done

    # The name wifi.txt used to give every printer goes, also when the ID and
    # name are set. It stays when it is the hostname too: the owner chose it.
    make_root
    set_option "deneb.system.guid=$id"
    set_option 'system.@system[0].hostname=Workshop'
    set_option network.wwan.hostname=Ultimaker-2C
    boot
    expect "$id" Workshop gone
    expect_wifi_name unset
    make_root 40:a3:6b:c0:ff:ee
    set_option 'system.@system[0].hostname=Ultimaker-2C'
    set_option network.wwan.hostname=Ultimaker-2C
    boot
    expect "$id" Ultimaker-2C gone
    expect_wifi_name Ultimaker-2C

    # Without a usable address nothing is invented. A later boot tries again.
    # Type 1 is an address the kernel made up for this boot.
    for bad in '' '00:00:00:00:00:00 0' 'ff:ff:ff:ff:ff:ff 0' '01:00:5e:00:00:01 0' '40:a3:6b:c0:ff 0' \
        '40:a3:6b:c0:ff:ee:01 0' 'unknown 0' '42:a3:6b:c0:ff:ee 1'; do
        # shellcheck disable=SC2086
        make_root $bad
        label="$shell, $uci uci, address '$bad'"
        boot
        expect unset deneb again 'no usable Ethernet address'
        mkdir -p "$net"
        echo 40:a3:6b:c0:ff:ee > "$net/address"
        echo 0 > "$net/addr_assign_type"
        boot
        expect "$id" "$name" gone
    done
    # With both set there is nothing to do, so a missing port is no fault.
    make_root
    label="$shell, $uci uci, both set, no port"
    set_option "deneb.system.guid=$id"
    set_option 'system.@system[0].hostname=Workshop'
    boot
    expect "$id" Workshop gone

    # Settings that cannot be saved: the boot goes on and tries again.
    [[ $uci == stand-in ]] || return 0
    for bad in set-fails commit-fails; do
        make_root 40:a3:6b:c0:ff:ee
        label="$shell, $uci uci, $bad"
        touch "$root/$bad"
        boot
        [[ -e $root/uci-defaults/$step ]] || fail "$label: the step was removed"
        grep -Fq 'could not save deneb.system.guid' "$root/log" || fail "$label: nothing logged"
        # A restart empties /tmp, where uci keeps unsaved changes.
        rm -f "$root/$bad" "$root"/delta/*
        boot
        expect "$id" "$name" gone
        # The same when the old Wi-Fi name is all that is left to do.
        new_image
        set_option network.wwan.hostname=Ultimaker-2C
        touch "$root/$bad"
        boot
        [[ -e $root/uci-defaults/$step ]] || fail "$label: the step was removed with the Wi-Fi name left"
        grep -Fq 'could not remove network.wwan.hostname' "$root/log" || fail "$label: nothing logged for the Wi-Fi name"
        rm -f "$root/$bad" "$root"/delta/*
        boot
        expect "$id" "$name" gone
        expect_wifi_name unset
    done
}

shells=(sh)
if command -v busybox > /dev/null && busybox sh -c : 2> /dev/null; then shells+=('busybox sh'); fi
ucis=(stand-in)
if [[ -n $real_uci ]]; then ucis+=(real); fi
for shell in "${shells[@]}"; do
    for uci in "${ucis[@]}"; do
        run_cases
        printf 'PASS: first boots under %s with the %s uci\n' "$shell" "$uci"
    done
done
