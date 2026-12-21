# Interrupted-print and update notices, 2026-12-14

**SOURCE + HOST** · Roadmap Phase 6, Part A, item 2 (start-up and status).
Host builds on `main` at `319359d` plus this change. No printer was
connected, and nothing here is checked on the printer.

## Audit

This audit uses only the repository's own records. It does not open stock
UltiMaker content. [STOCK_UI_COVERAGE.md](../STOCK_UI_COVERAGE.md) names
stock welcome, update-success and recovered-print pages in the start-up
flow. The repository records no further detail about them, such as whether
stock offers to resume. That question goes to the owner (see below).

| Event | Stock, per repository records | Deneb before | Deneb after |
| --- | --- | --- | --- |
| Power loss or restart during a print | A recovered-print page exists | No record of the job. After restart, status is idle with no sign of the print. History has no entry because the Web service only writes history when it sees a print end | A card record of the running job survives the restart. The touchscreen shows **Print interrupted** with the file and last saved progress. The API and SSE report it. History gets one `interrupted` entry. Nothing resumes |
| Print service restart alone | Not recorded | Same as above | Same as power loss. The touchscreen and Web service keep running and pick the notice up from status |
| First start of a new image version | An update-success page exists | Nothing shown. The About screen shows the version | **Firmware updated** once, with the previous version, until dismissed |
| First installation or factory reset | Not recorded | Setup | Setup only. No update notice |

## Design

**Job record.** The print service already owns the job lifecycle, so it
owns the record ([`print_record_tracker.c`](../../printsvc/src/print_record_tracker.c)).
It watches the status it publishes and writes `deneb-print-active` next to
`deneb-print-history.json` on the accepted card. The record holds the job
id, file, source, start time, last save time, progress in tenths of a
percent, elapsed and estimated total time. It is written when a print
starts, then after each 5 % of progress, or after 5 minutes if progress
moved. A print that completes, stops or fails removes it. Manual heating
is not a print and writes nothing.

Writes use [`record_file.c`](../../common/print/record_file.c): create
`.<name>.tmp` exclusively without following links, write, `fsync`,
`rename`, then `fsync` the directory. In the installed image the writes
hold the same card lease and the same `flock` on the card as the history
writer. The format is `key=value` lines after a fixed first line and ends
with `end=1`. A file without that last line, without the first line, with
a NUL byte or over 1 KiB is rejected. A staging file is never read; it is
removed at recovery.

**Recovery.** When the service starts and the card is readable, an active
record becomes `deneb-print-interrupted`. The new file is written before
the old one is removed, so a crash between the two repeats the step. One
history entry with state `interrupted` is then appended through the
history writer. The notice is first rewritten with `history=saved`, and
only then appended. A crash or an unconfirmed append between the two can
lose the entry but never adds it twice. An append that published nothing
marks the notice pending again and is retried after 15 seconds, then
with doubling delays up to 16 minutes, because each attempt writes the
card twice. The delay grows only when an attempt was made, not while
the card is missing. If the card refuses to mark the notice pending
again, the service remembers the failure in memory and still retries.
An unreadable record is discarded with a log line and no notice. A new
print retires an old notice, because the owner has seen the plate. A
dismissed or retired notice keeps its file until the history entry is
saved. If power is lost again during the next print, an older notice
that the card still marks pending gets one more history attempt before
the new one replaces it.
The Web UI's Jobs list shows that entry as **Interrupted**, in the browser
language, with the warning style from the
[job history results](WEB_UPLOAD_PROGRESS_HISTORY_2026-12-15.md#job-history-results).

**Status and commands.** Until startup recovery reads the card, status
omits `printInterrupted`. It then reports `true` while a notice exists
and `false` when clear. `DISMISS_NOTICE` with payload `{}` forgets the
notice and changes nothing else. It is the
only command accepted while the controller firmware is unverified,
because it never reaches the controller. The Web API adds
`GET /api/v1/deneb/notices` and `POST /api/v1/deneb/notices/dismiss`
([WEB_UI.md](../WEB_UI.md#deneb-extensions)); SSE carries
`print_interrupted`.

**Update notice.** Once per start, the touchscreen reads the running
version from the image's `/etc/deneb/version`, the file
[`image/version.sh`](../../image/version.sh) names and the image build
checks against the programs. It compares that version with
`/etc/deneb/booted-version`
([`update_notice.c`](../../common/print/update_notice.c)). The Web API
reads the same file. Without a valid version file, as on a host build,
nothing is shown or recorded. A different version writes
`/etc/deneb/update-notice` first, then the new version. A missing or
unreadable `booted-version` means a first start: the version is recorded
and nothing is shown. In-place updates keep `booted-version` but not the
old image's `version`
([keep list](../../image/files/lib/upgrade/keep.d/deneb)); first
installation and factory reset wipe `booted-version`, so neither shows a
notice. A notice for another version is removed. **Dismiss** removes the
file.

**Screen.** [`screen_notice.c`](../../ui/src/screens/screen_notice.c)
opens from the main loop when a notice is pending, but not over setup,
factory reset, a running image install or a print conflict, which take
precedence. One check in `main.c` keeps the first three for both the
notice and the print conflict. It has no Back
button and one **Dismiss** button. The interrupted text tells the owner
to check the plate and nozzle and that the print will not resume.

Factory reset's print-history step now also removes both job records and
their staging files.

## Measurements

Host x86-64 Debug objects, text bytes: `record_file.c` 2,569,
`print_record.c` 5,281, `print_record_tracker.c` 3,313,
`update_notice.c` 1,862 and `screen_notice.c` 5,349. The tracker adds
568 bytes to the print service state. Test records were about 200
bytes. The field limits keep every record under the 1 KiB read limit.
A print writes the record at most about 21 times for progress, plus one
write every 5 minutes while progress moves more slowly. A target MIPS
size was not measured.

## Host results

- All 26 print service tests passed in Debug with `BUILD_HOST_STUB=ON`
  for both settings of `DENEB_IMAGE_STORAGE`. The
  [print record tests](../../printsvc/tests/test_print_record.c) check
  the status frames through the shared client parser as the card goes
  from unavailable to readable and the notice is dismissed. They also cover
  - the record lifecycle for completion, Stop and failure;
  - a simulated power loss, with the notice, one history entry and no
    duplicate on a second start;
  - a torn record, a corrupt record, a staging file that is ignored, and
    an unreadable notice;
  - a stale notice retired by a new print, and manual heating that writes
    nothing;
  - history refusing the entry: the notice keeps its file after a new
    print retires it, retries back off from 15 to 30 seconds, and the entry
    is added once when history accepts it;
  - the notice is marked saved before the append, and an unconfirmed
    append or a restart after the mark never appends again;
  - a failed append whose pending mark could not be written is retried
    from memory, but only for the same notice;
  - a second interruption first adds the older pending notice to
    history, then records the new one;
  - no retry delay growth while the card is missing;
  - dismissal over the command path. With the controller unverified, the
    service sends no controller line, queues no job or G-code, has no
    active heater or target and refuses G-code while accepting the
    dismissal. A malformed dismissal is refused.
  Under image storage the tests use the leased-card path.
- Nine mutations were caught: disabling stale-notice retirement,
  disabling the history save, dismissing before history has the entry,
  removing the retry backoff, appending before the mark, ignoring or
  always trusting the remembered failure, skipping the older notice, and
  growing the delay without an attempt.
- All 22 Web tests passed with `BUILD_HOST_STUB=ON`. The history test checks the notices
  route and refused dismissal bodies. With ZeroMQ, `deneb-ui-rpc-tests`,
  `deneb-web-rpc-tests` and the history tests passed. The RPC test checks
  that SSE shows and hides `print_interrupted`.
- All 34 touchscreen tests passed with `BACKEND_COMM_STUB=ON`. The
  [notice tests](../../ui/tests/test_notice.c) check first start, version
  changes, respawn, factory reset, invalid or stale records, ignored
  staging files and a crash between notice and version writes. They also
  check screen text and verify that Dismiss sends only `DISMISS_NOTICE {}`.
  A refusal keeps the notice visible. An accepted dismissal prevents it
  reopening while the next frame is pending.
  An explicit clear or removal of the update record closes the matching
  notice automatically. A disconnect, a reconnect before card recovery
  or an inaccessible settings directory leaves it open.

  The original run caught eleven mutations. The main-loop test checks that a notice
  opens once and a print conflict still comes first. The factory reset
  test checks that the records go and that similar owner files remain.
- The interactive image, RAM preview and status-only touchscreen builds
  compiled. The image update and image policy self-tests passed. The
  update self-test also checks that an in-place update leaves the old
  image's `/etc/deneb/version` behind.

## Limits

- Nothing ran on a printer. Power loss, the card after a real power cut,
  an in-place update and the screens on the panel are **PLANNED**.
- The saved progress can trail the real progress by up to 5 % or
  5 minutes. A power cut during a write leaves the previous record.
- A record is written only while the accepted card is ready. A print
  that starts and ends while the card is unavailable leaves no record.
- A crash or an unconfirmed append right after the notice is marked
  saved leaves the print without a history entry. It is never added
  twice.
- The card cannot always carry a refused append. If the append publishes
  nothing and the card also refuses to mark the notice pending again,
  only memory knows. A restart before the retry succeeds loses that
  entry, and a later interruption replaces the notice without another
  attempt. This needs two refused card writes in a row.
- While history refuses the entry, a dismissed notice keeps its file and
  shows again after the next restart. If history still refuses it when
  power is lost during a later print, the newer notice replaces it and
  the older print has no history entry.
- The notice's `last_saved_at` and the history entry's `finished_at` are
  the last save of the job record. The record is saved only when progress
  moves, so after a pause or a stalled progress reading this can be much
  older than the interruption.
- Record saves run in the print service loop that streams G-code, and
  each save makes two fsync calls. The fsync latency on the installed card
  is not measured. Measure it before a supervised print on the image: a
  slow card could delay commands to the controller.
- The [Jobs page](../WEB_UI.md) now shows both notices. The host
  [HTTPS test](../../web/tests/check_notices.cjs) exercises the browser
  scripts with the Web API and a stub print service.
- The RAM monitor and RAM preview do not track jobs or show notices.
- Resume after power loss is not built. It is an
  [open owner decision](../PLATFORM_MODERNIZATION_ROADMAP.md#open-owner-decisions).
