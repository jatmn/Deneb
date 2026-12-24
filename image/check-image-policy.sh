#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Verify image policy invariants on the finished OpenWrt root
# filesystem and installed-package manifest:
#   - SSH server (dropbear) is installed, disabled at boot, and root has a
#     non-empty password hash in /etc/shadow (0600).
#   - Networking is client-only (DHCP clients, wpa-supplicant-mbedtls built
#     without CONFIG_AP or CONFIG_MESH, no AP mode, no AP-capable Wi-Fi daemon,
#     no DHCP/DNS server).
#   - No button hotplug driver, reset-related handlers or MT7628 PWM driver.
#   - No private key ships: no Web TLS identity, no SSH host key and no PEM
#     private key outside a program that parses one.
#   - No package signing key of the build ships: /etc/apk/keys holds only
#     the release keys of OpenWrt's keyring package, so the key OpenWrt
#     makes for each build cannot change the image.
#   - The installed filesystem carries the redacted diagnostics export on
#     the touchscreen and the paired HTTPS download, and the touchscreen's
#     empty USB print mount point. Network files and material profiles are
#     read through the same short private read-only mounts, never from a
#     shared USB path. The RAM preview never writes to or names a USB mount
#     and has no USB import.
#   - Only installed builds with --release-check carry the manual update
#     request, fixed endpoint, Web route, card and script.
#   - Only installed builds with --controller-repair hold a program that can
#     write the motion controller, and the panel notice it needs.
#   - The update signature verifier /usr/bin/usign and a well-formed trusted
#     update key are installed, and the touchscreen scan in the RAM preview
#     and the installed filesystem uses both.
#   - No file in the image holds the touchscreen install executor, and no
#     Deneb program calls sysupgrade: installation stays disabled.
#   - The first-boot step that gives the printer its ID and name is the
#     repository's file, unchanged, and no image ships with an ID.
#   - Forbidden package classes (LuCI, DHCP/DNS servers, AP daemons, router
#     PPPoE/firewall, compilers, databases, pip/setuptools) are absent.
#
# usage: image/check-image-policy.sh --rootfs DIR --manifest FILE [--installed-rootfs [--release-check] [--controller-repair]|--interactive-ram|--ethernet-ram|--avr-probe|--avr-program]

set -euo pipefail

usage() {
    printf 'usage: %s --rootfs DIR --manifest FILE [--installed-rootfs [--release-check] [--controller-repair]|--interactive-ram|--ethernet-ram|--avr-probe|--avr-program]\n' "$0" >&2
    exit 2
}

installed=0
release_check=0
controller_repair=0
preview=0
ethernet_ram=0
rootfs=''
manifest=''

avr_probe=0
avr_program=0
while [ "$#" -gt 0 ]; do
    case "$1" in
        --avr-program)
            avr_program=1
            shift
            ;;
        --avr-probe)
            avr_probe=1
            shift
            ;;
        --installed-rootfs)
            installed=1
            shift
            ;;
        --release-check)
            release_check=1
            shift
            ;;
        --controller-repair)
            controller_repair=1
            shift
            ;;
        --interactive-ram)
            preview=1
            shift
            ;;
        --ethernet-ram)
            ethernet_ram=1
            shift
            ;;
        --rootfs)
            [ "$#" -ge 2 ] || usage
            rootfs=$2
            shift 2
            ;;
        --manifest)
            [ "$#" -ge 2 ] || usage
            manifest=$2
            shift 2
            ;;
        -h|--help)
            usage
            ;;
        *)
            usage
            ;;
    esac
done

if (( avr_probe + avr_program + preview + ethernet_ram + installed > 1 )); then usage; fi
if (( (release_check || controller_repair) && !installed )); then usage; fi
if (( ethernet_ram )); then preview=1; fi
if [ -z "$rootfs" ] || [ -z "$manifest" ]; then
    usage
fi
while [ "$rootfs" != "/" ] && [ "${rootfs%/}" != "$rootfs" ]; do
    rootfs=${rootfs%/}
done
[ -d "$rootfs" ] || { printf 'FAIL: missing rootfs: %s\n' "$rootfs" >&2; exit 1; }
[ -s "$manifest" ] || { printf 'FAIL: missing or empty manifest: %s\n' "$manifest" >&2; exit 1; }

failures=0
fail() {
    printf 'FAIL [image-policy]: %s\n' "$1" >&2
    failures=$((failures + 1))
}

# The normal update archive combines Deneb's entries with OpenWrt defaults.
keep="$rootfs/lib/upgrade/keep.d"
if [[ ! -f $keep/deneb || -L $keep/deneb ]] ||
   ! cmp -s "$(dirname -- "$0")/files/lib/upgrade/keep.d/deneb" "$keep/deneb"; then
    fail "missing or changed Deneb upgrade settings list"
fi
for path in /etc/config/ /etc/dropbear/; do
    grep -Fxq "$path" "$keep/base-files" || fail "upgrade selection missing $path"
done
grep -Fxq /etc/shadow "$keep/base-files-essential" || fail "upgrade selection missing /etc/shadow"

# Each printer makes its own ID and name on the first boot. Without this
# file all printers share one of each, and so with an ID in the image.
first_boot=/etc/uci-defaults/20-deneb-identity
if [[ ! -f $rootfs$first_boot || -L $rootfs$first_boot ]] ||
   ! cmp -s "$(dirname -- "$0")/files$first_boot" "$rootfs$first_boot"; then
    fail "missing or changed first-boot printer ID and name"
fi
for config in deneb ultimaker; do
    if grep -Eqs "^[[:space:]]*option[[:space:]]+['\"]?(host_)?guid['\"]?[[:space:]]" "$rootfs/etc/config/$config"; then
        fail "printer ID in the image: /etc/config/$config"
    fi
done

# 1. SSH server installed, disabled at boot, and non-empty root password.
[ -x "$rootfs/usr/sbin/dropbear" ] || fail "dropbear binary missing at /usr/sbin/dropbear"

shopt -s nullglob
dropbear_rc=("$rootfs"/etc/rc.d/S*dropbear*)
shopt -u nullglob
if [ "${#dropbear_rc[@]}" -gt 0 ]; then
    fail "dropbear boot symlink exists: ${dropbear_rc[*]#"$rootfs"}"
fi

dropbear_cfg="$rootfs/etc/config/dropbear"
if [ ! -f "$dropbear_cfg" ]; then
    fail "missing /etc/config/dropbear"
else
    if ! grep -Eq "^[[:space:]]*option[[:space:]]+enable[[:space:]]+'?0'?" "$dropbear_cfg"; then
        fail "/etc/config/dropbear does not set option enable '0'"
    fi
    if grep -Eq "^[[:space:]]*option[[:space:]]+enable[[:space:]]+'?1'?" "$dropbear_cfg"; then
        fail "/etc/config/dropbear enables dropbear"
    fi
fi

shadow="$rootfs/etc/shadow"
if [ ! -f "$shadow" ]; then
    fail "missing /etc/shadow"
else
    shadow_mode=$(stat -c '%a' "$shadow")
    if [ "$shadow_mode" != "600" ] && [ "$shadow_mode" != "640" ] && [ "$shadow_mode" != "400" ]; then
        fail "/etc/shadow has overly permissive mode $shadow_mode (expected 600)"
    fi
    root_line=$(awk -F: '$1 == "root" { print; exit }' "$shadow")
    if [ -z "$root_line" ]; then
        fail "/etc/shadow has no root entry"
    else
        root_hash=$(printf '%s\n' "$root_line" | awk -F: '{ print $2 }')
        root_lstchg=$(printf '%s\n' "$root_line" | awk -F: '{ print $3 }')
        # Literal crypt algorithm prefixes ($6$, $5$, $2b$, $1$), not shell variables.
        # shellcheck disable=SC2016
        case "$root_hash" in
            '$6$'*|'$5$'*|'$2b$'*|'$1$'*)
                if [ "${#root_hash}" -lt 20 ]; then
                    fail "/etc/shadow root password hash looks truncated"
                fi
                ;;
            *)
                fail "/etc/shadow root entry does not have a valid non-empty crypt password hash"
                ;;
        esac
        if [ "$root_lstchg" = "0" ]; then
            fail "/etc/shadow root entry has last-change=0 (forces password expiry)"
        fi
    fi
fi

# 2. Client-only networking and no AP-capable Wi-Fi daemon or DHCP/DNS server.
if ! command -v strings >/dev/null 2>&1; then
    fail "required host tool is missing: strings"
fi
supplicant="$rootfs/usr/sbin/wpa_supplicant"
if [ ! -x "$supplicant" ]; then
    fail "/usr/sbin/wpa_supplicant missing"
else
    # Verify wpa_supplicant was built without CONFIG_AP or CONFIG_MESH
    # (owner decision, 2026-12-10; roadmap Phase 3 item 2) and retains WPA3-SAE.
    ap_marker=$(LC_ALL=C strings -a -- "$supplicant" 2>/dev/null |
        grep -Em 1 'AP-ENABLED|AP-DISABLED|AP-STA-CONNECTED|AP-STA-DISCONNECTED|hostapd_setup_interface|wpa_supplicant_create_ap|MESH-GROUP-STARTED|MESH-PEER-CONNECTED' || true)
    if [ -n "$ap_marker" ]; then
        fail "/usr/sbin/wpa_supplicant contains AP/mesh support ($ap_marker)"
    fi
    sae_marker=$(LC_ALL=C strings -a -- "$supplicant" 2>/dev/null | grep -Em 1 'sae_password|SAE-EXT-KEY' || true)
    if [ -z "$sae_marker" ]; then
        fail "/usr/sbin/wpa_supplicant is missing expected WPA3-SAE support"
    fi
fi
for forbidden_bin in \
    /etc/rc.button/reset \
    /etc/rc.button/reboot \
    /etc/rc.button/failsafe \
    /usr/sbin/hostapd \
    /usr/sbin/wpad \
    /usr/sbin/dnsmasq \
    /usr/sbin/odhcpd \
    /usr/sbin/uhttpd \
    /www/cgi-bin/luci
do
    if [ -e "$rootfs$forbidden_bin" ] || [ -L "$rootfs$forbidden_bin" ]; then
        fail "forbidden binary/path exists in rootfs: $forbidden_bin"
    fi
done

net_cfg="$rootfs/etc/config/network"
if [ ! -f "$net_cfg" ]; then
    fail "missing /etc/config/network"
else
    if grep -Eq "^[[:space:]]*option[[:space:]]+type[[:space:]]+'?bridge'?" "$net_cfg"; then
        fail "/etc/config/network contains router bridge configuration"
    fi
    # Parse each UCI interface section individually: lan (eth0) and wwan must
    # both be DHCP clients, and no non-loopback interface may use static
    # addressing or specify an ipaddr.
    net_issues=$(awk '
        function strip_q(s) {
            gsub(/^["'\'']|["'\'']$/, "", s)
            return s
        }
        /^[[:space:]]*#/ || /^[[:space:]]*$/ { next }
        /^[[:space:]]*config[[:space:]]+/ {
            sec_type = $2
            sec_name = (NF >= 3) ? strip_q($3) : ""
            if (sec_type == "interface" && sec_name != "") {
                ifaces[sec_name] = 1
            }
            next
        }
        sec_type == "interface" && sec_name != "" && /^[[:space:]]*option[[:space:]]+/ {
            key = $2
            val = (NF >= 3) ? strip_q($3) : ""
            if (key == "proto") proto[sec_name] = val
            else if (key == "device") dev[sec_name] = val
            else if (key == "ipaddr") has_ip[sec_name] = val
        }
        END {
            if (!("lan" in ifaces)) print "missing interface lan"
            else {
                if (dev["lan"] != "eth0") print "interface lan device is not eth0"
                if (proto["lan"] != "dhcp") print "interface lan proto is not dhcp"
            }
            if (!("wwan" in ifaces)) print "missing interface wwan"
            else if (proto["wwan"] != "dhcp") print "interface wwan proto is not dhcp"

            for (name in ifaces) {
                if (name == "loopback") continue
                if (proto[name] == "static") {
                    print "non-loopback interface " name " uses static proto"
                }
                if (name in has_ip) {
                    print "non-loopback interface " name " sets static ipaddr " has_ip[name]
                }
            }
        }
    ' "$net_cfg")
    if [ -n "$net_issues" ]; then
        while IFS= read -r issue; do
            [ -n "$issue" ] || continue
            fail "/etc/config/network: $issue"
        done <<EOF
$net_issues
EOF
    fi
fi

wifi_cfg="$rootfs/etc/config/wireless"
if [ ! -f "$wifi_cfg" ]; then
    fail "missing /etc/config/wireless"
else
    if grep -Eq "^[[:space:]]*option[[:space:]]+mode[[:space:]]+'?ap'?" "$wifi_cfg"; then
        fail "/etc/config/wireless configures access-point mode"
    fi
    if ! grep -Eq "^[[:space:]]*option[[:space:]]+mode[[:space:]]+'?sta'?" "$wifi_cfg"; then
        fail "/etc/config/wireless does not configure station mode"
    fi
    if ! grep -Fxq "config wifi-iface 'sta'" "$wifi_cfg"; then
        fail "/etc/config/wireless lacks the named sta client"
    fi
fi

script_dir=$(cd -- "$(dirname -- "$0")" && pwd)
sampler="$rootfs/usr/bin/deneb-sample-services"
if (( ethernet_ram )); then
    if [[ ! -f $sampler || -L $sampler || ! -x $sampler ]] ||
       ! cmp -s "$script_dir/../tools/sample-image-services.sh" "$sampler"; then
        fail "missing or changed manual service sampler"
    fi
elif [[ -e $sampler || -L $sampler ]]; then
    fail "unexpected manual service sampler"
fi
if (( ethernet_ram || installed )); then
    # OpenWrt preinit would configure the router address before netifd.
    preinit="$rootfs/lib/preinit/00_preinit.conf"
    if [[ ! -f $preinit || -L $preinit ]] ||
       [[ $(grep '^[[:space:]]*pi_preinit_no_failsafe=' "$preinit") != 'pi_preinit_no_failsafe="y"' ]]; then
        fail "wired profile requires preinit failsafe networking disabled"
    fi
    for config in network wireless; do
        cmp -s "$script_dir/files/etc/config/$config" "$rootfs/etc/config/$config" ||
            fail "wired profile requires the shipped $config configuration"
    done
    for program in sbin/netifd sbin/swconfig bin/busybox etc/init.d/network \
                   lib/netifd/proto/dhcp.sh lib/netifd/dhcp.script; do
        [[ -f $rootfs/$program && ! -L $rootfs/$program && -x $rootfs/$program ]] ||
            fail "missing wired profile dependency $program"
    done
    [[ $(readlink "$rootfs/sbin/udhcpc") == ../bin/busybox ]] ||
        fail "missing wired profile dependency sbin/udhcpc"
    [[ $(readlink "$rootfs/etc/rc.d/S20network") == ../init.d/network ]] ||
        fail "wired profile requires network startup"
fi

# The first explicit Web service start must create its own key.
web_files="$script_dir/packages/deneb-web/files"
grep -aFq mod_redirect "$rootfs/usr/sbin/lighttpd" || fail "missing built-in Web redirect module"
if [[ -e $rootfs/etc/deneb/tls || -L $rootfs/etc/deneb/tls ]]; then
    fail 'unexpected preinstalled Web TLS identity directory'
fi
# Every printer makes its own Web and SSH keys, so no image carries one.
# Programs that parse keys contain only the PEM label. A key has a body
# line after it, also when it is stored inside a program.
shopt -s nullglob
for key in "$rootfs"/etc/dropbear/*host_key*; do
    fail "baked-in private key: ${key#"$rootfs"}"
done
shopt -u nullglob
while IFS= read -r -d '' file; do
    fail "baked-in private key: ${file#"$rootfs"}"
done < <(LC_ALL=C grep -rlazZP -- \
    '-----BEGIN ([A-Z0-9]+ )*PRIVATE KEY-----\r?\n(Proc-Type:|[A-Za-z0-9+/]{40})' "$rootfs" 2>/dev/null || true)
# OpenWrt makes a package signing key pair in each build tree. The public
# half differs in every build and can verify nothing a printer receives
# (patches/008-base-files-no-build-key.patch keeps it out). The release
# keys of the openwrt-keyring package are the same in every build and stay.
# A link in place of either directory would hide its target from the scan.
if [[ -L $rootfs/etc/apk || -L $rootfs/etc/apk/keys ]]; then
    fail 'linked package key directory: /etc/apk/keys'
elif [[ -e $rootfs/etc/apk/keys ]]; then
    while IFS= read -r -d '' file; do
        fail "package signing key of the build in the image: ${file#"$rootfs"}"
    done < <(find "$rootfs/etc/apk/keys" -mindepth 1 \
        ! \( -type f -name 'openwrt-*.pem' \) -print0)
fi
[[ -x $rootfs/usr/sbin/px5g && -s $rootfs/usr/lib/lighttpd/mod_mbedtls.so ]] ||
    fail 'missing Web TLS runtime'
web_conf=lighttpd.conf
ui_notice='Deneb RAM test - status only'
session="$rootfs/usr/bin/deneb-storage-session"
if (( preview || installed )); then
    if [[ ! -d $rootfs/home/3D || -L $rootfs/home || -L $rootfs/home/3D ]] ||
       [[ -n $(find "$rootfs/home/3D" -mindepth 1 -print -quit) ]]; then
        fail "missing or occupied storage mount point"
    fi
    for module in kmod-fs-ext4 kmod-fs-vfat kmod-usb-storage; do
        grep -q "^$module " "$manifest" || fail "missing storage dependency $module"
    done
fi
if (( preview )); then
    if [[ ! -x $session || -L $session ]] || ! grep -aFq -- '--use-existing' "$session"; then
        fail "missing manual storage helper"
    fi
    web_conf=preview.conf
    ui_notice='RAM preview - no control'
    if ! grep -aFq 'Read-only RAM preview' "$rootfs/usr/bin/deneb-api" ||
       ! grep -Fq 'data-ram-preview' "$rootfs/www/deneb/index.html" ||
       ! grep -aFq 'setup-v1.complete' "$rootfs/usr/bin/deneb-ui"; then
        fail "missing interactive setup or read-only Web preview"
    fi
    # The preview mounts USB drives read-only for update scans only. It never
    # names a mount and imports nothing from a drive.
    if grep -aFq -e '--usb-export' -e '--usb-publish' "$rootfs/usr/bin/deneb-ui"; then
        fail "writable or named USB mount in the RAM preview"
    fi
    if grep -aFq -e '--usb-read' -e '--usb-materials' "$rootfs/usr/bin/deneb-ui"; then
        fail "USB import in the RAM preview"
    fi
elif [[ -e $session || -L $session ]]; then
    fail "unexpected manual storage helper"
fi
# The checks below find a service's start-up links by name. That only
# holds if a link's name says what it runs: OpenWrt runs every S* entry
# of /etc/rc.d at boot, whatever it is called. So each entry must be a
# link named S or K, a number, and the name of a script in /etc/init.d
# that is a regular file. A link under another name could start a
# service a second time or at another position, for example the print
# service ahead of the controller check, or the SSH server at boot.
shopt -s nullglob
for link in "$rootfs"/etc/rc.d/*; do
    entry=${link##*/}
    if [[ ! -L $link ]]; then
        fail "startup entry is not a link: $entry"
        continue
    fi
    target=$(readlink -- "$link")
    script=${target#../init.d/}
    # What is left of the entry's name once the script's name is taken
    # off its end. An entry that does not end in it stays whole and fails,
    # and so does one whose target lies below /etc/init.d.
    position=${entry%"$script"}
    if [[ $target != ../init.d/* || ! $position =~ ^[SK][0-9]+$ ]]; then
        fail "startup entry does not carry the name of its script: $entry"
    elif [[ ! -f $rootfs/etc/init.d/$script || -L $rootfs/etc/init.d/$script ]]; then
        fail "startup entry does not lead to a regular script: $entry"
    fi
done
shopt -u nullglob

# On installed systems, start the print service before its clients,
# and advertise only after starting the Web stack. Compare two-digit
# priorities independently of the script/link consistency checks.
previous_start=20
for service in lighttpd deneb-api deneb-dfsvc deneb-printsvc deneb-ui deneb-web deneb-mdns; do
    [ -x "$rootfs/etc/init.d/$service" ] || fail "missing init script for $service"
    shopt -s nullglob
    links=("$rootfs"/etc/rc.d/S*"$service")
    shopt -u nullglob
    if [[ $service == deneb-ui || $service == deneb-printsvc ||
          ( $installed == 1 && ( $service == deneb-web || $service == deneb-mdns ) ) ]]; then
        if [[ ${#links[@]} != 1 || $(readlink -- "${links[0]}") != "../init.d/$service" ]]; then
            fail "expected a single startup link for $service"
        elif (( installed )); then
            start=$(sed -n 's/^START=\([0-9][0-9]\)$/\1/p' "$rootfs/etc/init.d/$service")
            [[ -n $start && ${links[0]} == "$rootfs/etc/rc.d/S$start$service" ]] ||
                fail "incorrect startup order for $service"
            (( 10#$start > 10#$previous_start )) || fail "out-of-order installed service: $service"
            previous_start=$start
        fi
    else
        [[ ${#links[@]} == 0 ]] || fail "unexpected startup link for $service"
    fi
done

# lighttpd defaults to TLS 1.3 only. The image's wget (uclient-fetch with
# Mbed TLS) offers only TLS 1.2 when it skips certificate checks. Only the
# RAM preview, checked over loopback from the console, also accepts TLS 1.2,
# limited to ECDHE with an AEAD cipher. Other images keep the default.
web_tls=$rootfs/etc/deneb/lighttpd.conf
if (( preview )); then
    for setting in '"MinProtocol" => "TLSv1.2"' '"MaxProtocol" => "TLSv1.3"' \
                   '"CipherString" => "EECDH+AESGCM:CHACHA20:!PSK:!DHE"'; do
        if ! sed 's/^[[:space:]]*//; s/,$//' "$web_tls" 2>/dev/null | grep -Fxq -- "$setting"; then
            fail "preview Web TLS settings do not match the bundled client: missing $setting"
        fi
    done
elif grep -Eq '^[[:space:]]*ssl\.(openssl\.ssl-conf-cmd|cipher-list)[[:space:]]*\+?=' "$web_tls" 2>/dev/null; then
    fail 'Web TLS protocol or cipher override outside the RAM preview'
fi
if [[ ! -x $rootfs/usr/libexec/deneb-web-certificate ]] ||
    ! cmp -s "$web_files/deneb-web-certificate" "$rootfs/usr/libexec/deneb-web-certificate" ||
    ! cmp -s "$web_files/deneb-web.init" "$rootfs/etc/init.d/deneb-web" ||
    ! cmp -s "$web_files/$web_conf" "$rootfs/etc/deneb/lighttpd.conf"; then
    fail 'missing or changed HTTPS service configuration'
fi

# The installed Web service starts its own API after creating the TLS key.
# Only the installed filesystem advertises the printer to Cura.
if (( installed )); then
    for state in setup-v1.complete card.cid web-auth.conf touch-sound startup-sound .startup-sound.tmp \
                 reject-job-warnings .reject-job-warnings.tmp \
                 booted-version update-notice motion-controller-firmware.sha256 .motion-controller-firmware.sha256.new \
                 .motion-controller-write.{1,2,3}; do
        if [[ -e $rootfs/etc/deneb/$state || -L $rootfs/etc/deneb/$state ]]; then
            fail "preinstalled owner state: $state"
        fi
    done
    [[ -x $rootfs/sbin/uci && -x $rootfs/sbin/wifi ]] || fail "missing installed settings tools"
    identity="$rootfs/etc/config/ultimaker"
    if [[ ! -f $identity || -L $identity || $(stat -c '%a' "$identity") != 600 ]] ||
       ! cmp -s "$script_dir/packages/deneb-dfsvc/files/ultimaker.config" "$identity"; then
        fail "missing or changed private Digital Factory defaults"
    fi
    if ! cmp -s "$script_dir/packages/deneb-ui/files/deneb.config" "$rootfs/etc/config/deneb" ||
       ! cmp -s "$script_dir/packages/deneb-ui/files/deneb-ui.init" "$rootfs/etc/init.d/deneb-ui" ||
       ! cmp -s "$script_dir/../web/init/deneb-api.init" "$rootfs/etc/init.d/deneb-api" ||
       ! cmp -s "$script_dir/../web/init/deneb-mdns.init" "$rootfs/etc/init.d/deneb-mdns"; then
        fail "missing or changed installed defaults or startup scripts"
    fi
    if ! grep -aFq 'setup-v1.complete' "$rootfs/usr/bin/deneb-ui" ||
       ! grep -aFq '/tmp/deneb-admin.lock' "$rootfs/usr/bin/deneb-ui" ||
       ! grep -aFq '/sbin/wifi' "$rootfs/usr/bin/deneb-api" ||
       grep -aFq 'ram-check result=' "$rootfs/usr/bin/deneb-ui" ||
       grep -aFq 'Read-only RAM preview' "$rootfs/usr/bin/deneb-api" ||
       grep -Fq 'data-ram-preview' "$rootfs/www/deneb/index.html"; then
        fail "expected installed setup, administration and Web controls"
    fi
    # The redacted diagnostics summary: the shared formatter, the touchscreen
    # export through its own short writable USB mount, the paired HTTPS route
    # and the Web download button.
    summary='{"schema":2,"deneb":"'
    if ! grep -aFq "$summary" "$rootfs/usr/bin/deneb-ui" ||
       ! grep -aFq -- '--usb-export' "$rootfs/usr/bin/deneb-ui" ||
       ! grep -aFq "$summary" "$rootfs/usr/bin/deneb-api" ||
       ! grep -aFq '/api/v1/deneb/admin/diagnostics' "$rootfs/usr/bin/deneb-api" ||
       ! grep -rFq "'/deneb/admin/diagnostics'" "$rootfs/www/deneb/assets" ||
       ! grep -rFq 'Deneb.network.download()' "$rootfs/www/deneb/assets"; then
        fail "missing installed diagnostics export"
    fi
    # Print from USB names one read-only mount at an empty mount point that
    # ships in the image, so nothing creates a directory on flash.
    if ! grep -aFq -- '--usb-publish' "$rootfs/usr/bin/deneb-ui" ||
       [[ ! -d $rootfs/mnt/sda1 || -L $rootfs/mnt || -L $rootfs/mnt/sda1 ]] ||
       [[ -n $(find "$rootfs/mnt/sda1" -mindepth 1 -print -quit) ]]; then
        fail "missing installed USB print mount"
    fi
    [[ $(readlink "$rootfs/usr/bin/unzip") == ../../bin/busybox ]] ||
        fail "missing installed UFP extractor"
    # wifi.txt, eth.txt and material profiles come through the touchscreen's
    # own short read-only mounts. Nothing looks for them at a shared path.
    if ! grep -aFq -- '--usb-read' "$rootfs/usr/bin/deneb-ui" ||
       ! grep -aFq -- '--usb-materials' "$rootfs/usr/bin/deneb-ui" ||
       grep -aFq -e '/mnt/usb' -e '/media/usb' "$rootfs/usr/bin/deneb-ui"; then
        fail "installed USB imports outside the USB media owner"
    fi
    if ! cmp -s "$script_dir/packages/deneb-printsvc/files/deneb-printsvc-installed.init" "$rootfs/etc/init.d/deneb-printsvc" ||
       ! grep -aFq '/usr/share/deneb/motion-controller/stock/cygnus-marlin.hex' "$rootfs/usr/bin/deneb-printsvc" ||
       ! grep -aFq '# Deneb printsvc microSD diagnostics v1' "$rootfs/usr/bin/deneb-printsvc" ||
       grep -aFq -e '--status-only' -e '--program-motion-firmware' "$rootfs/usr/bin/deneb-printsvc"; then
        fail "expected installed print service"
    fi
    macros=("$script_dir"/../printsvc/macros/*.gcode)
    for macro in "${macros[@]}"; do
        dest="$rootfs/etc/deneb/marlindriver/gcode/${macro##*/}"
        if [[ ! -f $dest || -L $dest ]] || ! cmp -s "$macro" "$dest"; then
            fail "missing or changed print macro ${macro##*/}"
        fi
    done
fi

# The verifier runs from one place only: the installed image's first-boot
# controller check. That file is the repository's, unchanged, and it starts
# before the print service. Every other image has no such check, and the
# verifier is a maintenance tool there. Check literal startup references
# and direct links without following symlinks outside the rootfs. Scan
# interpreter inputs outside the hook directories too. APK records the
# installed paths in its database and in the package inventory.
receipt_check=/etc/init.d/deneb-controller-receipt
# Every entry that could run the check: a link to it from anywhere, under
# any name, and anything else that carries its name. A second one would
# reset the controller a second time in one boot.
receipt_links=()
receipt_scan=0
while IFS= read -r -d '' entry; do
    if [[ -z $entry ]]; then
        receipt_scan=1
        break
    fi
    receipt_links+=("$rootfs/${entry#./}")
done < <(cd "$rootfs" && find . ! -path ".$receipt_check" \
    \( -lname '*deneb-controller-receipt*' -o -name '*deneb-controller-receipt*' \) -print0 && printf '\0')
[[ $receipt_scan == 1 ]] || fail "incomplete scan for the controller check"
if (( installed )); then
    receipt_source="$script_dir/packages/deneb-avr/files/deneb-controller-receipt.init"
    if [[ ! -f $rootfs$receipt_check || -L $rootfs$receipt_check || ! -x $rootfs$receipt_check ]] ||
       ! cmp -s "$receipt_source" "$rootfs$receipt_check"; then
        fail "expected the first-boot controller check"
    fi
    receipt_start=$(sed -n 's/^START=\([0-9][0-9]\)$/\1/p' "$receipt_source")
    service_start=$(sed -n 's/^START=\([0-9][0-9]\)$/\1/p' "$rootfs/etc/init.d/deneb-printsvc")
    if [[ -z $receipt_start || -z $service_start ]] || (( 10#$receipt_start >= 10#$service_start )); then
        fail "the controller check must start before the print service"
    fi
    if [[ ${#receipt_links[@]} != 1 ||
          ${receipt_links[0]} != "$rootfs/etc/rc.d/S${receipt_start}deneb-controller-receipt" ||
          $(readlink -- "${receipt_links[0]}") != "../init.d/deneb-controller-receipt" ]]; then
        fail "expected a single startup link for the controller check"
    fi
elif [[ -e $rootfs$receipt_check || -L $rootfs$receipt_check || ${#receipt_links[@]} != 0 ]]; then
    fail "unexpected first-boot controller check"
fi
verifier="$rootfs/usr/sbin/deneb-motion-firmware-verify"
[[ -f $verifier && ! -L $verifier ]] || fail "expected regular controller verifier"
if (( installed )); then
    for marker in '--inspect or --verify-installed' '/dev/ttyS1' '/sys/class/gpio/deneb-avr-reset/value' \
        '/usr/share/deneb/motion-controller/stock/cygnus-marlin.hex' 'motion-controller-firmware.sha256'; do
        grep -aFq -- "$marker" "$verifier" || fail "missing installed controller verifier"
    done
elif grep -aFq -- '--verify-installed' "$verifier" || [[ $? != 1 ]]; then
    fail "unexpected installed controller verifier"
fi
if (( avr_program )); then
    for marker in '--inspect | --probe | --program-stock | --recover-stock' \
        '76f7ae033620434e99989a02cf73962fa08104a31404522115e60c1131aa6e82' \
        '/dev/ttyS1' '/sys/class/gpio/deneb-avr-reset/value'; do
        grep -aFq -- "$marker" "$verifier" || fail "missing pinned stock programmer"
    done
elif grep -aFq -e '--program-stock' -e '--recover-stock' "$verifier" || [[ $? != 1 ]]; then
    fail "unexpected stock controller programmer"
elif (( avr_probe )); then
    grep -aFq -- '--probe (readback only)' "$verifier" || fail "missing readback-only controller probe"
else
    if (( ! installed )); then
        grep -aFq -- '--inspect 3<IMAGE.hex (inspection only)' "$verifier" || fail "missing inspection-only controller verifier"
    fi
    if grep -aFq -- '--probe' "$verifier" || [[ $? != 1 ]]; then
        fail "unexpected controller probe"
    fi
fi
# Only --controller-repair images can write the controller at boot. The
# verifier in every other image has no such operation, no file holds the
# message of the code that writes, and there is no notice to show. The
# supervised RAM programmer is checked above and never runs at boot.
writer_message='Controller flash programming failed'
repair_notice=/usr/share/deneb/controller-update.rgb565
if (( controller_repair )); then
    for marker in "$writer_message" ' or --repair-installed'; do
        grep -aFq -- "$marker" "$verifier" || fail "missing controller repair"
    done
    if [[ ! -f $rootfs$repair_notice || -L $rootfs$repair_notice ||
          $(stat -c %s -- "$rootfs$repair_notice") != 153600 ]]; then
        fail "missing panel notice for the controller repair"
    fi
    printf 'NOTE: test image: its first boot can write the motion controller\n'
else
    if [[ -e $rootfs$repair_notice || -L $rootfs$repair_notice ]]; then
        fail "controller repair notice in an image without --controller-repair"
    fi
    if grep -aFq -- --repair-installed "$verifier" || [[ $? != 1 ]]; then
        fail "controller writer in ${verifier#"$rootfs"}"
    fi
fi
if hits=$(grep -rlaF -D skip -e "$writer_message" -- "$rootfs"); then
    while IFS= read -r hit; do
        if (( controller_repair || avr_program )) && [[ $hit == "$verifier" ]]; then continue; fi
        fail "controller writer in ${hit#"$rootfs"}"
    done <<< "$hits"
elif [[ $? != 1 ]]; then
    fail "could not inspect the root filesystem for a controller writer"
fi
if grep -aFq -e '--write-flash' -e '--reset' -e '--session' -e '--cache-fd' -e '--baud' "$verifier"; then
    fail "unrestricted controller access in verifier"
elif [[ $? != 1 ]]; then
    fail "could not inspect controller verifier"
fi
scan_complete=0
while IFS= read -r -d '' entry; do
    if [[ -z $entry ]]; then
        scan_complete=1
        break
    fi
    file="$rootfs/$entry"
    if [[ -L $file ]]; then
        if [[ $(readlink -- "$file") == *deneb-storage-session* ]]; then
            fail "storage session in startup link"
        fi
        fail "controller verifier in startup link"
    elif [[ $entry == ./lib/apk/packages/deneb-avr.list ]]; then
        inventory=(/usr/sbin/deneb-motion-firmware-verify)
        if (( installed )); then inventory+=("$receipt_check"); fi
        if (( controller_repair )); then inventory+=("$repair_notice"); fi
        if [[ -x $file ]] || ! LC_ALL=C sort "$file" | cmp -s - <(printf '%s\n' "${inventory[@]}" | LC_ALL=C sort); then
            fail "invalid AVR package inventory"
        fi
    elif (( installed )) && [[ $entry == ".$receipt_check" ]]; then
        # Compared with the repository's file above.
        :
    elif grep -aFq deneb-motion-firmware-verify "$file"; then
        fail "controller verifier in startup file"
    elif [[ $? != 1 ]]; then
        fail "could not inspect startup file"
    fi
    # Only its own start-up script runs the print service. A copy under
    # another name would start it outside the order checked above.
    if [[ ! -L $file && $entry == ./etc/* && $entry != ./etc/init.d/deneb-printsvc ]]; then
        if grep -aFq /usr/bin/deneb-printsvc "$file"; then
            fail "print service started from another file"
        elif [[ $? != 1 ]]; then
            fail "could not inspect file for the print service"
        fi
    fi
    # Nothing else may name the check, so nothing else can start it.
    if [[ ! -L $file && $entry != ./lib/apk/packages/deneb-avr.list && $entry != ".$receipt_check" ]]; then
        if grep -aFq deneb-controller-receipt "$file"; then
            fail "controller check named in another file"
        elif [[ $? != 1 ]]; then
            fail "could not inspect file for the controller check"
        fi
    fi
    if [[ $entry == ./lib/apk/packages/deneb-printsvc.list ]]; then
        inventory=(/etc/init.d/deneb-printsvc /usr/bin/deneb-printsvc /usr/bin/deneb-storage-status)
        if (( installed )); then
            for macro in "${macros[@]}"; do inventory+=("/etc/deneb/marlindriver/gcode/${macro##*/}"); done
        fi
        if (( preview )); then inventory+=(/usr/bin/deneb-storage-session); fi
        if [[ -x $file ]] || ! LC_ALL=C sort "$file" | cmp -s - <(printf '%s\n' "${inventory[@]}" | LC_ALL=C sort); then
            fail "invalid print service inventory"
        fi
    elif [[ $entry != ./usr/bin/deneb-storage-session ]]; then
        if grep -aFq deneb-storage-session "$file"; then
            fail "storage session in startup file"
        elif [[ $? != 1 ]]; then
            fail "could not inspect storage startup file"
        fi
    fi
done < <(cd "$rootfs" && find . \
    \( -path ./lib/apk/db -o -path ./usr/sbin/deneb-motion-firmware-verify \) -prune -o \
    \( -type l \( -lname '*deneb-motion-firmware-verify*' -o -lname '*deneb-storage-session*' \) -o -type f \) -print0 && printf '\0')
[[ $scan_complete == 1 ]] || fail "incomplete startup scan"
for bin in /usr/sbin/deneb-motion-firmware-verify /usr/sbin/lighttpd /usr/bin/deneb-{api,mdns,dfsvc,ui,printsvc}; do
    [ -x "$rootfs$bin" ] || fail "missing executable $bin"
done
# Only the explicit installed profile includes both clients and the
# connector command. Shared strings in the locales are always present.
if (( release_check )); then
    for bin in deneb-ui deneb-api deneb-dfsvc; do
        grep -aFq -- --check-release "$rootfs/usr/bin/$bin" || fail "missing release check in $bin"
    done
    grep -aFq /api/v1/deneb/admin/release "$rootfs/usr/bin/deneb-api" || fail "missing release check route"
    for marker in 'GET /firmware/stable.txt HTTP/1.0' 'Host: deneb3d.dev' /etc/ssl/certs/ca-certificates.crt; do
        grep -aFq "$marker" "$rootfs/usr/bin/deneb-dfsvc" || fail "missing release check endpoint or trust store path"
    done
    [[ -s $rootfs/etc/ssl/certs/ca-certificates.crt ]] || fail "missing release check CA bundle"
    release_script=0
    for asset in "$rootfs"/www/deneb/assets/*.js; do
        if grep -Fq /deneb/admin/release "$asset" && grep -Fq 'id="release-card"' "$asset" &&
           grep -Fq "src=\"assets/${asset##*/}\"" "$rootfs/www/deneb/index.html"; then
            release_script=1
        fi
    done
    (( release_script )) || fail "missing release check script in Settings"
elif grep -aFq -e --check-release -e /firmware/stable.txt -e /api/v1/deneb/admin/release \
       "$rootfs"/usr/bin/deneb-{api,dfsvc,ui} ||
   grep -rFq -e /deneb/admin/release -e 'id="release-card"' "$rootfs/www/deneb"; then
    fail "release check in an image without --release-check"
fi
for data in /etc/deneb/locales/en.json /etc/deneb/lighttpd.conf /www/deneb/index.html /usr/lib/lighttpd/mod_proxy.so; do
    [ -s "$rootfs$data" ] || fail "missing application file $data"
done
if (( !installed )) && { ! grep -aFq -- '--status-only' "$rootfs/usr/bin/deneb-printsvc" ||
   ! grep -aFq 'controller status only' "$rootfs/usr/bin/deneb-printsvc" ||
   ! grep -Fq '/usr/bin/deneb-printsvc --status-only' "$rootfs/etc/init.d/deneb-printsvc" ||
   ! grep -aFq "$ui_notice" "$rootfs/usr/bin/deneb-ui" ||
   ! grep -aFq 'ram-check result=' "$rootfs/usr/bin/deneb-ui"; }; then
    fail "missing status-only RAM monitor or UI"
fi
# The touchscreen checks Deneb files with OpenWrt's usign and the trusted
# key the build installs: a usign public key, "Ed", an 8-byte fingerprint
# and the 32-byte Ed25519 key. Without a supplied key the build installs
# the test-only key and names it so in the comment.
usign="$rootfs/usr/bin/usign"
update_key="$rootfs/usr/share/deneb/update-key.pub"
if [[ ! -f $usign || -L $usign || ! -x $usign ]]; then
    fail "missing update signature verifier /usr/bin/usign"
fi
key_comment=''
key_bytes=''
if [[ -f $update_key && ! -L $update_key ]] && [[ $(wc -l < "$update_key") == 2 ]]; then
    key_comment=$(sed -n 1p "$update_key")
    key_bytes=$(sed -n 2p "$update_key" | base64 -d 2>/dev/null | od -An -v -tx1 | tr -d ' \n') || key_bytes=''
fi
if [[ ! $key_comment =~ ^'untrusted comment: Deneb '('TEST-ONLY update key, never for release'|'update key')$ ]] ||
   [[ ! $key_bytes =~ ^4564[0-9a-f]{80}$ ]]; then
    fail "missing or malformed trusted update key /usr/share/deneb/update-key.pub"
elif [[ $key_comment == *TEST-ONLY* ]]; then
    printf 'NOTE: image trusts the test-only update key\n'
fi
if (( preview || installed )) &&
   ! { grep -aFq /usr/bin/usign "$rootfs/usr/bin/deneb-ui" &&
       grep -aFq /usr/share/deneb/update-key.pub "$rootfs/usr/bin/deneb-ui"; }; then
    fail "touchscreen update scan does not verify signatures"
fi
# No image links the install executor. DENEB_IMAGE_INSTALL stays undefined
# until recovery (step 2) and the install (step 4) are proven on hardware.
# The executor logs a marker that nothing else contains: no file in the
# image may hold it. It also calls sysupgrade, which no Deneb program may
# name. OpenWrt's own scripts do, so that search stays on Deneb programs.
if hits=$(grep -rlaF -D skip -e 'deneb-image-install-executor' -- "$rootfs"); then
    while IFS= read -r hit; do
        fail "image install executor linked in ${hit#"$rootfs"}"
    done <<< "$hits"
elif [[ $? != 1 ]]; then
    fail "could not inspect the root filesystem for the image install executor"
fi
for program in "$rootfs"/usr/bin/deneb-* "$rootfs"/usr/sbin/deneb-*; do
    [[ -e $program || -L $program ]] || continue
    if grep -aFq -e '/sbin/sysupgrade' -- "$program"; then
        fail "image install executor linked in ${program#"$rootfs"}"
    elif [[ $? != 1 ]]; then
        fail "could not inspect ${program#"$rootfs"} for the image install executor"
    fi
done

repo=$(cd -- "$(dirname -- "$0")/.." && pwd)
for data in motion-controller/stock/{cygnus-marlin.hex,README.md} LICENSES/GPL-3.0-or-later.txt; do
    cmp -s "$repo/$data" "$rootfs/usr/share/deneb/$data" || fail "missing or changed $data"
done

# Licence notices and source offer (image/notices.sh). The index names
# every installed package with its version, once, and each text and notice
# it names is present.
doc="$rootfs/usr/share/doc/deneb"
notices_ok=1
for name in README.txt SOURCE-OFFER.txt; do
    if [[ ! -f $doc/$name || -L $doc/$name || ! -s $doc/$name ]]; then
        fail "missing licence notices file /usr/share/doc/deneb/$name"
        notices_ok=0
    fi
done
if (( notices_ok )); then
    listed=$(awk -F' [|] ' 'NF == 4 && $1 ~ /^[A-Za-z0-9.+_-]+ [A-Za-z0-9.+_~-]+$/ {print $1}' "$doc/README.txt" | sort)
    installed_list=$(awk '$2 == "-" && NF == 3 {print $1 " " $3}' "$manifest" | sort)
    [[ -n $listed && $listed == "$installed_list" ]] ||
        fail "licence notices do not list each installed package and version once"
    while IFS= read -r file; do
        [[ $file =~ ^(licenses|notices)/[A-Za-z0-9._+~-]+$ && -f $doc/$file && ! -L $doc/$file && -s $doc/$file ]] ||
            fail "licence notices name a missing file: $file"
    done < <(awk -F' [|] ' 'NF == 4 && $1 ~ /^[A-Za-z0-9.+_-]+ [A-Za-z0-9.+_~-]+$/ {print $3 ", " $4}' "$doc/README.txt" | tr ',' '\n' |
             sed 's/^ *//; s/ *$//' | grep -vx -e '-' -e '' | sort -u)
    grep -Fq '/usr/share/deneb/motion-controller/stock/README.md' "$doc/SOURCE-OFFER.txt" ||
        fail "source offer does not route the stock controller firmware to its notice"
    # The Web pages serve this folder at /legal/. Its index links every other
    # file once, and all of them are plain text files the server lets through.
    [[ $(readlink "$rootfs/usr/share/deneb/www/legal") == ../../doc/deneb ]] ||
        fail "the Web pages do not link the licence notices"
    held=$(find "$doc" -mindepth 1 ! -type d ! -path "$doc/index.html" -printf '%P %y\n' | sort)
    linked=$({ sed -n 's|^<li><a href="\([A-Za-z0-9._+~/-]*\.txt\)">\1</a>$|\1 f|p' "$doc/index.html" 2>/dev/null || true; } | sort)
    [[ -n $linked && $linked == "$held" && ! -L $doc/index.html ]] ||
        fail "the licence notices index does not link each file once"
fi

# 4. Installed package manifest checks.
pkgs=$(awk '{ print $1 }' "$manifest")
for required_pkg in ubus jsonfilter dropbear usign wpa-supplicant-mbedtls lighttpd lighttpd-mod-proxy lighttpd-mod-mbedtls px5g-mbedtls libzmq-nc deneb-{printsvc,ui,web,dfsvc,controller-firmware,avr}; do
    # With pipefail, grep -q can close a producer pipe before printf finishes.
    if ! grep -Fxq "$required_pkg" <<< "$pkgs"; then
        fail "required package missing from manifest: $required_pkg"
    fi
done

# Note: hostapd-common contains OpenWrt's shared netifd/procd scripts for
# wpa_supplicant and does not ship the hostapd AP daemon binary.
while IFS= read -r pkg; do
    [ -n "$pkg" ] || continue
    case "$pkg" in
        hostapd-common) continue ;;
        kmod-gpio-button-hotplug|kmod-button-hotplug|kmod-pwm-mediatek-ramips)
            fail "forbidden package installed in manifest: $pkg"
            ;;
        dnsmasq|dnsmasq-*|odhcpd|odhcpd-*|wpad|wpad-*|hostapd|hostapd-*|luci|luci-*|uhttpd|uhttpd-*|ppp|ppp-*|firewall|firewall4|nftables|nftables-*|gcc|gcc-*|g++|binutils|sqlite*|mariadb*|postgresql*|pip|pip-*|python*|setuptools*)
            fail "forbidden package installed in manifest: $pkg"
            ;;
    esac
done <<EOF
$pkgs
EOF

if [ "$failures" -ne 0 ]; then
    printf 'FAIL: image policy check failed with %d violation(s)\n' "$failures" >&2
    exit 1
fi

printf 'PASS: image policy checks passed for %s\n' "$rootfs"
