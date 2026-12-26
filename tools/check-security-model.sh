#!/usr/bin/env bash
# SPDX-License-Identifier: MPL-2.0
#
# Keep docs/SECURITY_MODEL.md true to the image. Each table between
# <!-- check-security-model:NAME --> and <!-- /check-security-model -->
# must list exactly what this script derives from the sources:
#
#   listeners     network listeners: the lighttpd configurations, the mDNS
#                 port and init default, the Dropbear defaults and boot
#                 services for the installed image and the RAM preview
#   loopback      loopback-only listeners from the ZeroMQ endpoints
#   open-writes   API routes other than GET with no route authentication
#   auth-routes   routes that need a session when a Web password is set
#   admin-routes  routes that exist only with image administration
#   optional-routes administration routes requiring a separate build switch
#   upload-limits request body limits per URL in the installed lighttpd.conf
#   facts         named limits and defaults: proxy prefixes, SSH login,
#                 sessions, pairing, the activity record, the LAN badge,
#                 what the HTTPS route matrix reads and how the image
#                 build selects the manual release check
#
# The script also fails on a socket bind or listen on a source line it
# has not reviewed, a ZeroMQ endpoint off loopback, an administration route
# without route authentication and a route line it cannot parse. A new
# socket call needs a reviewed line in REVIEWED_SOCKETS, and a new
# listener or route a line in the model. Checks inside handlers, such as
# the event stream's session check, are not read; the model lists them.
#
# usage: tools/check-security-model.sh [--root DIR]
#        tools/check-security-model.sh --selftest

# Literal lighttpd, Markdown and crypt text is quoted on purpose.
# shellcheck disable=SC2016
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$SCRIPT_DIR/.." && pwd)"

usage() {
    printf '%s\n' "usage: $0 [--root DIR] | --selftest" >&2
    exit 2
}

failures=0
fail() {
    printf 'FAIL: %s\n' "$1" >&2
    failures=$((failures + 1))
}

# doc_rows NAME CELLS: the first CELLS cells of each body row of a checked
# table, backticks removed, separated by single spaces.
doc_rows() {
    awk -v name="$1" -v cells="$2" '
        $0 == "<!-- check-security-model:" name " -->" { inside = 1; row = 0; next }
        inside && $0 == "<!-- /check-security-model -->" { inside = 0; seen = 1; next }
        inside && /^\|/ {
            row++
            if (row <= 2) next
            n = split($0, part, "|")
            out = ""
            for (i = 2; i <= cells + 1 && i < n; i++) {
                cell = part[i]
                gsub(/`/, "", cell)
                gsub(/^[ \t]+|[ \t]+$/, "", cell)
                out = out (i > 2 ? " " : "") cell
            }
            print out
        }
        END { if (!seen) print "MISSING-TABLE" }
    ' "$doc"
}

# compare NAME EXPECTED: the checked table NAME must equal EXPECTED, one
# entry per line, in any order.
compare() {
    local name=$1 cells=$2 expected=$3 actual missing extra
    actual=$(doc_rows "$name" "$cells" | LC_ALL=C sort)
    if [[ $actual == *MISSING-TABLE* ]]; then
        fail "$name: no checked table in ${doc#"$root"/}"
        return
    fi
    expected=$(printf '%s\n' "$expected" | sed '/^$/d' | LC_ALL=C sort)
    missing=$(LC_ALL=C comm -23 <(printf '%s\n' "$expected") <(printf '%s\n' "$actual") | sed '/^$/d')
    extra=$(LC_ALL=C comm -13 <(printf '%s\n' "$expected") <(printf '%s\n' "$actual") | sed '/^$/d')
    while IFS= read -r line; do
        if [[ -n $line ]]; then fail "$name: the sources have '$line' but the model does not"; fi
    done <<< "$missing"
    while IFS= read -r line; do
        if [[ -n $line ]]; then fail "$name: the model lists '$line' but the sources do not"; fi
    done <<< "$extra"
}

# Read a single value or fail with a named reason. Prints "unknown" so the
# comparison also reports the affected row.
one() {
    local what=$1 value=$2
    if [[ -z $value || $value == *$'\n'* ]]; then
        fail "could not read $what"
        printf 'unknown'
    else
        printf '%s' "$value"
    fi
}

# conf_value FILE KEY: a top-level lighttpd setting such as server.port.
conf_value() {
    sed -n "s/^$2 = \"\{0,1\}\([^\"]*\)\"\{0,1\}\$/\1/p" "$1"
}

# conf_sockets FILE: extra lighttpd listeners as HOST:PORT.
conf_sockets() {
    sed -n 's/^\$SERVER\["socket"\] == "\([^"]*\)" {$/\1/p' "$1"
}

# proxied FILE SCHEME: URL prefixes that lighttpd proxies for SCHEME, and
# single paths with "=" in front. A small condition stack follows the nesting
# of lighttpd blocks.
proxied() {
    awk -v scheme="$2" '
        function trim(s) { gsub(/^[ \t}]+|[ \t{]+$/, "", s); sub(/^else[ \t]+/, "", s); return s }
        /^[ \t]*#/ { next }
        /^[ \t]*}/ { depth--; }
        /{[ \t]*$/ { cond[depth++] = trim($0) }
        /proxy\.server/ {
            in_scheme = 0; url = ""
            for (i = 0; i < depth; i++) {
                if (cond[i] == "$HTTP[\"scheme\"] == \"" scheme "\"") in_scheme = 1
                if (cond[i] ~ /^\$HTTP\["url"\] =[\^=] "/) {
                    url = cond[i]; sub(/^[^"]*"[^"]*"[^"]*"/, "", url); sub(/".*/, "", url)
                    if (cond[i] ~ /\] == "/) url = "=" url
                }
            }
            if (in_scheme) print url
        }
    ' "$1" | LC_ALL=C sort -u | paste -sd ' ' -
}

# disabled_services PROFILE: the image build's services without a boot
# link. PROFILE is default or installed.
disabled_services() {
    local build=$root/image/build.sh
    case $1 in
        default) sed -n 's/^disabled_services="\([^"]*\)"$/\1/p' "$build" ;;
        installed) sed -n 's/^[[:space:]]\{1,\}disabled_services="\([^"]*\)"$/\1/p' "$build" ;;
    esac
}

has_word() {
    [[ " $1 " == *" $2 "* ]]
}

check_listeners() {
    local conf=$root/image/packages/deneb-web/files/lighttpd.conf
    local preview=$root/image/packages/deneb-web/files/preview.conf
    local dropbear=$root/image/files/etc/config/dropbear
    local mdns=$root/web/src/mdns_advertiser.c
    local admin=$root/common/print/admin_settings.c
    local default installed rows='' port bind socket host preview_ports preview_web
    default=$(one 'default boot services' "$(disabled_services default)")
    installed=$(one 'installed boot services' "$(disabled_services installed)")

    state() {
        if has_word "$1" "$2"; then printf off; else printf on; fi
    }

    # The RAM preview starts deneb-web only from the touchscreen switch.
    preview_web=$(state "$default" deneb-web)
    if [[ $preview_web == off ]] && grep -Fq 'PREVIEW_WEB DENEB_ADMIN_ROOT "/etc/init.d/deneb-web"' "$admin"; then
        preview_web=switch
    fi
    preview_ports=" $(conf_value "$preview" server.port) "
    for socket in $(conf_sockets "$preview"); do preview_ports+="${socket##*:} "; done

    lighttpd_row() {
        local port=$1 host=$2 in_preview=off
        if [[ $preview_ports == *" $port "* ]]; then in_preview=$preview_web; fi
        rows+="tcp/$port lighttpd ${host:-0.0.0.0} $(state "$installed" deneb-web) $in_preview"$'\n'
    }
    bind=$(conf_value "$conf" server.bind)
    port=$(one 'lighttpd server.port' "$(conf_value "$conf" server.port)")
    lighttpd_row "$port" "$bind"
    for socket in $(conf_sockets "$conf"); do
        host=${socket%:*}
        lighttpd_row "${socket##*:}" "${host:-$bind}"
    done
    for port in $preview_ports; do
        if ! grep -Eq "^tcp/$port " <<< "$rows"; then
            rows+="tcp/$port lighttpd $(conf_value "$preview" server.bind) off $preview_web"$'\n'
        fi
    done

    # A boot link starts discovery only if the init script defaults to
    # enabled and no shipped section named mdns overrides that default.
    if ! awk '$1 == "config" && $3 ~ /^["\047]?mdns["\047]?([;#]|$)/ { exit 1 }' \
            "$root/image/packages/deneb-ui/files/deneb.config"; then
        fail 'listeners: cannot confirm the mDNS init default with the shipped deneb.config'
    fi
    local mdns_rule
    mdns_rule=$(sed -n 's/^[[:space:]]*//; /^#/d; /mdns_enabled/p' "$root/web/init/deneb-mdns.init")
    if [[ $mdns_rule != 'local mdns_enabled
mdns_enabled=$(uci -q get deneb.mdns.enabled 2>/dev/null || echo "1")
[ "$mdns_enabled" = "1" ] || return 0' ]]; then
        fail 'listeners: unreviewed mDNS startup rule in web/init/deneb-mdns.init'
    fi
    port=$(one 'mDNS port' "$(sed -n 's/^#define MDNS_PORT \([0-9]\{1,\}\)$/\1/p' "$mdns")")
    host=unknown
    if grep -Fq 'bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);' "$mdns"; then host=0.0.0.0; fi
    rows+="udp/$port deneb-mdns $host $(state "$installed" deneb-mdns) $(state "$default" deneb-mdns)"$'\n'

    port=$(one 'Dropbear port' "$(sed -n "s/^[[:space:]]*option Port '\([0-9]\{1,\}\)'\$/\1/p" "$dropbear")")
    host=any
    if grep -Eq '^[[:space:]]*option Interface' "$dropbear"; then host=interface; fi
    local ssh_installed ssh_default
    ssh_installed=$(state "$installed" dropbear)
    ssh_default=$(state "$default" dropbear)
    if ! grep -Eq "^[[:space:]]*option enable '0'" "$dropbear"; then
        ssh_installed=on
        ssh_default=on
    fi
    rows+="tcp/$port dropbear $host $ssh_installed $ssh_default"$'\n'
    compare listeners 5 "$rows"
}

# Socket calls the model describes, one per reviewed source line. Any other
# bind or listen, or a second copy of a reviewed line, is a new listener and
# must be reviewed first.
REVIEWED_SOCKETS='dfsvc/src/main.c|if (zmq_bind(pub, pub_url) != 0) {
printsvc/src/ipc_zmq.c|if (zmq_bind(pub, DENEB_PRINTSVC_STATUS_ENDPOINT) != 0) {
printsvc/src/ipc_zmq.c|if (zmq_bind(rep, DENEB_PRINTSVC_COMMAND_ENDPOINT) != 0) {
web/src/df_bridge.c|if (zmq_bind(pub, pub_url) != 0) {
web/src/main.c|if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
web/src/main.c|if (listen(fd, 8) < 0) {
web/src/mdns_advertiser.c|if (bind(fd, (struct sockaddr *)&bind_addr, sizeof(bind_addr)) < 0) {'

check_loopback() {
    local file line rows='' port found
    local dirs=("$root/common" "$root/printsvc/src" "$root/web/src" "$root/dfsvc/src" "$root/ui/src")
    found=$(find "${dirs[@]}" -path "$root/common/lodepng" -prune -o -type f \( -name '*.c' -o -name '*.h' \) -print0 2>/dev/null |
            xargs -0 grep -HE '(^|[^_[:alnum:]])(zmq_bind|bind|listen)[[:space:]]*\(' |
            sed -E "s|^$root/||; s|^([^:]*):[[:space:]]*|\\1\\||; s|[[:space:]]+\$||" | LC_ALL=C sort || true)
    while IFS= read -r line; do
        if [[ -n $line ]]; then fail "loopback: unreviewed socket in ${line%%|*}: ${line#*|}"; fi
    done < <(LC_ALL=C comm -13 <(printf '%s\n' "$REVIEWED_SOCKETS" | LC_ALL=C sort) <(printf '%s\n' "$found"))
    while IFS= read -r line; do
        if [[ -n $line ]]; then fail "loopback: reviewed socket call not found in ${line%%|*}: ${line#*|}"; fi
    done < <(LC_ALL=C comm -23 <(printf '%s\n' "$REVIEWED_SOCKETS" | LC_ALL=C sort) <(printf '%s\n' "$found"))
    while IFS= read -r line; do
        file=${line%%:*}
        fail "loopback: endpoint off loopback in ${file#"$root"/}: ${line#*:}"
    done < <(find "${dirs[@]}" -type f \( -name '*.c' -o -name '*.h' \) -print0 2>/dev/null |
             xargs -0 grep -HnE '"tcp://' | grep -v '"tcp://127\.0\.0\.1:' || true)

    while IFS= read -r port; do
        rows+="tcp/$port deneb-printsvc 127.0.0.1"$'\n'
    done < <(sed -nE 's@^#define DENEB_PRINTSVC_(STATUS|COMMAND)_ENDPOINT "tcp://127\.0\.0\.1:([0-9]+)"$@\2@p' "$root/printsvc/src/config.h")
    port=$(one 'Digital Factory port' "$(sed -n 's/^#define DF_PUB_PORT \([0-9]\{1,\}\)$/\1/p' "$root/dfsvc/src/main.c")")
    rows+="tcp/$port deneb-dfsvc 127.0.0.1"$'\n'
    port=$(one 'Digital Factory bridge port' "$(sed -n 's/^#define DENEB_GUI_PUB_PORT \([0-9]\{1,\}\)$/\1/p' "$root/web/src/df_bridge.c")")
    rows+="tcp/$port deneb-api 127.0.0.1"$'\n'
    compare loopback 3 "$rows"
}

# Print METHOD PATH FLAG ADMIN OPTIONAL for each route of the API route table.
routes() {
    local table=$root/web/src/api_http.c materials
    materials=$(sed -n 's/^#define CLUSTER_MATERIALS_PATH "\([^"]*\)"$/\1/p' "$root/web/src/api_cluster.h")
    awk -v materials="$materials" '
        BEGIN { depth = 0 }
        /^static const api_route_t routes\[\] = \{/ { inside = 1; next }
        !inside { next }
        /^[ \t]*\{NULL, NULL, NULL, 0\}/ { inside = 0; done = 1; next }
        /^#if/ {
            stack[depth] = ($1 == "#ifdef" && NF == 2 && $2 == "DENEB_IMAGE_ADMIN")
            optional_stack[depth] = ($1 == "#ifdef" && NF == 2 && $2 == "DENEB_RELEASE_CHECK")
            depth++
            next
        }
        /^#else/ { stack[depth - 1] = 0; optional_stack[depth - 1] = 0; next }
        /^#endif/ { depth--; next }
        /^[ \t]*\{"/ {
            line = $0
            if (!match(line, /^[ \t]*\{"(GET|POST|PUT|DELETE)",[ \t]*/)) { print "UNPARSED " line; next }
            method = line; sub(/^[ \t]*\{"/, "", method); sub(/".*/, "", method)
            rest = substr(line, RLENGTH + 1)
            if (rest ~ /^"[^"]*"[ \t]*,/) {
                path = rest; sub(/^"/, "", path); sub(/".*/, "", path)
            } else if (rest ~ /^CLUSTER_MATERIALS_PATH[ \t]*"[^"]*"[ \t]*,/) {
                path = rest; sub(/^CLUSTER_MATERIALS_PATH[ \t]*"/, "", path); sub(/".*/, "", path)
                path = materials path
            } else if (rest ~ /^CLUSTER_MATERIALS_PATH[ \t]*,/) {
                path = materials
            } else { print "UNPARSED " line; next }
            if (!match(line, /,[ \t]*[01]\},?[ \t]*(\/\*.*)?$/)) { print "UNPARSED " line; next }
            flag = substr(line, RSTART, RLENGTH); gsub(/[^01]/, "", flag); flag = substr(flag, 1, 1)
            admin = 0; optional = 0
            for (i = 0; i < depth; i++) { if (stack[i]) admin = 1; if (optional_stack[i]) optional = 1 }
            print method, path, flag, admin, optional
        }
        END { if (!done) print "UNPARSED route table end not found" }
    ' "$table"
}

check_routes() {
    local all method path flag admin optional open='' auth='' admin_rows='' optional_rows=''
    all=$(routes)
    while IFS= read -r line; do
        if [[ $line == UNPARSED* ]]; then fail "routes: cannot read ${line#UNPARSED }"; fi
    done <<< "$all"
    while read -r method path flag admin optional; do
        [[ $method == UNPARSED ]] && continue
        if [[ $optional == 1 ]]; then
            optional_rows+="$method $path"$'\n'
            [[ $admin == 1 ]] || fail "routes: optional route outside image administration: $method $path"
            [[ $flag == 1 ]] || fail "routes: optional route without route authentication: $method $path"
            continue
        fi
        if [[ $admin == 1 ]]; then
            admin_rows+="$method $path"$'\n'
            [[ $flag == 1 ]] || fail "routes: administration route without route authentication: $method $path"
        elif [[ $flag == 1 ]]; then
            auth+="$method $path"$'\n'
        fi
        if [[ $method != GET && $flag == 0 ]]; then
            open+="$method $path"$'\n'
        fi
    done <<< "$all"
    compare open-writes 1 "$open"
    compare auth-routes 1 "$auth"
    compare admin-routes 1 "$admin_rows"
    compare optional-routes 1 "$optional_rows"
}

# Only the shared profile passes the CMake switch to the packages.
release_check_builds() {
    local files
    files=$(grep -rlF DENEB_RELEASE_CHECK "$root/image/packages" "$root/image/build.sh" \
                "$root/image/stage-packages.sh" 2>/dev/null || true)
    files=$(sed "/^\$/d; s|^$root/||" <<< "$files" | LC_ALL=C sort -u | paste -sd ' ' -)
    printf '%s' "${files:-none}"
}

# The value of the shipped root password, if it is one the model names.
ssh_default_password() {
    local hash id salt candidate
    hash=$(awk -F: '$1 == "root" { print $2; exit }' "$root/image/files/etc/shadow")
    id=$(cut -d'$' -f2 <<< "$hash")
    salt=$(cut -d'$' -f3 <<< "$hash")
    case $id in 1|5|6) ;; *) printf 'unknown'; return ;; esac
    command -v openssl > /dev/null || { fail 'facts: openssl is needed to check the default SSH password'; printf 'unknown'; return; }
    # Only passwords the model could name are tried. Anything else is unknown.
    candidate=$(doc_rows facts 2 | sed -n 's/^ssh-default-password //p')
    if [[ -n $candidate && $(openssl passwd "-$id" -salt "$salt" "$candidate") == "$hash" ]]; then
        printf '%s' "$candidate"
    else
        printf 'unknown'
    fi
}

check_facts() {
    local conf=$root/image/packages/deneb-web/files/lighttpd.conf
    local dropbear=$root/image/files/etc/config/dropbear
    local rows='' value sessions
    rows+="http-proxy $(one 'HTTP proxy prefixes' "$(proxied "$conf" http)")"$'\n'
    rows+="https-proxy $(one 'HTTPS proxy prefixes' "$(proxied "$conf" https)")"$'\n'
    value=unknown
    if grep -Fq '$REQUEST_HEADER["X-Deneb-Request"] != "1" {' "$conf"; then value='X-Deneb-Request: 1'; fi
    rows+="write-header $value"$'\n'
    rows+="max-connections $(one 'lighttpd connection limit' "$(conf_value "$conf" server.max-connections)")"$'\n'
    value=$(awk '/^#ifdef DENEB_IMAGE_ADMIN/ { admin = 1; next } admin && /const mode_t mode = / { sub(/.*= /, ""); sub(/;.*/, ""); print; exit }' "$root/web/src/main.c")
    rows+="api-socket-mode $(one 'API socket mode' "$value")"$'\n'
    value=off
    if grep -Eq "^[[:space:]]*option PasswordAuth 'on'" "$dropbear" &&
       grep -Eq "^[[:space:]]*option RootPasswordAuth 'on'" "$dropbear"; then
        value=on
    fi
    rows+="ssh-root-password-login $value"$'\n'
    rows+="ssh-default-password $(ssh_default_password)"$'\n'
    value=$(sed -n 's/^[[:space:]]*if (n < \([0-9]\{1,\}\) || n > \([0-9]\{1,\}\)) return false;$/\1-\2/p' "$root/common/print/admin_settings.c")
    rows+="ssh-password-length $(one 'SSH password length' "$value")"$'\n'
    value=unknown
    if grep -Fxq "    CONFIG_PACKAGE_firewall4 \\" "$root/image/build.sh" &&
       grep -Fq 'firewall|firewall4|nftables|nftables-*' "$root/image/check-image-policy.sh"; then
        value=none
    fi
    rows+="firewall $value"$'\n'
    sessions=$(sed -n 's/^[[:space:]]*api_auth_add_session_token(token, \([0-9]\{1,\}\));$/\1/p' "$root/web/src/api_deneb.c" | LC_ALL=C sort -u)
    rows+="session-days $(one 'session lifetime' "$sessions")"$'\n'
    rows+="sessions-kept $(one 'session count' "$(sed -n 's/^#define MAX_TOKENS[[:space:]]\{1,\}\([0-9]\{1,\}\)$/\1/p' "$root/web/src/api_auth.c")")"$'\n'
    rows+="pair-code-seconds $(one 'pairing code lifetime' "$(sed -n 's/^#define DENEB_WEB_PAIR_SECONDS \([0-9]\{1,\}\)$/\1/p' "$root/common/print/web_pairing.h")")"$'\n'
    rows+="badge-seconds $(one 'badge duration' "$(sed -n 's/^.*now\.tv_sec - stamp < \([0-9]\{1,\}\);$/\1/p' "$root/common/print/remote_activity.h")")"$'\n'
    rows+="activity-records $(one 'activity record size' "$(sed -n 's/^enum { DENEB_EVENT_SIZE = [0-9]\{1,\}, DENEB_EVENT_LIMIT = \([0-9]\{1,\}\) };$/\1/p' "$root/common/print/remote_activity.h")")"$'\n'
    # The HTTPS route matrix must read this route table and test the same
    # material limit that lighttpd applies.
    local matrix=$root/web/tests/test_image_routes.cjs
    value=unknown
    if grep -Fq "fs.readFileSync(path.resolve(__dirname, '../src/api_http.c'), 'utf8')" "$matrix"; then value=web/src/api_http.c; fi
    rows+="route-matrix-table $value"$'\n'
    value=$(sed -n 's/^const MATERIAL_LIMIT = \([0-9]\{1,\}\) \* 1024;$/\1/p' "$matrix")
    rows+="route-matrix-material-kib $(one 'route matrix material limit' "$value")"$'\n'
    rows+="release-check-builds $(release_check_builds)"$'\n'
    value=$(sed -n 's/^override DENEB_STABLE_CHECK:=//p' "$root/image/packages/interactive.mk")
    rows+="release-check-default $(one 'release check default' "$value")"$'\n'
    compare facts 2 "$rows"
}

# Request body limits in KiB: the default, and each URL that lighttpd allows
# a larger multipart POST.
# Every request body limit in lighttpd.conf must be the top-level default
# or sit directly under an exact URL rule. A limit under any other condition
# (a prefix or regex URL, a header, a socket) would change what a route
# accepts without a row in the model, so it fails instead of being skipped.
# The preview configuration may set only its top-level default.
# limit_rules FILE NAME CLAIM: CLAIM 1 lets exact URL rules set limits.
limit_rules() {
    awk -v name="$2" -v claim="$3" '
        /\$HTTP\["url"\] == "/ { url = $0; sub(/^[^"]*"[^"]*"[^"]*"/, "", url); sub(/".*/, "", url); next }
        /server\.max-request-size[[:space:]]*=/ {
            if (claim && url != "" && $0 ~ /^[[:space:]]+server\.max-request-size = [0-9]+$/) {
                n = $0; sub(/.*= /, "", n); print url, n
            } else if ($0 !~ /^server\.max-request-size = [0-9]+$/) {
                print "unclaimed", name ":" NR
            }
            url = ""; next
        }
        { url = "" }
    ' "$1"
}
check_limits() {
    local files=$root/image/packages/deneb-web/files rows found line
    # A second top-level limit in either file would be read as the default.
    one 'preview request limit' "$(conf_value "$files/preview.conf" server.max-request-size)" >/dev/null
    rows="default $(one 'lighttpd request limit' "$(conf_value "$files/lighttpd.conf" server.max-request-size)")"$'\n'
    found=$(limit_rules "$files/lighttpd.conf" lighttpd.conf 1; limit_rules "$files/preview.conf" preview.conf 0 | grep '^unclaimed ' || true)
    while IFS= read -r line; do
        if [[ $line == unclaimed\ * ]]; then
            fail "upload-limits: ${line#unclaimed } sets a request body limit outside the top level or an exact \$HTTP[\"url\"] == rule"
        elif [[ -n $line ]]; then
            rows+=$line$'\n'
        fi
    done <<<"$found"
    compare upload-limits 2 "${rows%$'\n'}"
}

check() {
    doc=$root/docs/SECURITY_MODEL.md
    if [[ ! -f $doc ]]; then
        fail "missing ${doc#"$root"/}"
    else
        check_listeners
        check_loopback
        check_routes
        check_facts
        check_limits
    fi
    if (( failures )); then
        printf 'FAIL: the security model differs from the sources in %d place(s)\n' "$failures" >&2
        exit 1
    fi
    printf '%s\n' 'PASS: the security model matches the listeners, routes and limits in the sources'
}

selftest() {
    local fixture status
    # Global so the EXIT trap can still see it after this function returns.
    scratch=$(mktemp -d)
    trap 'rm -rf "$scratch"' EXIT

    seed() {
        fixture="$scratch/$1"
        mkdir -p "$fixture/docs" "$fixture/image/packages/deneb-web/files" "$fixture/image/files/etc/config" \
                 "$fixture/printsvc" "$fixture/dfsvc" "$fixture/web" "$fixture/ui"
        cp "$root/docs/SECURITY_MODEL.md" "$fixture/docs/"
        cp "$root/image/packages/deneb-web/files/lighttpd.conf" "$root/image/packages/deneb-web/files/preview.conf" \
           "$fixture/image/packages/deneb-web/files/"
        mkdir -p "$fixture/image/packages/deneb-ui/files"
        cp "$root/image/packages/deneb-ui/files/deneb.config" "$fixture/image/packages/deneb-ui/files/"
        cp "$root/image/files/etc/config/dropbear" "$fixture/image/files/etc/config/"
        cp "$root/image/files/etc/shadow" "$fixture/image/files/etc/"
        cp "$root/image/build.sh" "$root/image/check-image-policy.sh" "$root/image/stage-packages.sh" "$fixture/image/"
        cp "$root/image/packages/interactive.mk" "$fixture/image/packages/"
        local package
        for package in "$root"/image/packages/*/Makefile; do
            mkdir -p "$fixture/image/packages/$(basename "$(dirname "$package")")"
            cp "$package" "$fixture/image/packages/$(basename "$(dirname "$package")")/"
        done
        cp -R "$root/common" "$fixture/"
        cp -R "$root/printsvc/src" "$fixture/printsvc/"
        cp -R "$root/dfsvc/src" "$fixture/dfsvc/"
        cp -R "$root/web/src" "$fixture/web/"
        mkdir -p "$fixture/web/init" "$fixture/web/tests"
        cp "$root/web/init/deneb-mdns.init" "$fixture/web/init/"
        cp "$root/web/tests/test_image_routes.cjs" "$fixture/web/tests/"
        cp -R "$root/ui/src" "$fixture/ui/"
    }

    # expect_failure CASE PATTERN: the check must fail and name the drift.
    expect_failure() {
        status=0
        "$SCRIPT_DIR/check-security-model.sh" --root "$fixture" > "$scratch/$1.log" 2>&1 || status=$?
        if [ "$status" -eq 0 ]; then
            cat "$scratch/$1.log" >&2
            printf 'FAIL: selftest %s: drift was accepted\n' "$1" >&2
            exit 1
        fi
        if ! grep -Fq -- "$2" "$scratch/$1.log"; then
            cat "$scratch/$1.log" >&2
            printf 'FAIL: selftest %s: missing diagnostic %s\n' "$1" "$2" >&2
            exit 1
        fi
        printf 'PASS: selftest rejects %s\n' "$1"
    }

    seed clean
    if ! "$SCRIPT_DIR/check-security-model.sh" --root "$fixture" > "$scratch/clean.log" 2>&1; then
        cat "$scratch/clean.log" >&2
        printf '%s\n' 'FAIL: selftest: unchanged copy of the tree failed' >&2
        exit 1
    fi
    printf '%s\n' 'PASS: selftest accepts the current tree'

    seed extra-port
    printf '$SERVER["socket"] == ":8080" {\n}\n' >> "$fixture/image/packages/deneb-web/files/lighttpd.conf"
    expect_failure 'a new lighttpd listener' "listeners: the sources have 'tcp/8080 lighttpd 0.0.0.0 on off'"

    seed ssh-port
    sed -i "s/option Port '22'/option Port '2222'/" "$fixture/image/files/etc/config/dropbear"
    expect_failure 'a changed SSH port' "listeners: the model lists 'tcp/22 dropbear"

    seed ssh-on
    sed -i "s/option enable '0'/option enable '1'/" "$fixture/image/files/etc/config/dropbear"
    expect_failure 'SSH on at boot' "listeners: the sources have 'tcp/22 dropbear any on on'"

    seed mdns-off
    sed -i 's/^\([[:space:]]\{1,\}disabled_services="\)/\1deneb-mdns /' "$fixture/image/build.sh"
    expect_failure 'discovery off on the installed image' "listeners: the sources have 'udp/5353 deneb-mdns 0.0.0.0 off off'"

    seed mdns-init-off
    sed -i '/deneb\.mdns\.enabled/s/echo "1"/echo "0"/' "$fixture/web/init/deneb-mdns.init"
    expect_failure 'discovery off by default in the init script' 'listeners: unreviewed mDNS startup rule'

    seed mdns-config-off
    printf '%s\n' 'config mdns "mdns"' '    option enabled "0"' >> "$fixture/image/packages/deneb-ui/files/deneb.config"
    expect_failure 'discovery disabled in the shipped configuration' 'listeners: cannot confirm the mDNS init default'

    seed open-route
    sed -i 's|^\(    {"PUT",  "/api/v1/print_job/state",.*\),[[:space:]]*1},|\1, 0},|' "$fixture/web/src/api_http.c"
    expect_failure 'a write route without authentication' "open-writes: the sources have 'PUT /api/v1/print_job/state'"

    seed new-route
    sed -i 's|^\(    {"GET",  "/api/v1/deneb/print_backend",.*\)$|\1\n    {"POST", "/api/v1/deneb/reboot", api_deneb_version_get, 0},|' "$fixture/web/src/api_http.c"
    expect_failure 'a new unauthenticated route' "open-writes: the sources have 'POST /api/v1/deneb/reboot'"

    seed open-admin
    sed -i 's|^\(    {"GET",  "/api/v1/deneb/admin/diagnostics",.*\),[[:space:]]*1},|\1, 0},|' "$fixture/web/src/api_http.c"
    expect_failure 'an administration route without authentication' 'administration route without route authentication: GET /api/v1/deneb/admin/diagnostics'

    seed wild-bind
    printf '%s\n' 'static const char *ep = "tcp://*:5560";' 'void f(void *s) { zmq_bind(s, ep); }' > "$fixture/ui/src/listener.c"
    expect_failure 'a new listener off loopback' 'loopback: endpoint off loopback in ui/src/listener.c'
    expect_failure 'a socket in an unreviewed file' 'loopback: unreviewed socket in ui/src/listener.c'

    seed reviewed-file
    printf '%s\n' 'static void public_listener(int fd, struct sockaddr_in *any) {' \
        '    if (bind(fd, (struct sockaddr *)any, sizeof(*any)) < 0) return;' '}' >> "$fixture/web/src/main.c"
    expect_failure 'a second socket in a reviewed file' 'loopback: unreviewed socket in web/src/main.c: if (bind(fd, (struct sockaddr *)any'

    seed http-api
    sed -i 's|^    } else \$HTTP\["url"\] =^ "/api/" {$|    } else $HTTP["url"] =^ "/api/" {\n        proxy.server = ( "" => ( "host" => ( "socket" => "/var/run/deneb-api.sock" ) ) )|' \
        "$fixture/image/packages/deneb-web/files/lighttpd.conf"
    expect_failure 'the Web API over plain HTTP' "facts: the sources have 'http-proxy /api/ /cluster-api/v1/ =/api/v1/system'"

    seed http-system-prefix
    sed -i 's|\["url"\] == "/api/v1/system"|["url"] =^ "/api/v1/system"|' "$fixture/image/packages/deneb-web/files/lighttpd.conf"
    expect_failure 'more than one Web API path over plain HTTP' "facts: the sources have 'http-proxy /api/v1/system /cluster-api/v1/'"

    seed material-limit
    sed -i 's/server.max-request-size = 128$/server.max-request-size = 256/' "$fixture/image/packages/deneb-web/files/lighttpd.conf"
    expect_failure 'another material upload limit' "upload-limits: the sources have '/cluster-api/v1/materials 256'"

    seed prefix-limit
    printf '%s\n' '$HTTP["url"] =^ "/cluster-api/v1/materials" {' '    server.max-request-size = 65536' '}' \
        >>"$fixture/image/packages/deneb-web/files/lighttpd.conf"
    expect_failure 'an upload limit under a prefix URL rule' 'upload-limits: lighttpd.conf:'

    seed preview-limit
    printf '%s\n' '$HTTP["url"] == "/api/v1/print_job" {' '    server.max-request-size = 51200' '}' \
        >>"$fixture/image/packages/deneb-web/files/preview.conf"
    expect_failure 'an upload limit in the preview configuration' 'upload-limits: preview.conf:'

    seed preview-default
    echo 'server.max-request-size = 65536' >>"$fixture/image/packages/deneb-web/files/preview.conf"
    expect_failure 'a second preview request limit' 'could not read preview request limit'

    # No preview default at all also fails: lighttpd would then fall back to
    # its built-in limit, which the model does not describe.
    seed preview-no-default
    sed -i '/^server\.max-request-size/d' "$fixture/image/packages/deneb-web/files/preview.conf"
    expect_failure 'a preview configuration without a request limit' 'could not read preview request limit'

    seed badge
    sed -i 's/now\.tv_sec - stamp < 15;/now.tv_sec - stamp < 30;/' "$fixture/common/print/remote_activity.h"
    expect_failure 'a longer LAN badge' "facts: the sources have 'badge-seconds 30'"

    seed password
    sed -i 's|^root:[^:]*:|root:$6$othersalt$Dhd0yR7Rm9ZxW1n2lVq8uDP5wUXXWfOq7r0pK2l3S0f1qSY0a2RkX0F5r4vz3JqHkqv0K1u9Q5m2n8X3yZ1aB.:|' \
        "$fixture/image/files/etc/shadow"
    expect_failure 'a changed default SSH password' "facts: the sources have 'ssh-default-password unknown'"

    seed release-unguarded
    sed -i '/^#ifdef DENEB_RELEASE_CHECK$/{N;N;s/^#ifdef DENEB_RELEASE_CHECK\n\(.*admin\/release.*\)\n#endif$/\1/}' "$fixture/web/src/api_http.c"
    expect_failure 'the release route built into every image with administration' \
        "admin-routes: the sources have 'POST /api/v1/deneb/admin/release'"

    seed release-image
    sed -i 's|^\(\t-DDENEB_IMAGE_ADMIN=$(DENEB_IMAGE_ADMIN) \\\)$|\1\n\t-DDENEB_RELEASE_CHECK=ON \\|' \
        "$fixture/image/packages/deneb-web/Makefile"
    expect_failure 'a package setting the release check independently' \
        "facts: the sources have 'release-check-builds image/packages/deneb-web/Makefile image/packages/interactive.mk'"

    seed release-default
    sed -i 's/^override DENEB_STABLE_CHECK:=OFF$/override DENEB_STABLE_CHECK:=ON/' "$fixture/image/packages/interactive.mk"
    expect_failure 'an enabled release check by default' "facts: the sources have 'release-check-default ON'"

    seed release-auth
    sed -i '/admin\/release/s/1},/0},/' "$fixture/web/src/api_http.c"
    expect_failure 'the release check without authentication' 'optional route without route authentication'

    seed release-admin
    sed -i '/^#ifdef DENEB_RELEASE_CHECK$/i #endif' "$fixture/web/src/api_http.c"
    sed -i '/^#ifdef DENEB_RELEASE_CHECK$/{N;N;a #ifdef DENEB_IMAGE_ADMIN
    }' "$fixture/web/src/api_http.c"
    expect_failure 'the release check outside administration' 'optional route outside image administration'

    seed doc-row
    sed -i '/^| `DELETE \/cluster-api\/v1\/print_jobs\/` |/d' "$fixture/docs/SECURITY_MODEL.md"
    expect_failure 'a route missing from the model' "open-writes: the sources have 'DELETE /cluster-api/v1/print_jobs/'"
}

case "${1:-}" in
    --selftest)
        [ "$#" -eq 1 ] || usage
        selftest
        ;;
    --root)
        [ "$#" -eq 2 ] || usage
        root=$(cd "$2" && pwd)
        check
        ;;
    '')
        check
        ;;
    *)
        usage
        ;;
esac
