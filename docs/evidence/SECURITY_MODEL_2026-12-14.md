# Network security model inventory and checks

2026-12-14 · Phase 4 item 9, Part B remote-control security ·
**SOURCE + HOST**. There was no printer access. Nothing here proves the
behavior of an installed printer.

## Inventory

The [security model](../SECURITY_MODEL.md) lists every listener and route
of the image. It was read from these sources at `319359d` and checked
again at `b3bfbcc`, which added the free-storage administration route
and the 128 KiB material upload limit, and at `4994aa2`, which added the
microSD reformat administration routes:

- the installed and preview lighttpd configurations in
  [`image/packages/deneb-web/files`](../../image/packages/deneb-web/files);
- the boot services of [`image/build.sh`](../../image/build.sh) for each
  profile, and the Dropbear, network, system and wireless defaults in
  [`image/files/etc/config`](../../image/files/etc/config);
- every `bind`, `listen` and `zmq_bind` call and every `tcp://` endpoint
  in `common`, `printsvc/src`, `web/src`, `dfsvc/src` and `ui/src`;
- the API [route table](../../web/src/api_http.c), the handlers' own
  checks in `api_admin.c`, `api_deneb.c`, `api_auth.c` and
  `api_cluster.c`, and the [activity writer](../../common/print/remote_activity.h).

The image build forbids `dnsmasq`, `odhcpd`, `hostapd`, `wpad`, `uhttpd`,
LuCI, `ppp` and `firewall4`, and the image policy check refuses them and
`nftables` in the package manifest. The listeners left are lighttpd,
`deneb-mdns`, Dropbear when switched on, and the loopback buses.

## Request probes

The image-administration API fixture of the Web host build
(`deneb-api-upload-fixture`, stub printer backend) ran in an empty
directory. Requests went straight to its socket with `X-Deneb-HTTPS: 1`,
as lighttpd sends it for HTTPS. The three states were set by the fixture's
`web-auth.conf`.

```sh
cmake -S web -B build/ci-web -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-web --parallel
fixture=$PWD/build/ci-web/deneb-api-upload-fixture
probe=$(mktemp -d) && cd "$probe"
# The fixture opens these relative paths; they start empty.
mkdir tmp spool config delta override locales
# Unconfigured: no web-auth.conf. Open Access:
#   printf 'setup_complete=1\nauth_disabled=1\n' > web-auth.conf
# Web password:
#   printf 'setup_complete=1\nauth_disabled=0\npassword=%s\n' \
#       "$(openssl passwd -5 example)" > web-auth.conf
# chmod 600 web-auth.conf
"$fixture" & api=$!
sleep 1
# METHOD PATH BODY, sent as lighttpd sends an HTTPS request.
req() {
    curl -s -o /dev/null -w "%{http_code} $1 $2\n" --unix-socket api.sock -X "$1" \
        -H 'X-Deneb-HTTPS: 1' -H 'Content-Type: text/plain' --data-binary "$3" "http://x$2"
}
req PUT /api/v1/printer/bed/temperature 40
req PUT /api/v1/deneb/admin/ssh on
req GET /api/v1/deneb/print_jobs ''
cat deneb-remote.activity
kill "$api"
```

| Request | Unconfigured | Open Access | Web password, no session |
| --- | --- | --- | --- |
| `PUT /api/v1/printer/bed/temperature` | 200 | 200 | 401 |
| `PUT /api/v1/printer/heads/0/extruders/0/hotend/temperature` | 200 | not run | not run |
| `PUT /api/v1/print_job/state` | 200 | not run | not run |
| `PUT /api/v1/deneb/admin/ssh` | 403 | 503, past the access checks; the fixture has no Dropbear | 401 |
| `PUT /api/v1/deneb/admin/wifi` | 403 | not run | not run |
| `GET /api/v1/deneb/print_jobs` | 403 | 200 | 401 |
| `GET /api/v1/deneb/events` | not run | not run | 401 |
| `GET /api/v1/system/log` | 200 | 200 | 200 |
| `GET /api/v1/printer` | not run | 200 | 200 |
| `PUT /cluster-api/v1/print_jobs/{uuid}/action` | not run | 409, no such job | 409, no such job |

The unconfigured fixture wrote one `routed` activity record for each
write, including the two administration requests it then refused with
403. This confirms that `routed` means only that route authentication
passed.

**Finding.** Before the first Web setup, route authentication treats the
printer as Open Access. The REST API accepts heating, motion, light and
print requests from anyone who reaches HTTPS, while administration and
saved history stay refused. The installed image starts in this state.
The model states it, and the choice is listed under the roadmap's open
owner decisions.

Further gaps read from source and recorded in the model: no attempt limit
on sign-in, sessions that survive a password change, open reads of the
system log tail with a Web password set, and loopback buses without
credentials.

## Inventory check

[`tools/check-security-model.sh`](../../tools/check-security-model.sh)
derives the listener, loopback, route, upload-limit and fact tables
from the sources above and compares them with the model. Its self-test
copies the inputs and makes one change at a time. Each of these
failed the check with a message naming the change: a new lighttpd
socket, Dropbear on another port, Dropbear on at boot, discovery off
on the installed image, a write route losing authentication, a new
unauthenticated route, an administration route without authentication,
a `zmq_bind` to `tcp://*` in a new file, a second `bind` in a reviewed
file, the Web API proxied over HTTP, another material upload limit,
an upload limit under a prefix URL rule, an upload limit in the preview
configuration, a longer LAN badge, another default SSH password and a route deleted
from the model. The unchanged copy passed.

Added on 2026-12-15 (#341), after the run above: the self-test also
fails a `preview.conf` with a second top-level request limit, or with
none. Both cases and the unchanged copy passed on 2026-12-15.

```sh
bash tools/check-security-model.sh
bash tools/check-security-model.sh --selftest
shellcheck tools/check-security-model.sh
```

## Limits

- The check reads configuration and source. It cannot see what OpenWrt
  starts outside the Deneb packages, or an address family a program picks
  at run time. A port scan of the installed image is a TARGET gate.
- The check confirms that the [route matrix](../../web/tests/test_image_routes.cjs)
  reads the same route table and tests the same material limit as
  lighttpd. The route classes themselves are tested by that matrix
  ([record](WEB_HTTPS_ROUTES_2026-12-14.md)), not by this check.
- The probes used a stub backend. A 200 means the API accepted the
  request, not that a printer acted.
