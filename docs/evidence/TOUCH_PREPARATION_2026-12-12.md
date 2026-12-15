# Material selection and local print preparation

2026-12-12 · Step 7 · **SOURCE + HOST**. The printer remained off.

## Material identity and selection

At this revision the touchscreen, Web API and Digital Factory fallback used
`deneb.system.material_guid` and `deneb.system.nozzle_size`. The image did
not import legacy `ultimaker.option` values. The [installation policy](../PLATFORM_MODERNIZATION_ROADMAP.md)
requires a full wipe from either stock firmware or old Deneb.
The [Digital Factory fixture](../../dfsvc/tests/test_response.c)
passed with conflicting fake UCI values with and without image storage.
Built-ins won collisions. For case-insensitive matches between imports,
the highest version won, then the first GUID spelling in byte order.
Tests passed with signed and unsigned `char`, including ties and invalid
label bytes.

**BLOCKED** for live material confirmation. After restarting an installed
image, verify that the chosen profile persists and matches the touchscreen,
Cura and paired Digital Factory status.

The [browser](../../ui/src/material_browser.h) groups built-in choices
and imported profiles by brand, material type and color. The catalog
retains supported printable ASCII labels up to 39 bytes each alongside
the GUID and version. Older entries and incomplete labels still provide
the original GUID and version to Cura. At the time, browsing required
complete labels and a canonical GUID. The browser rechecked the selected
record before saving and reported a limit at 64 entries including built-ins
or 512 directory entries scanned.

**HOST follow-up, 2026-12-13.** The catalog response kept a 63-byte
identifier and skipped a 64-byte one. Saving a selection requires a
canonical 36-character GUID. The browser passes the assignment as one
argument to a fixed UCI executable. A temporary stand-in verified that a
failed set skips commit, a failed commit requests a revert of only the
material option, and a successful commit skips revert. Invalid and stale
selections made no calls. Persistence on the printer remains untested.

## Local review at this revision

For later full-file checks, see [job admission](JOB_ADMISSION_2026-12-14.md).
The [review screen](../../ui/src/screens/screen_print.c) compares loaded
settings with available G-code metadata. Missing values show as question
marks. A separate action starts the job or acknowledges a mismatch.
The [preview reader](../../ui/src/print_preview.h) checks for a regular
file, holds its descriptor and rechecks identity, timestamps, size and
profile data on confirmation. The touchscreen retains its descriptor
through the start request. The service checks the same
[review token](../../common/print/print_job_review.c) against its opened
stream and reads metadata through that descriptor. The token covers
identity and the first 128 KiB plus one byte. Later in-place changes
outside that window could escape detection on coarse-timestamp media.
An open descriptor does not freeze file contents during a print.
A UFP can display a 116 × 116 image through the existing
bounded thumbnail decoder. The local reader cannot stream an archive as
G-code, so this page offers preview only for UFP. It never extracts a
model to the card.

Debug tests passed with the host UI backend. The
[browser fixture](../../ui/tests/test_material_browser.c) covers grouping,
changed records, unusable labels, symlinks, compatibility output, Deneb
setting names and a G-code mismatch. It checks refusal after substitution
and exclusion of UFP from the start action. The locale and screen
presentation CTests also passed. The new fixture does not measure image
quality, actual storage or printing. Both the browser test and the
[service test](../../printsvc/tests/test_reviewed_job.c) reject a new
regular file under the same G-code path with identical bytes. The
service test also simulates unchanged timestamps across a same-size
edit and verifies an unchanged job can still be read from its original
descriptor after unlink. It sends nothing to a controller.

**BLOCKED** for the full comparison on an installed image. Verify
catalog persistence, card removal, long labels, thumbnail memory and
latency, mismatch decisions, and the exact file accepted by the service.
The RAM monitor has no print controls.

## Startup, faults and cloud status

The interactive [status screen](../../ui/src/screens/screen_status.c)
distinguishes waiting for the first report from losing a previously
observed status stream. If it saw an active print before the gap and
returns to idle, it shows an unknown outcome for ten seconds. That
observation belongs to the current screen and is lost on restart.
A cloud job badge requires an active job and a reported cloud job ID.
The Digital Factory page labels the last bridge report and shows
unavailable if the report disappears outside a bridge operation.

Tap the fault badge for the service's key, detail and category-specific
guidance. Long reports scroll above the fixed dismissal button. Closing
the report sends no command. The status screen blocks Pause and Resume
on a fault and keeps Stop subject to the existing service guard.

All 16 Debug CTests passed with the host UI backend, including the
[status](../../ui/tests/test_status_screen.c) and
[cloud](../../ui/tests/test_digital_factory_status.c) fixtures. These
used simulated reports and a temporary binding fixture. Real pairing,
readability and fault reports on the panel still need verification.
Power-loss recovery and an update-success screen remain **BLOCKED**
without persistent evidence from the print service and installer.
No retry, automatic resume or new cloud request was added.
