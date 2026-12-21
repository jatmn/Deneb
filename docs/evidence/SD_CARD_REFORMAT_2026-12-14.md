# microSD reformat option, 2026-12-14

**SOURCE + HOST.** This record covers the reformat option of roadmap
Phase 4 item 11 and Phase 6 Part B on the touchscreen and in the Web UI.
No printer, card or block device was used. No image build has a
block-device backend, so both interfaces report that formatting is not
available in this build.

```sh
cmake -S printsvc -B build/ci-printsvc -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-printsvc --parallel
ctest --test-dir build/ci-printsvc --output-on-failure -R storage
cmake -S ui -B build/ci-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-ui --parallel
ctest --test-dir build/ci-ui --output-on-failure -R 'sd-format|locale'
cmake -S web -B build/ci-web -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-web --parallel
ctest --test-dir build/ci-web --output-on-failure -R 'admin-format|image-https|image-routes|browser-motion|browser-sse'
```

## Audit before this change

| Roadmap requirement | Before | Now |
| --- | --- | --- |
| Option on the touchscreen (Phase 4 item 11) | Read-only layout preview and a red "Disabled in this build" note on **Access and storage** | **Reformat microSD** opens a confirmation screen ([`screen_sd_format.c`](../../ui/src/screens/screen_sd_format.c)) |
| Option in the Web UI | Read-only preview on Settings | **Reformat microSD** button and the two-step route `/api/v1/deneb/admin/format` |
| One owner for the operation | [`offer_format` / `execute_layout`](../../common/print/sd_card_format.h) compiled only into the storage fixture | Both interfaces call `deneb_sd_format_offer` and `deneb_sd_format` in [`sd_card.c`](../../common/print/sd_card.c), which wrap the same helper. No second implementation |
| Red warning naming what is erased | Generic red note | Red text on both: print files, print history, material catalog, logs and the owner's other files |
| Erase nothing before confirmation | Nothing could erase | A single-use token for the exact card shown; the Web adds a random 60-second confirmation that any PUT spends |
| Refuse during a print or upload | Not applicable | Refused during a print, pause, error, pending Stop or lost controller link, and while any shared card lock (upload, job, history, material import) is held |
| Nothing starts until formatting ends | Not applicable | The caller holds the exclusive maintenance lock from before the owner starts until it returns; the owner checks that the caller's own descriptor holds it |
| Card accepted again afterwards | The fixture accepted the new layout | Unchanged helper: the card's receipt is stored or replaced and a new lease works without a restart |
| HTTPS only (Phase 4 item 12) | Settings routes were HTTPS-only | The format route uses the same gate: HTTPS, finished Web setup and the router's session check |
| Full-card layout of Phase 3 item 3 | Planned in the helper | Unchanged: 1 MiB reserved, a 1 GiB log partition, the rest for print files |
| Block-device backend (partition table, filesystems, mounts) | Missing | **Missing.** No image build defines `DENEB_SD_FORMAT_BACKEND`; see the open owner decision below |
| Format choice in the changed-card prompt (Phase 3 item 3) | Only **Use as is** | Unchanged. The prompt can link to the same screen once a backend exists |

## The owner of the operation

`deneb_sd_format_supported` is false unless a build names a backend with
`DENEB_SD_FORMAT_BACKEND`. Without one, `deneb_sd_format_offer` returns 0
and `deneb_sd_format` refuses, and the helper is not compiled into the
image's programs at all. With a backend, the offer is the existing
`offer_format`, and the format is the existing stage sequence of
`execute_layout`, split so that the caller can hold the lock:
`execute_confirmed` checks the token and that the caller's descriptor holds
the exclusive lock, then runs the stages and the acceptance under it.
`deneb_sd_format` returns the card state after acceptance, `ready` only when
the card can take print files and logs again.

The [storage fixture](../../printsvc/tests/test_sd_card.c) now also runs
the public path with a simulated backend. It covered refusal while a lease
is held, a missing lock, a token spent by a refusal, a lock held by another
descriptor (exclusive or shared), a successful format with every stage
once and the lock held at each stage, a refused replay, the owner's file
gone, a new lease without restart and the stored identity.

## Touchscreen

[`deneb-sd-format-tests`](../../ui/tests/test_sd_format.c) drives the
screen against a stub of the owner and a real lock file in a temporary
directory. It checked:

- the warning is red and names print files, print history, material
  catalog, logs and other files;
- a build without a backend shows **Formatting is not available in this
  build** and never asks the owner for an offer;
- Cancel erases nothing and leaves the lock free. Reopening while the
  previous check is pending shows **Cannot format now**. Confirm stays
  disabled even after that check finishes. Close and reopen the page
  once the check finishes to request fresh details. A tap before those
  details appear cannot confirm the format.
- a print, a pending Stop, a lost controller link, an upload holding the
  shared lock, a print admitted just as the lock was taken, an expired
  30-second confirmation and a card the owner cannot format each refuse
  without calling the format;
- two taps on **Erase and format** call the owner once; the lock is held
  before and after the call, no shared lock can be taken meanwhile, Cancel
  is disabled, and leaving and reopening the screen shows the format still
  running;
- the lock is released afterwards, success shows **Card formatted and
  ready**, and a failure shows **Formatting failed**.

Six source mutations (no idle check under the lock, a lock never released,
no pending Stop check, double Confirm, no expiry, Cancel while formatting)
each failed the test.

## Web route

[`deneb-admin-format-tests`](../../web/tests/test_admin_format.c) calls the
handlers and their worker against a stub of the owner. It checked plain
HTTP and an unpaired printer (403), a missing, malformed, wrong, spent,
superseded or expired confirmation (400, or 409 with outcome `expired`),
refusal during a print, a pending Stop, a lost controller link, an
unsupported build, no eligible card and an upload holding the lock (409
with outcome `rejected`), a print admitted just as the lock was taken, a
worker that never starts releasing the lock, a successful format with the
lock already held before the worker and the owner called once under it
and released afterwards, a refused replay, and a failed format reported
as 503. Eight source mutations (no expiry, no spending, a failed lock
ignored, no HTTPS check, no Stop check, no idle check under the lock, no
release when the worker never starts, and expiry reported as busy) each
failed the test.

`deneb-image-https-tests` runs the route behind the packaged lighttpd
configuration. Before setup both requests got 403; over plain HTTP, with
or without a forged HTTPS marker, 403; malformed bodies 400; in Open
Access the settings read reported `format: false` and a preparation got
409 because the fixture, like every image, has no backend; with a Web
password and no or an invalid session 401; with a session 409.
`deneb-image-routes-tests` checks that both methods are in the route table
its transport matrix walks, so plain HTTP refuses them even with a forged
HTTPS marker or a session, and that over HTTPS they reach the API.

The browser test in `test_ui_motion.cjs` checked that the button stays
disabled without a backend, sends nothing over HTTP, sends one preparation
per click, shows the confirmation text from the catalog with the layout,
sends nothing when the user declines, sends exactly the returned
confirmation when the user accepts, and reports an expired confirmation,
refusals and failures with different messages. `test_api_sse.cjs` checked
that the API client passes the reply's outcome to the page.
Every Web catalog carries the new strings.

## Open owner decision

This section and the next describe 2026-12-14. Since then an
[experimental formatter](../../image/README.md#reformatting-the-microsd-card)
that calls `mke2fs` was written and tried on a virtual card. The image
recipes leave it off, and the owner's decision is still open.

The backend needs a tool that creates filesystems on the card. The image
recipe selects no filesystem-creation package such as `e2fsprogs` and keeps
OpenWrt's default BusyBox selection, which this record did not inspect for
`mkfs` applets; no Deneb code calls one. A packaged formatter is a
dependency, which AGENTS.md admits only with a measured benefit and
approval. A formatter written in Deneb's own C is new destructive code with
no upstream history. The process that formats is part of the same
decision: the touchscreen owns the card's mounts today, but the Web route
calls the owner from `deneb-api`. The questions are recorded in the
[roadmap](../PLATFORM_MODERNIZATION_ROADMAP.md#open-owner-decisions). Until
it is answered, formatting stays unavailable.

## Remaining gates

**PLANNED / BLOCKED on target.**

- Choose and measure the formatter, then write the backend: unmount the
  card's volumes without forcing busy mounts, write the partition table,
  create both filesystems and mount them, in the process the owner
  chooses for the Web route.
- Format authorized disposable cards on the installed image from both
  interfaces: no erasure before Confirm, refusal during a print and an
  upload, no job or upload during formatting, failures between stages,
  power loss, and print files and logs on the card again without a reboot.
- Link the changed-card prompt of Phase 3 item 3 to the same screen.
