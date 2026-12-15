# Free print storage before a browser upload

**SOURCE + HOST** on 2026-12-14. The original tests used temporary
directories, a local HTTPS proxy, the stub backend and simulated browser
controls. A **HOST** test on 2026-12-15 exercised the image storage reader
with a simulated card. Neither run used a printer.

## Behavior

The [upload card](../../web/www/js/network.js) on **Jobs** shows the free
print storage on the microSD card. It reads it from
`GET /api/v1/deneb/admin/storage`, which returns `{"free_bytes":N}`. The
route has the same HTTPS, setup and session rules as the other
administration routes.

The value comes from the same calculation the upload stager uses
([`api_upload_room`](../../web/src/api_print_job.c)). That is the available
space on the print volume less a 1 MiB metadata reserve, counted in whole
allocation units. The reading opens the card only through the
background-reader lease. It never enrolls or mounts a card. It runs on the
single administration worker, like the reservation, so it never blocks the
event loop.

When **Upload and print** is pressed, the browser reads free space again
before it asks for confirmation:

- If a G-code file is larger than the free space, the card says so and
  nothing is sent: no confirmation, no reservation and no transfer.
- A UFP file is unpacked on the printer and its G-code size is not visible
  to the browser. If the archive alone is larger than the free space, the
  confirmation adds a warning, and the user decides.
- Before the first reading the line is empty. If free space cannot be
  read, the card says it is unknown and the upload
  proceeds as before.

In every case the printer checks again when it stages the file and still
refuses with 507 `Insufficient print storage`. The reading is a snapshot:
a Cura upload or a print can use space between the reading and the stage.

The 30-second deadline that covered hashing and reservation now also
covers the free-space reading and starts again once the user confirms.
Declining the confirmation keeps the chosen file and reports nothing.

## Choices and measurements

A separate read route was chosen over adding the value to the reservation
reply. The browser keeps an earlier reservation per file digest and then
skips the reservation request, so the reply cannot always carry it. The
Settings read (`GET /api/v1/deneb/admin`) reports the planned card layout,
not the space left, and the open reformat change rewrites it.

Host build, x86-64, `MinSizeRel`, `DENEB_IMAGE_STORAGE` and
`DENEB_IMAGE_ADMIN` on, compared with `origin/main` at `319359d`:

| Item | Before | After |
| --- | ---: | ---: |
| `deneb-api` text | 190,872 B | 191,303 B |
| `deneb-api` data | 6,168 B | 6,200 B |
| `network.js` | 13,541 B | 15,525 B |
| `network.js`, `gzip -9` | 3,560 B | 4,087 B |

Each Web catalog grows by four strings. Opening **Jobs** costs one more
administration request, and each upload costs one more before its
confirmation. The administration worker serves one request at a time, so
a free-space read that meets a busy worker gets 503 and shows as unknown.

## Tests

- The [browser fixture](../../web/tests/test_network.cjs) checks the
  display, the refusal of an oversized G-code file before any question,
  reservation or transfer, an exact fit, the UFP warning, a declined
  confirmation, and unreadable, negative or non-numeric replies.
- The [storage test](../../web/tests/test_storage_upload.c) checks that the
  shared calculation leaves 1 MiB and agrees with the stager's refusals at
  the boundary.
- The [HTTPS test](../../web/tests/test_image_https.cjs) checks that the
  route refuses before setup, over plain HTTP and with a query, sends
  `no-store`, and reports the host volume's available space less 1 MiB.

`ctest --test-dir build/ci-web --output-on-failure` passed all 19 tests.

**HOST** on 2026-12-15. The [card reader test](../../web/tests/test_admin_storage.c)
runs the image storage handler and worker with a simulated card. It checks
that the worker measures the leased volume and releases the lease even when
the measurement fails. With 4 KiB blocks, 255 and 256 available blocks both
yield zero usable bytes and 258 yield 8192. A missing, unavailable or
read-only card and a failed measurement each return 503. This test and the
storage upload, browser network and HTTPS tests passed.

## Open

**BLOCKED** for target proof. On the installed image, compare the
displayed value with the card's free space and confirm that an oversized
G-code file is refused without a transfer.
