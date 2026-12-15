# Browser upload phases, cancel and job history results

**SOURCE + HOST** on 2026-12-15. The tests used simulated browser
controls, temporary directories, the local HTTPS proxy and the stub
backend. No printer was used. The installed-image checks are listed
under [Open](#open).

## Upload progress and cancel

The [upload card](../../web/www/js/network.js) on **Jobs** shows three
phases in its status line:

1. preparing, while the file is hashed and reserved;
2. sending, while the browser sends the file;
3. sent, while the printer checks the file. **Cancel upload** is greyed
   out in this phase, and the line says why.

Under the progress bar the card shows the bytes sent and the total, in MiB.
The progress bar's `aria-describedby` points to that text. The counts stay
outside the `role="status"` line, so a screen reader announces only phase
changes and the final result, not every progress event. The line is
rewritten only when its text changes.

What the card reports depends on when the transfer stops:

| When it stops | Result shown |
| --- | --- |
| **Cancel upload** before the request opens | File not sent |
| **Cancel upload** after the request opens | Upload cancelled. The printer deletes any partial file. Check Jobs before trying again |
| Timeout or network failure after the request opens | Upload unconfirmed, as before |

A cancel closes the connection. The API sends nothing on to the print
service until it holds the whole body. A body that arrived just before the
cancel can still start, so the cancelled result keeps "Check Jobs".

The API already removed partial files and released the card on a
disconnect. `deneb-storage-upload-tests`, a host build of the
`DENEB_IMAGE_STORAGE` source with a simulated card lease, now checks this:

- A disconnect in the middle of the body deletes the partial upload file
  and releases the card lease.
- A disconnect after the body arrived, while the worker stages it, keeps
  the lease until the worker is collected. It commits nothing; the test
  wrapper aborts on any commit. It then deletes the upload file, releases
  the lease and sends no reply.
- If `release_upload` no longer deletes the upload file, the test fails.

The non-image proxy path is still covered by the
[proxy cancellation test](../../web/tests/test_proxy_upload.cjs).

## Job history results

Jobs reads the existing `GET /api/v1/deneb/print_jobs` history. This change
adds no route and changes no history format.

Each row now shows:

- its result in the browser language: completed, stopped or error;
- `interrupted`, styled as a warning, once a print service writes that
  result (open PR #315);
- any other result exactly as saved;
- the local date and time from `finished_at`.

A missing or malformed time is left out. So is a year before 2025, which
means the printer clock was not set. If the browser rejects the selected
language tag, the browser default is used.

## Measurements

| File | Before | After | Before, `gzip -9` | After, `gzip -9` |
| --- | ---: | ---: | ---: | ---: |
| `network.js` | 15,623 B | 17,028 B | 4,122 B | 4,534 B |
| `ui.js` | 31,873 B | 33,240 B | 6,730 B | 7,230 B |
| `style.css` | 8,798 B | 8,812 B | 2,739 B | 2,746 B |
| `en.json` | 7,541 B | 8,028 B | 2,389 B | 2,509 B |

The C code did not change. The baseline is `origin/main` at `9a5f4913`.

## Validation

```sh
cmake -S web -B build/ci-web -DBUILD_HOST_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-web --parallel
ctest --test-dir build/ci-web --output-on-failure   # 21/21 passed
sh tools/deneb-web-ui-xss-selftest.sh
TZ=Asia/Kolkata node web/tests/test_ui_motion.cjs
```

The browser network test fails on the previous `network.js`.

## Open

- **TARGET, BLOCKED** until an installed image exists:
  - upload and cancel during the transfer from a browser on the installed
    image, and a client disconnect while the file is staged (the browser
    offers no Cancel then);
  - then check that the spool and the upload directory hold no leftover
    file, and that a card action such as reformat is admitted again.
- **TARGET:** a history read with a set clock, and an `interrupted` row
  after #315 merges.
- No browser matrix is defined. The phase text and date format have only
  been run in Node.js 24.
