#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Both legacy menus extract here, but only one invokes us with an explicit sh.
set -eu
PATH=/usr/sbin:/usr/bin:/sbin:/bin
export PATH
umask 077
# The stock updater and the programs it starts read these. Start clean.
unset FAILSAFE REQUIRE_IMAGE_METADATA IPKG_INSTROOT DEBUG LD_PRELOAD LD_LIBRARY_PATH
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
# The write itself runs through these. Their behaviour was read from the
# public sources that give the same script digests; see
# docs/evidence/INSTALL_PATH_2026-12-22.md. The updater sources every
# script in its directory, so that directory must hold nothing else.
check /lib/upgrade/ubnt.sh 55de17e9154d601177112eba14ac7c156881b0639d4f0d180ce8effb233c7288
check /lib/upgrade/stage2 4a5b36527bd8eab786a6c3fbe14fbd03b938141c4dad97fb3eb9fd43d5cded1d
check /lib/functions.sh 1deceb798ac1d424a875cd4bf5f7a9f00ae659e84268ecbf34575f5b94989d10
check /lib/functions/system.sh 31e34f270a98bd545514b89842ae25a6e57fafd6e86f5666653aa9da84bce53a
check /lib/functions/leds.sh 379fc437787d940d0596ed5520dc85f718482e3031efcb22a6851f045398ae67
check /etc/diag.sh ad103dce60983776cf6a71d583b13de1c5db36d730ae8dafecec111cfc73e33f
check /usr/share/libubox/jshn.sh c5056cf87f47d12625a5695cfc1f5b48df4807b9095665dd9c682ca977d1eb59
check /usr/bin/jshn 14f80095e222a29fdb9e49479f76ace6bb1ea15196cfd9fb3b9c630db2448546
check /bin/ubus d948267ff9d50c06b2c7f35b7015488246b9ef6c1f05cf207d6281a6f4f7d3d2
check /bin/busybox 9636a618cd01b2d52a167d776337fa72361cbc90e293795b82c260cbe6e8c591
check /sbin/procd cf33adc8347499014b74cc34c03ca561e5940c15f242bfbff8cdd98aabd1a02a
check /sbin/upgraded bbaf4e616baf2e3e5f2cb19bd143c1c6ebb8ab7bce7fe6dc52569bb87f03f140
check /sbin/mtd 5a7dc7d63f50c3a95d11778c8c7f8b4fe352e7a2ac99d564559b857a8813a4bb
# The one script the pinned ones source from outside those directories,
# and the libraries the pinned programs load.
check /lib/config/uci.sh 4670c7f276291b2162aae67dc258bb5401ef0f71390bc6b3d085dbb78a9f7ecc
check /lib/libc.so ef16713348727a3f3a9c0dc163ef6afa607320cde5f77ba5d14c18b3a1d10d38
check /lib/libgcc_s.so.1 c569ea328c7509e52f8bb8cc18356f8b5b1a57e0c0990ad73a6e900e05349339
check /lib/libubox.so 63a8f429df4750d800510fbfed79cbbf4da102658827483f9c41eb7e94d85883
check /lib/libubus.so aa021cc6e43cef8dac6eaa538a993017490d75b10750ee359a887e7d2be83ae8
check /lib/libblobmsg_json.so 4dedede2371fda826fe8c8aeb08487071e8e47fc1f09b220e207a74aecbb53d5
check /lib/libjson_script.so 9f4428da8d1abdb0720661a38cd0418da028e7067bd23b7929ffb811e7903276
check /usr/lib/libjson-c.so.2.0.2 354d39ec202d93e6bb1d8e1c28d4c6e6b1a23a9750891377f90dcb5d2abf15c7
scripts=$(ls -A /lib/upgrade) || fail 'unreadable updater directory'
[ "$scripts" = 'common.sh
fwtool.sh
keep.d
platform.sh
stage2
ubnt.sh' ] || fail 'unexpected updater files'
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
# Free memory is short on the stock system. Move the image inside /tmp
# and append to it there, so RAM holds one copy and never two.
mv firmware.bin "$candidate" || fail 'cannot stage the image'
cat legacy.info >> "$candidate" || fail 'insufficient scratch space'
check "$candidate" @STAGED@
/sbin/sysupgrade -T -n "$candidate" || fail 'stock image check'
check "$candidate" @STAGED@
echo 'Deneb: stock image check passed'
