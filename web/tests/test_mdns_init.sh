#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# usage: test_mdns_init.sh INIT: which settings deneb-mdns.init hands to the
# program. Stand-ins replace uci and procd. As in OpenWrt's procd.sh, a
# second "env" line replaces the first one.
set -eu
# shellcheck source=/dev/null
. "$1"
# shellcheck disable=SC2034 # start_service starts this program.
PROG=/bin/sh
uci() {
    case $3 in
        deneb.mdns.machine) value=$saved_machine ;;
        deneb.mdns.firmware) value=$saved_firmware ;;
        *) return 1 ;;
    esac
    [ -n "$value" ] && echo "$value"
}
procd_open_instance() { env=; }
procd_close_instance() { :; }
procd_set_param() { if [ "$1" = env ]; then shift; env=$*; fi; }

expect() {
    saved_machine=$1 saved_firmware=$2
    start_service
    [ "$env" = "$3" ] || { echo "FAIL: '$env', not '$3'" >&2; exit 1; }
}
# test_mdns.c covers that the program replaces an empty value.
expect '' '' 'DENEB_MDNS_MACHINE= DENEB_MDNS_FIRMWARE='
expect 9066 5.1.0 'DENEB_MDNS_MACHINE=9066 DENEB_MDNS_FIRMWARE=5.1.0'
echo 'deneb-mdns.init passes both settings.'
