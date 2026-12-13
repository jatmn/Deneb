#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
set -eu
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
export DENEB_SAMPLE_PROC="$tmp"
echo '35.50 10.00' > "$tmp/uptime"
cd "$tmp"
mkdir -p 10/fd 10/net
echo deneb-api > 10/comm
echo '10 (deneb-api) S 0 0 0 0 0 0 0 0 0 0 17 6 0 0 0 0 0 0 222' > 10/stat
printf 'Rss: 30 kB\nPrivate_Clean: 7 kB\nPrivate_Dirty: 8 kB\n' > 10/smaps_rollup
ln -s 'socket:[42]' 10/fd/0
ln -s 'socket:[65]' 10/fd/1
ln -s 'sensitive' 10/fd/2
for file in tcp tcp6 udp unix; do echo header > "10/net/$file"; done
echo '1 private private 08 0 0 0 0 0 42' >> 10/net/tcp6
echo '1 private private 01 0 0 0 0 0 99' >> 10/net/tcp
echo '1 0 0 0 0 0 65 sensitive' >> 10/net/unix
sample() { sh "$here/sample-image-services.sh" "$1" deneb-api > output; }
if sh "$here/sample-image-services.sh" sse4 > output; then exit 1; fi
grep -q 'service=deneb-mdns owners=0' output
sample sse4
grep -q 'started_ticks=222 cpu_ticks=23 rss_kib=30 private_kib=15 fds=3 established=0 listen=0 close_wait=1 other_tcp=0 udp=0 unix=1' output
if grep -Eq 'sensitive|private ' output; then exit 1; fi
cp -R 10 11
if sample restart; then exit 1; fi
grep -q 'service=deneb-api owners=2' output
rm 11/comm 10/smaps_rollup
if sample idle; then exit 1; fi
grep -q 'incomplete=1' output
if sample unknown 2>/dev/null; then exit 1; fi
echo 'PASS: private service counters, duplicate owners and incomplete samples'

# Sample an unprivileged child through the actual Linux proc interface.
# Restrict the process list to this fixture, including on shared CI hosts.
ln -s "$(command -v sleep)" deneb-api
./deneb-api 20 &
child=$!
trap 'kill "$child" 2>/dev/null || :; wait "$child" 2>/dev/null || :; rm -rf -- "$tmp"' EXIT
mkdir live
export DENEB_SAMPLE_PROC="$tmp/live"
ln -s /proc/uptime live/uptime
ln -s "/proc/$child" "live/$child"
for _ in 1 2 3 4 5; do
    if grep -qx deneb-api "live/$child/comm"; then break; fi
    sleep 0.1
done
sample idle
grep -q 'service=deneb-api started_ticks=' output
grep -q 'service=deneb-api owners=1' output
echo 'PASS: live host counters'
