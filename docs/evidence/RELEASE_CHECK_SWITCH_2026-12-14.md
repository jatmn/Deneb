# Check for update: off switch and offline parser tests

2026-12-14 · Step 7 · **SOURCE + HOST**. No test opened a connection to
the internet, started a real release request, installed firmware or
touched a printer.

## What the owner decided and what is open

[Roadmap Phase 6, Part A item 3](../PLATFORM_MODERNIZATION_ROADMAP.md#part-a---parity-with-ultimaker-firmware)
decides the button: on the touchscreen and in the Web UI, it looks for a
newer Deneb release only when pressed, shows what it found and never
installs anything. The roadmap does not say where it looks or why its
answer is believed. Those are now
[open owner decisions](../PLATFORM_MODERNIZATION_ROADMAP.md#open-owner-decisions).

The [first version](RELEASE_CHECK_2026-12-12.md) asked
`https://deneb3d.dev/firmware/stable.txt` and was built into every image
with administration, the installed profile included. It now sits behind
the `DENEB_RELEASE_CHECK` build option of the touchscreen, the Web API and
the connector. The option is off by default and no image package sets it.

## What the switch removes

With the option off, which is how every image builds:

- the touchscreen has no **Check for update** button and does not link
  [the checker](../../common/print/release_check.c). The RAM preview keeps
  its locked row, which marks where the control belongs;
- the Web API has no `/api/v1/deneb/admin/release` route, so the request
  gets 404, and `/api/v1/deneb/config` omits `release_check`. The image
  Web UI leaves out [the release script](../../web/www/js/release_check.js),
  which now holds the card markup, so Settings shows no card. CMake fails
  if `index.html` would still load the script. A Web UI served from
  source still loads it, and its
  [Settings page](../../web/www/js/app.js) shows the card only when the
  API reports `release_check`;
- the connector has no `--check-release` mode, no fixed release URL and
  no request code for it. It no longer takes `DENEB_IMAGE_ADMIN`, so its
  package builds the same in every profile.

The `release.*` and `web.release.*` text strings stay in the touchscreen
and Web locale files. Those files are append-only, and the strings are
inert without the code above.

The option needs installed image administration. CMake refuses it with
the RAM preview. CI builds the touchscreen once with it on, so the code
still compiles. The Web fixture and the connector's TLS test build it on
too.

The [image policy check](../../image/check-image-policy.sh) fails any image
whose `deneb-ui`, `deneb-api` or `deneb-dfsvc` contains `--check-release`,
`/firmware/stable.txt` or the Web route, or whose Web UI under
`/www/deneb` contains the route or the card markup. Its
[self-test](../../image/check-image-policy-selftest.sh) adds each of the
seven markers to an installed fixture in turn and expects a failure. A
script that only looks up the card and reads the config flag passes. The
self-test also checks that no package recipe passes `DENEB_RELEASE_CHECK`.

## Parser and comparison

`deneb_release_parse()` is now separate from the code that starts the
client. It takes the client's output, the reply body, a newline and the
HTTP status, and does no I/O. It accepts `none` or one version of three
decimal components, each one to six digits without a leading zero. That
is the grammar of `install_file_version_valid()`, which signed update
metadata uses. The two copies remain: the second is in
`install_file_verify.c`, which the open signature work also changes.

[`deneb-release-check-tests`](../../ui/tests/test_release_check.c) runs on
fixture strings only:

- valid replies, with and without the body's own newline, and `none`;
- 88 refused replies: missing, partial or wrong status, empty bodies,
  other spellings of `none`, wrong component counts, empty components,
  leading zeros, seven or more digits, values past 32 bits, `0.0.0` and
  a test build name, signs,
  prefixes and suffixes, CR, tab and escape bytes, two versions, extra
  lines, HTML, non-ASCII digits, an overlong UTF-8 `1`, embedded NUL
  bytes in five places, a short length, a null pointer and overlong
  replies. Each leaves the shown version empty;
- 37 comparisons: equal, newer and older in each component, numeric
  rather than text order (`1.10.0` after `1.9.0`), a later component
  that cannot outweigh an earlier one, the `999999` and `0.0.1` limits,
  and installed versions that cannot be ordered (the test build names
  `0.0.0-test+COMMIT` with and without `.dirty`, `0.0.0-test+unknown`,
  `0.0.0`, a commit hash, empty, two or four components, `v` prefix, `-dirty` suffix, trailing newline,
  leading zero, seven digits, missing).

The [connector's TLS test](../../dfsvc/tests/test_tls.c) adds 43 refused
HTTP replies to its framing tests: status lines other than HTTP/1.x 200
with a reason, a 100 response before the 200, LF-only and bare-CR line
ends, folded and malformed fields, non-ASCII and DEL bytes in a header,
signed, listed, hexadecimal, empty, zero, short and 20-digit
`Content-Length` values, a repeated length in another case, any
`Transfer-Encoding`, an empty or non-identity `Content-Encoding`, and
bodies other than digits, periods or `none`. It accepts a header section
of exactly 4096 bytes and refuses one byte more, refuses a NUL in a
header, and accepts four valid variants: no space after the colon,
spaces and tabs around the length, `Content-Encoding: identity` and a
leading zero in the length.

## Installed versions

[`image/version.sh`](../../image/version.sh) names every image
([record](VERSION_IDENTITY_2026-12-14.md)). A release build is
`MAJOR.MINOR.PATCH` and never `0.0.0`. Every other build is a test
build, `0.0.0-test+COMMIT`. The touchscreen and the Web API pass the
installed version as `DENEB_VERSION`. In image builds the package
Makefiles pass the image version as `-DGIT_VERSION`, and
[`common/deneb_version.cmake`](../../common/deneb_version.cmake) passes
it through unchanged, so it is the same string as `/etc/deneb/version`.
Host builds without it get a test-build name. The parser applies that
release grammar to the stable version and to the installed one. It refuses a stable
`0.0.0`. On a test build it reports the newest release and says that
this build cannot be compared; a release build compares. No build is a
release until the release process of Phase 4 item 9 sets the version.

## Checks

Run on a Debian host on 2026-12-14, and again on 2026-12-15 after rebasing onto main (7b90001):

| Check | Result |
| --- | --- |
| `ctest --test-dir build/ci-ui` (30 tests, including the new parser test and the touchscreen fixture with a mock client) | Passed |
| Parser test built with `-fsanitize=address,undefined` | Passed |
| `ctest --test-dir build/ci-web` (21 tests, including the browser, HTTPS, route and RAM preview fixtures). The route test reads the release route from the source route table. lighttpd refuses that POST over HTTP, and over HTTPS without the Web header, before it reaches the API, so the result does not depend on the switch. The HTTPS test serves six image assets without the release script, and the browser test renders Settings with and without it | Passed |
| `ctest` for the connector with and without image storage | Passed |
| Touchscreen built with administration, with the release option and as the RAM preview | Built. Only the release build contains `--check-release` |
| Web API built with administration, then with the release option | Built. Only the release build contains the route |
| Connector built as images build it | Built, without `--check-release` or `/firmware/stable.txt` |
| `bash image/check-image-policy-selftest.sh` | Passed, including seven new refusals and one pass |
| `tools/check-security-model.sh` and its `--selftest` (2026-12-15) | Passed. The model lists the release route as unbuilt, absent from every image. The self-test refuses the route without its switch guard and an image build file that names the switch |

Four of six hand-made mutants of the parser failed the new test. Removing
the length bound needed the sanitizer build to fail, because the overflow
it allows does not change a result. One mutant did not apply.

## Remaining proof

When the owner has decided the source, the trust and the version scheme,
enable the option in the installed profile, then confirm on the printer:
no request at startup or on opening Settings, one request per press, the
bounded wait and failure message without a network, and the result
screen on both the touchscreen and the Web UI.
