# Manual check for a newer Deneb release

2026-12-12 · Step 7 · **SOURCE + HOST**. The tests used a local TLS server,
a fake client and synthetic replies. They made no external requests, installed no
firmware and published no release.

Since 2026-12-14 no image builds this check. It waits for the owner to
name the release source and how its answer is trusted
([off switch and parser tests](RELEASE_CHECK_SWITCH_2026-12-14.md)).

## What initiates a request

In an interactive build with image administration enabled, **Settings →
Check for update** on the [touchscreen](../../ui/src/screens/release_button.h)
or the [Web UI](../../web/www/js/release_check.js) requests the stable version
once. Opening Settings, receiving status events and startup do not request it.
The touchscreen uses a background worker. The Web UI sends a fixed command
through the paired HTTPS administration API, which requires authentication
when a password is set. Its existing worker does the lookup. Neither caller
takes a URL, downloads an image or initiates installation.

The [shared checker](../../common/print/release_check.c) starts the existing
[connector](../../dfsvc/src/main.c) with only `--check-release`. This mode
uses the connector's pinned Mbed TLS and CA bundle without starting its
cloud session. It contacts only
`https://deneb3d.dev/firmware/stable.txt`. The [site file](../../website/static/firmware/stable.txt)
contains `none` until a stable OS release exists. A future stable release can
replace that single line with its three decimal components, each one to six
digits with no leading zeroes. The comparison is numeric, matching the
[offline update checker](../../tools/check-image-update.sh). A development
build shows the available stable version and says comparison is unavailable.
The response is informational and cannot authorize a firmware update.

The client receives fixed arguments and an empty environment. It skips
personal configuration and uses HTTPS with certificate verification,
no redirects, a seven-second parent deadline and a 32-byte body limit.
The worker checks the process result, HTTP 200, length and exact response
syntax before displaying any version.
No printer, job or network settings are included in the request. Like any
direct connection, it reveals the connecting address to the site.

## Checks

The interactive Debug UI, API and connector host builds linked. The setup, locale,
browser motion and local HTTPS tests passed.

- The [loopback TLS test](../../dfsvc/tests/test_tls.c) checks the fixed
  request, certificate name, a split success reply and a redirect. The
  response parser requires a single matching Content-Length and rejects
  truncated, overlong, encoded, chunked and non-200 replies. The default
  connector binary omits the command.
- The [touchscreen fixture](../../ui/tests/test_image_maintenance.c) checked
  the exact client arguments, no request on opening the page, one request
  after a tap and the no-release message. It covered equal, older, newer,
  maximum and unversioned builds, redirects, HTTP errors, an unsuccessful
  client exit, timeout, extra lines, invalid numbers, embedded NUL and
  oversized replies.
- The [browser fixture](../../web/tests/test_ui_motion.cjs) checked manual
  activation, repeated clicks, unavailable HTTP controls and rejection of
  unexpected response text. The [local HTTPS fixture](../../web/tests/test_image_https.cjs)
  exercises setup, the password gate, plaintext refusal, malformed input and
  the explicit command with a fake client.

## Remaining proof

The [profile test](../../image/check-image-policy-selftest.sh) verifies
that the interactive clients select the connector package, that the
connector depends on the CA bundle and that only the interactive Web API
selects libuci directly. The status-only RAM profile keeps administration
off. Confirm working time, networking and a numeric OS version for ordered
comparisons. Verify the deployed marker, response framing, TLS chain, failure messages, screen
layout and absence of startup traffic on that package. No live site,
printer connection or target result is claimed here.
