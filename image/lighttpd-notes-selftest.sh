#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
# Compile the lighttpd source of an OpenWrt build for this computer, with the
# patches of that build, and count what it notes when it takes no more
# connections: once for the connection limit, every time without files left.
set -euo pipefail

topdir=$(cd -- "${1:?usage: lighttpd-notes-selftest.sh OPENWRT_DIR}" && pwd)
tmp=$(mktemp -d)
pids=()
cleanup() {
    [[ ${#pids[@]} -eq 0 ]] || kill -KILL "${pids[@]}" 2>/dev/null || true
    rm -rf -- "$tmp"
}
trap cleanup EXIT
fail() {
    printf 'FAIL: %s\n' "$*" >&2
    [[ ! -f $tmp/log ]] || cat "$tmp/log" >&2
    exit 1
}

recipe=$topdir/feeds/packages/net/lighttpd
version=$(sed -n 's/^PKG_VERSION:=//p' "$recipe/Makefile")
ours=$recipe/patches/900-note-connection-limit-once.patch
[[ -f $ours ]] || fail "the build did not use ${ours##*/}"
mkdir "$tmp/src"
tar -xf "$topdir/dl/lighttpd-$version.tar.xz" -C "$tmp/src" --strip-components=1
for patch in "$recipe"/patches/*.patch; do
    [[ $patch == "$ours" ]] || patch -s -d "$tmp/src" -p1 < "$patch"
done
# OpenWrt built these two for its own use.
cmake=$topdir/staging_dir/host/bin/cmake ninja=$topdir/staging_dir/host/bin/ninja
"$cmake" -S "$tmp/src" -B "$tmp/build" -G Ninja -DCMAKE_MAKE_PROGRAM="$ninja" \
    -DWITH_PCRE2=OFF > "$tmp/configure.log" 2>&1 || { cat "$tmp/configure.log" >&2; fail "cannot configure lighttpd"; }
compile() {
    "$ninja" -C "$tmp/build" lighttpd mod_proxy > "$tmp/compile.log" 2>&1 ||
        { tail -n 30 "$tmp/compile.log" >&2; fail "cannot compile lighttpd"; }
}
notes() { grep -cF -- "[note] sockets $1" "$tmp/log" || true; }
# wait_for TEXT COUNT: until lighttpd has noted TEXT that many times
wait_for() {
    for _ in {1..100}; do
        [[ $(notes "$1") -lt $2 ]] || return 0
        sleep 0.1
    done
    fail "\"$1\" was noted $(notes "$1") times, expected $2"
}
lighttpd() { exec "$tmp/build/build/lighttpd" -D -m "$tmp/build/build" -f "$1" 2>> "$tmp/log"; }

# Eight connections and 32 files. Every listening socket takes one file, so
# four requests that wait for the other server use up the rest.
cat > "$tmp/other.conf" <<E2
server.document-root = "$tmp"
server.bind = "$tmp/other.sock"
E2
sockets=''
for i in {1..14}; do
    sockets+="\$SERVER[\"socket\"] == \"$tmp/$i.sock\" { }"$'\n'
done
start() {
    : > "$tmp/log"
    for _ in {1..20}; do
        port=$((20000 + RANDOM % 10000))
        cat > "$tmp/lighttpd.conf" <<E2
server.document-root = "$tmp"
server.bind = "127.0.0.1"
server.port = $port
server.max-connections = 8
server.max-fds = 32
server.feature-flags = ("server.h2proto" => "disable")
server.modules = ("mod_proxy")
proxy.server = ("/wait" => (("socket" => "$tmp/other.sock")))
$sockets
E2
        rm -f "$tmp"/*.sock
        lighttpd "$tmp/other.conf" & pids=($!)
        lighttpd "$tmp/lighttpd.conf" & pids+=($!)
        sleep 0.5
        ! kill -0 "${pids[@]}" 2>/dev/null || return 0
        stop
    done
    fail "lighttpd does not start"
}
stop() {
    kill -KILL "${pids[@]}" 2>/dev/null || true
    wait "${pids[@]}" 2>/dev/null || true
    pids=()
}
# connect COUNT [REQUEST]: hold that many connections open
held=()
connect() {
    local i fd
    for ((i = 0; i < $1; i++)); do
        exec {fd}<> "/dev/tcp/127.0.0.1/$port"
        [[ -z ${2:-} ]] || printf '%s' "$2" >&"$fd"
        held+=("$fd")
    done
}
release() {
    local fd
    for fd in "${held[@]}"; do exec {fd}>&-; done
    held=()
}
answers() { # a new connection gets an answer again
    exec 9<> "/dev/tcp/127.0.0.1/$port"
    printf 'GET / HTTP/1.0\r\n\r\n' >&9
    IFS= read -r -t 10 <&9 || fail "no answer after $1"
    exec 9>&-
}

# check LIMIT_NOTES: reach the limit twice, then run out of files twice
check() {
    local round before
    start
    for round in 1 2; do
        connect 8
        # The ninth waits in the queue of the kernel until one of them ends.
        exec 8<> "/dev/tcp/127.0.0.1/$port"
        printf 'GET / HTTP/1.0\r\n\r\n' >&8
        ! IFS= read -r -t 1 <&8 || fail "a ninth connection was answered"
        release
        IFS= read -r -t 10 <&8 || fail "no answer after the connection limit"
        exec 8>&-
        answers "the connection limit"
    done
    [[ $(notes 'disabled, connection limit') -eq $1 && $(notes 'enabled again') -eq $1 ]] ||
        fail "the connection limit was noted $(notes 'disabled, connection limit') and $(notes 'enabled again') times, expected $1"
    for round in 1 2; do
        before=$(notes 'enabled again')
        kill -STOP "${pids[0]}"
        connect 7 $'GET /wait HTTP/1.0\r\n\r\n'
        wait_for 'disabled, out-of-fds' "$round"
        kill -CONT "${pids[0]}"
        wait_for 'enabled again' $((before + 1))
        release
        answers "the lack of files"
    done
    [[ $(notes 'disabled, connection limit') -eq $1 ]] || fail "the lack of files was noted as the connection limit"
    stop
}

compile
check 2
patch -s -d "$tmp/src" -p1 < "$ours"
compile
check 1
echo 'PASS: lighttpd notes the connection limit once and a lack of files every time'
