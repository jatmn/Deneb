#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
set -eu
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
export DENEB_SAMPLE_PROC="$tmp"

# Generate the real sampler format from a synthetic proc tree.
pid=0
for service in lighttpd deneb-api deneb-printsvc; do
    pid=$((pid+1))
    mkdir -p "$pid/fd" "$pid/net"
    echo "$service" > "$pid/comm"
    ln -s 'socket:[10]' "$pid/fd/0"
    echo header > "$pid/net/udp"
done
snapshot() {
    echo "$2.00 0" > uptime
    for pid in 1 2 3; do
        d=$pid/net
        echo "$pid (test) S 0 0 0 0 0 0 0 0 0 0 $2 6 0 0 0 0 0 0 22" > "$pid/stat"
        printf 'Rss: %s kB\nPrivate_Clean: 7 kB\nPrivate_Dirty: 8 kB\n' "$2" > "$pid/smaps_rollup"
        rm -f "$pid"/fd/[1-9]*
        echo header > "$d/tcp"
        echo header > "$d/unix"
        if [ "$pid" = 1 ]; then echo '1 x x 0A 0 0 0 0 0 10' >> "$d/tcp"; fi
        if [ "$pid" = 2 ]; then echo '1 0 0 0 0 0 10' >> "$d/unix"; fi
        if [ "$pid" = 3 ]; then continue; fi
        for n in $(seq 1 "$3"); do
            ln -s "socket:[2$n]" "$pid/fd/2$n"
            echo "1 0 0 0 0 0 2$n" >> "$d/unix"
            if [ "$pid" = 1 ]; then
                ln -s "socket:[3$n]" "$pid/fd/3$n"
                echo "1 x x 01 0 0 0 0 0 3$n" >> "$d/tcp"
            fi
        done
    done
    sh "$here/sample-image-services.sh" "$1" lighttpd,deneb-api,deneb-printsvc
}
{
    snapshot idle 30 0
    snapshot sse1 33 1
    snapshot sse4 36 4
    snapshot drain 40 0
} > window
compare() { sh "$here/compare-image-services.sh" "$@"; }
compare window > result
grep -q 'phase=sse4 service=lighttpd elapsed_s=6.00 cpu_ticks_delta=+6 rss_kib_delta=+6 private_kib_delta=+0 fds_delta=+8 established_delta=+4' result
grep -q '^PASS:' result

reject() {
    sed "$1" window > bad
    if compare < bad > result 2>&1 || ! grep -qF "$2" result; then
        cat result >&2
        echo "FAIL: expected $2" >&2
        exit 1
    fi
}
reject "\$d" 'incomplete window'
reject '1d' 'missing counters'
reject '1p' 'unexpected counters'
reject '1s/uptime_s=30.00/service=lighttpd incomplete=1/' 'incomplete record'
reject '2s/owners=1/owners=2/' 'unexpected owner'
reject '3s/cpu_ticks=36/cpu_ticks=bad/' 'invalid cpu_ticks'
reject '1s/listen=1/listen=0/' 'missing Web listener'
reject '1s/fds=1/fds=0/' 'more sockets than descriptors'
reject '1s/rss_kib=30/rss_kib=1/' 'private memory exceeds RSS'
reject '/^phase=sse4 /s/started_ticks=22/started_ticks=23/' 'service restarted'
reject '/^phase=sse4 /s/cpu_ticks=42/cpu_ticks=32/' 'CPU ticks decreased'
reject '/^phase=sse4 /s/36.00/33.00/' 'uptime did not advance'
reject '3s/30.00/30.01/' 'mixed sample times'
reject '/^phase=sse4 /s/established=4/established=3/' 'unexpected client count'
reject '/^phase=sse1 /s/fds=3 established=1/fds=4 established=2/' 'unexpected client count'
reject '/^phase=sse4 /s/unix=5/unix=4/' 'unexpected proxy connection count'
reject '/^phase=drain /s/fds=1/fds=2/' 'differ from idle'
reject '/^phase=drain .*service=deneb-printsvc /s/close_wait=0/close_wait=1/' 'deneb-printsvc close_wait counts differ from idle'
echo 'PASS: wired service comparison and invalid samples'
