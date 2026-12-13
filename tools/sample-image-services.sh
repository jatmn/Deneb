#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# One passive /proc sample. No command lines, file names, addresses or logs.
set -eu
export LC_ALL=C
[ "$#" = 1 ] || [ "$#" = 2 ] || { echo 'supply a workload and optional expected service list' >&2; exit 2; }
case $1 in
    idle|sse1|sse4|poll|upload|active|drain|restart|recovered) phase=$1 ;;
    *) echo 'unknown workload' >&2; exit 2 ;;
esac
root=${DENEB_SAMPLE_PROC:-/proc}
read -r uptime _ < "$root/uptime"
case $uptime in ''|*[!0-9.]*) exit 1;; esac

# comm is checked against fixed names before splitting stat after the last
# closing parenthesis. starttime distinguishes restarts and PID reuse.
stat_fields() {
    awk 'NR == 1 {
        sub(/^.*\) /,"")
        if ($12 !~ /^[0-9]+$/ || $13 !~ /^[0-9]+$/ || $20 !~ /^[0-9]+$/) exit 1
        printf "%s %.0f\n", $20, $12+$13
        ok=1
    } END { if (!ok) exit 1 }' "$1/stat"
}

read_sample() {
    before=$(stat_fields "$1") || return 1
    memory=$(awk '
      /^Rss:/ { rss=$2; r++ }
      /^Private_Clean:/ { clean=$2; c++ }
      /^Private_Dirty:/ { dirty=$2; d++ }
      END {
        if (r!=1 || c!=1 || d!=1 || rss !~ /^[0-9]+$/ ||
            clean !~ /^[0-9]+$/ || dirty !~ /^[0-9]+$/) exit 1
        printf "rss_kib=%s private_kib=%d", rss, clean+dirty
      }' "$1/smaps_rollup") || return 1
    fds=0
    sockets=''
    [ -r "$1/fd" ] && [ -x "$1/fd" ] || return 1
    for fd in "$1"/fd/[0-9]*; do
        [ -L "$fd" ] || continue
        dest=$(readlink "$fd") || return 1
        fds=$((fds + 1))
        case "$dest" in
            socket:\[*\]) inode=${dest#socket:\[}; inode=${inode%\]}
                case $inode in ''|*[!0-9]*) return 1;; esac
                sockets="$sockets $inode" ;;
        esac
    done
    set -- "$1" "$1/net/tcp" "$1/net/udp" "$1/net/unix"
    for protocol in tcp6 udp6; do
        if [ -f "$1/net/$protocol" ]; then set -- "$@" "$1/net/$protocol"; fi
    done
    proc=$1
    shift
    net=$(awk -v sockets="$sockets" '
        BEGIN { n=split(sockets, ids); for (i=1;i<=n;i++) own[ids[i]]=1 }
        FNR==1 { next }
        FILENAME ~ /\/unix$/ { if ($7 in own) unix_count++; next }
        !($10 in own) { next }
        FILENAME ~ /\/udp6?$/ { udp++; next }
        $4=="01" { established++; next }
        $4=="0A" { listening++; next }
        $4=="08" { closing++; next }
        { other++ }
        END {printf "established=%d listen=%d close_wait=%d other_tcp=%d udp=%d unix=%d",
                     established,listening,closing,other,udp,unix_count}' "$@") || return 1
    after=$(stat_fields "$proc") || return 1
    [ "${before% *}" = "${after% *}" ] || return 1
    printf 'phase=%s uptime_s=%s service=%s started_ticks=%s cpu_ticks=%s %s fds=%s %s\n' \
        "$phase" "$uptime" "$service" "${before% *}" "${after#* }" "$memory" "$fds" "$net"
}
rc=0
expected=${2-lighttpd,deneb-api,deneb-mdns,deneb-printsvc}
case "$expected" in ''|,*|*,|*,,*|*[!a-z,-]*) exit 2;; esac
for name in $(printf '%s' "$expected" | tr ',' ' '); do
    case "$name" in lighttpd|deneb-api|deneb-mdns|deneb-printsvc|deneb-dfsvc) ;; *) exit 2;; esac
done
for service in lighttpd deneb-api deneb-mdns deneb-printsvc deneb-dfsvc; do
    owners=0
    for dir in "$root"/[0-9]*; do
        [ -r "$dir/comm" ] || continue
        read -r name < "$dir/comm" || continue
        [ "$name" = "$service" ] || continue
        owners=$((owners + 1))
        if ! read_sample "$dir" 2>/dev/null; then
            printf 'phase=%s service=%s incomplete=1\n' "$phase" "$service"
            rc=1
        fi
    done
    printf 'phase=%s uptime_s=%s service=%s owners=%s\n' "$phase" "$uptime" "$service" "$owners"
    if [ "$owners" -gt 1 ]; then rc=1; fi
    case ",$expected," in
        *,"$service",*) if [ "$owners" -eq 0 ]; then rc=1; fi ;;
    esac
done
exit "$rc"
