# Touchscreen install from USB, disabled in every image

**SOURCE + HOST · 2026-12-14 · Step 4.** The touchscreen now offers
**Install** after the USB update scan. It copies the chosen file into
private RAM storage, checks that copy and asks for confirmation. The write
itself, a call to `sysupgrade` with the checked copy, is compiled only with
`DENEB_IMAGE_INSTALL`. No image defines it, and the image policy check
fails any image with the executor in any file. No printer ran this
code. Nothing was installed or written. The RAM figures below come from
earlier RAM-preview records; the install flow itself was not measured on
the printer.

## Flow

1. **Maintenance → Update Firmware → Scan USB** lists up to three
   installable root files: Deneb images with a valid signature and
   recorded UltiMaker firmware. **Install** opens the installer with those
   files. The RAM preview never shows it and never compiles the installer.
2. Choosing a file is refused during a print, an upload or a pending Stop,
   while another maintenance task holds the lock, and whenever the
   printer's own manual actions are refused: no controller connection, an
   error, a pause or a busy controller.
3. The parent creates `/tmp/deneb-install/image` in a `0700` directory
   owned by the UI, removing any leftover file first. A short-lived child
   mounts the stick read-only, requires the drive the scan saw, opens the
   file by name without following links and copies it into that private
   file, which it checks by device and inode. The child has 60 seconds and
   is stopped after that, or when the user leaves the screen.
4. Only the copy is checked: signature first with `usign` and the trusted
   key, then the layout and printer profile, then the version. The
   installed version is the one the image reports in `/etc/deneb/version`,
   read with the rules of [`image/version.sh`](../../image/version.sh).
   The USB file is never read again.
5. The screen names what will be installed. A Deneb update names its
   version, says that settings, passwords and card files are kept and that
   the controller firmware stays. UltiMaker firmware shows a red warning
   that Deneb and all its settings and passwords will be erased, and the
   button reads **Install UltiMaker**. Nothing starts without the confirm
   button. **Cancel** discards the copy.
6. On confirm, the flow checks the busy state again, takes the exclusive
   maintenance lock, checks the busy state a third time and checks that the
   copy is the same file, read-only and unchanged since its check. Only
   then does it show **Updating**, a screen with no way back. The executor
   runs on that screen's next tick, once the text has been drawn, because
   it blocks until `sysupgrade` returns.
7. The executor checks the lock and the copy once more and runs
   `sysupgrade /tmp/deneb-install/image` for an update, which keeps the
   settings in OpenWrt's settings lists and `/lib/upgrade/keep.d/deneb`,
   or `sysupgrade -n -F /tmp/deneb-install/image` for UltiMaker firmware,
   which keeps nothing and has no OpenWrt metadata to check. If
   `sysupgrade` cannot start, nothing was stopped: the screen returns to
   the installer, releases the lock and discards the copy. If it ran and
   failed, the screen says so and stays: the lock is kept, so only a
   restart leaves it.

The copy is truncated to the signed payload before the final checks:
`sysupgrade` takes the raw image, and the bytes kept are exactly the bytes
the signature covers. While **Updating** shows, the print-conflict prompt
and the factory reset button sampler do not run.

## Decisions

| Case | Result | Reason |
| --- | --- | --- |
| Newer Deneb image, same controller version | Offered | The version rule |
| Same or older Deneb image | Refused | No owner decision on reinstall or downgrade. Recorded in the roadmap's open decisions |
| Installed build is a test build (`0.0.0-test+COMMIT` in `/etc/deneb/version`), or the file is missing or malformed | Refused | Only a release can be ordered. A release build's file holds its `DENEB_RELEASE_VERSION`, the version it signs ([version identity](VERSION_IDENTITY_2026-12-14.md)) |
| A Deneb test image (signed as `0.0.0`) on a release build | Refused | `0.0.0` is older than every release |
| Different controller version | Refused | The format pins controller 2022.4.4, and the image cannot program the controller yet |
| UltiMaker `omega2.bin` (uImage) | Offered with the red warning | Return to stock, after an exact SHA-256 match |
| UltiMaker download archive | Refused, use the `omega2.bin` inside | The archive is never unpacked on the printer |
| Raw OpenWrt, old `.deneb` package, other printer or layout | Refused | As in the scan |
| Invalid signature, or a check that cannot run | Refused | As in the scan |

## RAM

The copy needs the file in RAM and room left over, because `/tmp` is a
RAM disk and the copy must stay there until `sysupgrade` takes it.

| Figure | Bytes | Source |
| --- | ---: | --- |
| RAM preview, MemTotal | 126,357,504 (123,396 KiB) | [diagnostics record](OPENWRT_25.12.6_DIAGNOSTICS_2026-12-12.md) |
| RAM preview, MemAvailable | 74,661,888 (72,912 KiB) | same record |
| Signed Deneb update | 6,554,171 | [installed layout](INSTALLED_LAYOUT_2026-12-14.md) |
| UltiMaker `omega2.bin` | 21,233,843 | the recorded stock file |
| Largest file accepted, the firmware partition | 32,702,464 | `FIRMWARE_LIMIT` |
| Reserve left after the copy | 16,777,216 | chosen here |

The check needs `MemAvailable` of at least the file size plus 16 MiB, and
free space on the RAM disk for the file. An unreadable `/proc/meminfo`
refuses. The preview runs its root filesystem from RAM, so an installed
image has more room than the figures above. With the preview's figure,
the largest file still leaves about 25 MB over the reserve, and the stock
file about 37 MB.

The reserve covers what `sysupgrade` needs after the copy: it writes the
settings archive into `/tmp`, then moves to a RAM root with BusyBox and its
libraries before stage 2 stops the services. Those take a few MB. The rest
is margin for the services that run until stage 2. The reserve is an
estimate, not a printer measurement.

## Size

Host build, x86-64, GCC, `MinSizeRel`, the installed-image configuration
(`DENEB_IMAGE_BOOT`, `DENEB_IMAGE_STORAGE`, `DENEB_IMAGE_ADMIN`, stub
backend), against the base branch at `85ca373`:

| | text | data | bss |
| --- | ---: | ---: | ---: |
| Base | 673,714 | 13,968 | 220,608 |
| With the install flow | 684,492 | 14,996 | 221,440 |
| Added | 10,778 | 1,028 | 832 |

The MIPS size was not measured: no OpenWrt SDK was available.

## Host tests

`deneb-image-install-tests` builds the installer with
`DENEB_IMAGE_INSTALL` and a stub `sysupgrade` that records its
arguments. `deneb-image-install-disabled-tests` builds it as the images
do. Both run under `ctest` with the rest of the UI tests.

- Versions: newer, same, older, invalid, a commit name, a test build name
  and `0.0.0`. The C rules for a release, a test build and the version
  file.
- The installed version through the screen: from a version file holding a
  release, a newer release is offered and the same one is refused. Two
  test build names, `0.0.0`, a file without its newline or with two, a
  `v` prefix, an empty file and no file each give "no version".
  `tools/image-version-selftest.sh` reads 180 version files with both the
  installer's C reader and `image/version.sh` and requires the same
  answer.
- Copy: a read error halfway, a cancel, too little RAM, no
  `MemAvailable`, a full RAM disk, a directory, a file larger than the
  firmware partition, a shared private directory. Each failure leaves an
  empty copy.
- Verdicts on the copy: valid update (truncated to its payload, made
  read-only), bad signature, wrong board, raw OpenWrt, old package,
  UltiMaker firmware and archive, same and older version, other
  controller version, test build, a check that cannot run, and a
  copy changed after its check.
- A swap after the copy: the stick gets another file after the copy, and
  the copy is still what is checked and installed, in both directions.
- Refusals: printing, a pending Stop and no controller connection when
  choosing and when confirming, an upload lease when choosing and after
  the check, a held lock, a changed copy, the executor without the lock,
  and cancel. No call to `sysupgrade` on any of them.
- A Deneb update: no call until the updating state has had a tick, then
  one call, `sysupgrade install/image`, and the file it gets holds
  exactly the signed payload. A failing `sysupgrade` shows the failure
  and keeps the lock. A `sysupgrade` that cannot start returns to the
  installer, releases the lock and discards the copy.
- UltiMaker firmware: the red warning, no call on cancel, and one call,
  `sysupgrade -n -F install/image`, on confirm.
- Through the screen: raw OpenWrt, bad signature, wrong board, same
  version, no RAM, a file larger than the firmware partition and a
  vanished file are refused with no call. Every verdict the copy gives
  keeps its own message, from the media child too.
- Disabled build: no executor, the notice "Installation is disabled until
  recovery is proven." and a disabled confirm button. The **HOST** fixture
  runs the installed scan and copy children with a simulated mount. A
  stand-in for `usign` compares the signed bytes of a 6 MiB synthetic
  update at scan and again on the private copy. A changed version under
  the same filename fails verification. A changed disk, file on another
  mount or replaced private file stops the copy before verification, and
  the replacement stays untouched. This does not measure printer timing.

`image/check-image-policy-selftest.sh` appends the executor's marker or
`/sbin/sysupgrade` to `deneb-ui`, `deneb-api` and `deneb-printsvc`,
puts the marker in a library under another name, and appends `image_install.c` compiled with and without
`DENEB_IMAGE_INSTALL`. Only the build without it passes.

## Limits

- The executor checks that the copy is unchanged by its inode, size, mode
  and modification time. A change within the same timestamp tick would
  not show. The copy sits in a `0700` directory owned by the UI, so only
  root could make that change.
- Three choices at most. The scan counts more, and the installer lists the
  first three.
- The 60-second copy limit is not measured. A slow stick reports a failed
  copy.
- Only a release build can offer a Deneb update. A test build, which
  every build without `DENEB_RELEASE_VERSION` is, refuses every Deneb file
  as "no version". A release build also needs the release key, which does
  not exist yet.

## Open

- **TARGET:** recovery after a failed install (step 2) and the install
  itself (step 4) on the printer. Enabling `DENEB_IMAGE_INSTALL` waits for
  both; see the roadmap's open decisions.
- Measure the copy and check times and free RAM on the installed image.
- Programming a newer controller version from an image.
