#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Exercise both historical package names entirely in private scratch.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
# shellcheck source=tools/check-install-layout.sh
source "$here/check-install-layout.sh"
[[ $# == 1 && -f $1 && ! -L $1 ]] || fail 'supply one regular candidate file'
umask 077
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
head -c $((0x1f30000 + 1)) -- "$1" > "$tmp/firmware.bin"
cd "$tmp"
verify_layout firmware.bin "$tmp"
sha256sum firmware.bin > manifest.txt
cat > update.sh <<'SCRIPT'
#!/bin/sh
set -eu
cd "$(dirname "$0")"
sha256sum -c manifest.txt || exit 1
echo 'REHEARSAL ONLY. Installation is disabled.'
exit 2
SCRIPT
chmod 0755 update.sh
tar --format=ustar --owner=0 --group=0 --mtime=@0 -cf test.img update.sh manifest.txt firmware.bin
for name in test.img test.deneb; do
    if [[ $name == test.deneb ]]; then mv test.img test.deneb; fi
    [[ $(tar -tf "$name") == $'update.sh\nmanifest.txt\nfirmware.bin' ]] || fail 'unexpected package members'
    mkdir stage
    tar -xf "$name" -C stage
    cmp firmware.bin stage/firmware.bin
    # Run only the fixed stub we just generated and compared, never downloaded code.
    cmp update.sh stage/update.sh
    result=0
    stage/update.sh || result=$?
    [[ $result == 2 ]] || fail 'rehearsal must stop before installation'
    printf x >> stage/firmware.bin
    result=0
    stage/update.sh >/dev/null 2>&1 || result=$?
    [[ $result == 1 ]] || fail 'modified payload accepted'
    rm -r stage
done
echo 'PASS: one archive under both extensions, no file retained'
