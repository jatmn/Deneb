#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Compare four concatenated sample-image-services.sh captures on the host.
set -eu
export LC_ALL=C
[ "$#" -le 1 ] || { echo 'usage: compare-image-services.sh [samples]' >&2; exit 2; }
if [ "$#" = 1 ]; then exec < "$1"; fi
awk '
function fail(reason) {
    printf "FAIL: sample line %d, %s %s: %s\n", NR, phase, service, reason > "/dev/stderr"
    failed=1
    exit 1
}
function number(field, key,    parts) {
    if (split(field, parts, "=")!=2 || parts[1]!=key || length(parts[2])>15 ||
        parts[2] !~ /^[0-9]+$/) fail("invalid " key)
    return parts[2]+0
}
BEGIN {
    phases=split("idle sse1 sse4 drain", workload)
    services=split("lighttpd deneb-api deneb-mdns deneb-printsvc deneb-dfsvc", names)
    count=split("cpu_ticks rss_kib private_kib fds established listen close_wait other_tcp udp unix", keys)
    p=s=1
}
{
    phase=workload[p]
    service=names[s]
    if (p>phases || $1!="phase=" phase || $3!="service=" service ||
        $2 !~ /^uptime_s=[0-9]+([.][0-9]+)?$/ || length($2)>24)
        fail("missing, unexpected or incomplete record")
    t=substr($2,10)+0
    if (s==1 && !detail) {
        if (p>1 && t<=uptime) fail("uptime did not advance")
        uptime=t
        if (p==1) start=t
    } else if (t!=uptime) fail("mixed sample times")

    # The wired preview leaves discovery and cloud services off.
    expected=(service!="deneb-mdns" && service!="deneb-dfsvc")
    if (NF==4) {
        if (number($4,"owners")!=expected || detail+0!=expected)
            fail("unexpected owner count or missing counters")
        detail=0
        if (++s>services) { s=1; p++ }
        next
    }
    if (!expected || detail || NF!=4+count) fail("unexpected counters")
    detail=1
    id=number($4,"started_ticks")
    if (p==1) started[service]=id
    if (id!=started[service]) fail("service restarted")
    sockets=0
    for (i=1;i<=count;i++) {
        key=keys[i]
        value[key]=number($(4+i),key)
        if (i>4) sockets+=value[key]
        if (p==1) idle[service,key]=value[key]
        delta[key]=value[key]-idle[service,key]
    }
    if (sockets>value["fds"]) fail("more sockets than descriptors")
    if (value["private_kib"]>value["rss_kib"]) fail("private memory exceeds RSS")
    if (value["cpu_ticks"]<cpu[service]) fail("CPU ticks decreased")
    cpu[service]=value["cpu_ticks"]

    # Each live stream occupies a TCP connection and a Unix proxy connection.
    clients=(phase=="sse1" ? 1 : (phase=="sse4" ? 4 : 0))
    if (service=="lighttpd" && value["established"]!=clients)
        fail("unexpected client count")
    if (service=="lighttpd" && !value["listen"]) fail("missing Web listener")
    if (clients && service!="deneb-printsvc" && delta["unix"]!=clients)
        fail("unexpected proxy connection count")
    if (p==1 && value["close_wait"]) fail("CLOSE_WAIT at idle")

    printf "phase=%s service=%s elapsed_s=%.2f", phase,service,t-start
    for (i=1;i<=count;i++) {
        key=keys[i]
        printf " %s_delta=%+.0f",key,delta[key]
        if (phase=="drain" && i>=4 && delta[key]) {
            printf "FAIL: %s %s counts differ from idle after drain\n",service,key > "/dev/stderr"
            mismatch=1
        }
    }
    print ""
}
END {
    if (failed) exit 1
    if (p!=phases+1) fail("incomplete window")
    if (mismatch) exit 1
    print "PASS: wired preview descriptors and sockets returned to idle"
}'
