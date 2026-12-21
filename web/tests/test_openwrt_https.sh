#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Optional Linux host check. See docs/evidence/WEB_TLS_LOOPBACK_2026-12-20.md.
set -euo pipefail

if (( $# != 2 )); then
    echo "Usage: $0 OPENWRT_ROOT WEB_BUILD_DIR" >&2
    exit 2
fi
root=$(realpath -e -- "$1")
build=$(realpath -e -- "$2")
tests=$(dirname "$(realpath -e -- "$0")")
prefix=$(mktemp -d)
trap 'rm -rf "$prefix"' EXIT

# Give musl a private /etc/hosts. Share only the build's libraries with
# the guest, never its settings, certificate or key.
mkdir -p "$prefix/etc" "$prefix/usr"
ln -s "$root/lib" "$prefix/lib"
ln -s "$root/usr/lib" "$prefix/usr/lib"
printf '127.0.0.1 deneb.local\n' > "$prefix/etc/hosts"
export QEMU_LD_PREFIX="$prefix" DENEB_TEST_ROOT="$root"
for program in usr/sbin/lighttpd usr/sbin/px5g bin/uclient-fetch; do
    test -x "$root/$program" || { echo "Missing $root/$program" >&2; exit 1; }
    wrapper="$prefix/${program##*/}"
    cat > "$wrapper" <<EOF
#!/bin/sh
exec qemu-mipsel "\$DENEB_TEST_ROOT/$program" "\$@"
EOF
    chmod 700 "$wrapper"
done

# Even if the guest resolver changes, no packets can leave loopback.
export TMPDIR="$prefix" DENEB_TEST_UCLIENT="$prefix/uclient-fetch"
timeout -k 5s 90s unshare --user --map-root-user --net --pid --fork --kill-child --mount-proc sh -ec '
    ip link set lo up
    exec "$@"
' sh node "$tests/test_image_https.cjs" "$build/deneb-api-upload-fixture" \
    "$prefix/lighttpd" "$prefix/px5g"
