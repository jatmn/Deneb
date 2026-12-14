#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Both legacy menus extract here, but only one invokes us with an explicit sh.
set -eu
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH
umask 077
fail() { echo "Deneb refused: $*" >&2; exit 1; }
check() {
    if [ ! -f "$1" ] || [ -L "$1" ]; then fail "$1 must be a regular file"; fi
    digest=$(sha256sum < "$1") || fail "cannot read $1"
    [ "${digest%% *}" = "$2" ] || fail "$1 digest"
}

[ "$#" -eq 0 ] || fail 'unexpected arguments'
[ "$(uname -r)" = 4.14.81 ] || fail 'unsupported kernel'
[ "$(cat /tmp/sysinfo/board_name)" = omega2p ] || fail 'unsupported starting system'
# Generic Omega2+ also reports omega2p. Require the printer-specific ROM
# and its complete 32 MiB partition map, including the final user partition.
check /rom/home/atmel_programmer/cygnus-marlin.hex @CONTROLLER@
check /sbin/sysupgrade 05f4b0e89b081012e324684623cde4561d7ea5c90c2cf52c47a11d6643f2c4b2
check /lib/upgrade/fwtool.sh 70e9c330e937b2c78f3b7779bff3b261ff12574daf707e61af4c29bad3f51b63
check /lib/upgrade/platform.sh 7ee56c2ae8c4a964fe96e7c61e6e14c18074f0639ccdc8fab4fe7f53b2c987d6
check /lib/upgrade/common.sh 188b89e80b93b014afb5a9a09d144ca4b9c6fbb63c32e9396aafe6d604950f95
check /usr/bin/fwtool 0d066546a38bbdb7903fe5a5dee0d11b2971fb0d10c1f9d501eed239776b1423
layout=$(awk 'NR > 1 { if (NF != 4) exit 1; print $1, $2, $3, $4 }' /proc/mtd) ||
    fail 'unreadable flash layout'
[ "$layout" = 'mtd0: 00030000 00010000 "u-boot"
mtd1: 00010000 00010000 "u-boot-env"
mtd2: 00010000 00010000 "factory"
mtd3: 01f30000 00010000 "firmware"
mtd4: 0018df66 00010000 "kernel"
mtd5: 01da209a 00010000 "rootfs"
mtd6: 00af0000 00010000 "rootfs_data"
mtd7: 00080000 00010000 "user"' ] || fail 'unexpected flash layout'

[ ! -L /tmp/update ] || fail 'unexpected package link'
cd /tmp/update || fail 'missing package directory'
awk '$2 == "/tmp" && $3 == "tmpfs" { ok=1 } END { exit !ok }' /proc/mounts ||
    fail 'expected /tmp in RAM'
check firmware.bin @PAYLOAD@
check legacy.info @INFO@
# The legacy board name is valid only for this handoff. Keep it out of
# the canonical printer image and out of the normal signed update path.
work=$(mktemp -d /tmp/deneb-install.XXXXXX) || fail 'no temporary directory'
trap 'rm -rf "$work"' EXIT
candidate=$work/firmware.bin
cat firmware.bin legacy.info > "$candidate" || fail 'insufficient scratch space'
check "$candidate" @STAGED@
/sbin/sysupgrade -T -n "$candidate" || fail 'stock image check'
check "$candidate" @STAGED@
echo 'Deneb: stock image check passed'
