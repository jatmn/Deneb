# Diagnostics summary on USB

2026-12-12 · Step 6 · **SOURCE + HOST**. This test used a synthetic
printer status and temporary directories. There was no printer or USB
connection.

## What leaves the printer

The [shared formatter](../../common/print/diagnostics_export.c) produces
one JSON object in a 384-byte buffer. Schema 1 reports connection state.
When disconnected it omits all cached readings. When connected it adds
printing, pause, fault and Air Manager flags, nozzle, bed and build-volume
temperatures in tenths of a degree Celsius, and the sent, acknowledged,
resent and rejected command counters. Missing sensors, non-finite readings
and values outside the accepted range produce JSON `null`.

No free text is accepted into the output. The formatter leaves out job
names and IDs, firmware and machine strings, error details and controller
replies. It reads no logs, settings, process arguments or network data.
The result is a snapshot. It cannot reconstruct an earlier incident.

## Writing the file

The [touchscreen](../../ui/src/screens/screen_diagnostics.c) captures the
current status at the tap and allows one export worker at a time. The
worker checks `/mnt/sda1`, `/mnt/usb` and `/media/usb` in order. A candidate
must be on a different device from its parent, have a USB disk ancestor
in sysfs and permit writes. Both directory components are opened without
following symlinks. The worker keeps the directory open and creates only
`deneb-diagnostics.json` relative to it, with exclusive creation.

The screen reports success after the write, file flush and close,
directory flush, and file and mount identity checks. An existing name
blocks a second export. Move the file before trying again. A failed write
can leave a partial file. The worker never deletes a name that another
writer could have replaced.

## Checks

The Debug [print service tests](../../printsvc/tests/test_printsvc.c)
passed. The export fixture compared the complete JSON against an expected
object with private text populated in the input. It covered a short buffer,
disconnection, absent and invalid readings, an existing symlink, repeat
export and a replacement directory at the original path. Only the pinned
directory received the file. The host UI diagnostics source compiled and
both locale test suites passed.

**TARGET pending.** Verify the actual USB mount and sysfs paths, successful
export, duplicate handling, a full or read-only drive, unplug during
export and continued UI responsiveness on the interactive image. Inspect
the output privately. The RAM monitor has no interactive export screen.

## Installed image

2026-12-14 · **SOURCE + HOST**. No printer, image build or USB drive was
used.

The installed profile builds `deneb-ui` with the export enabled. Only
the RAM preview disables the button. `deneb-api` serves the same summary
at `GET /api/v1/deneb/admin/diagnostics` after setup, over HTTPS, to a
paired session. The Web settings card offers **Download redacted
diagnostics**. The installed lighttpd configuration sends `/api/` to the
API over HTTPS only. Both packages start at boot.

The [image policy check](../../image/check-image-policy.sh) now fails an
installed filesystem when `deneb-ui` lacks the formatter or the USB
worker, `deneb-api` lacks the formatter or the route, or the Web assets
lack the download. The selftest removes each piece in turn. Optimized
host builds of both programs kept every string the check looks for.

A new print service test fills every text field with an address, MAC,
network name, serial, password, token or number shape. No such value
reached the summary in either connection state. It contained only key
names, digits, signs and JSON punctuation. The largest possible summary
is 219 bytes with its newline and fits the 384-byte buffer.

**Gap.** The touchscreen writes only to a drive already mounted at
`/mnt/sda1`, `/mnt/usb` or `/media/usb`. The installed image has no
automatic mount, and its touchscreen does not mount USB itself. Until
installed USB media handling exists, the export should report that no
writable drive is present. The Web download does not use USB.
