# USB media on the installed image, 2026-12-14

**SOURCE + HOST**. No printer, image build or USB drive was used.

## One owner

The touchscreen service, `deneb-ui`, mounts every USB drive on the
installed image, as it already does in the RAM preview. Nothing else
mounts one.

- The touchscreen is the only part of the image that asks for USB
  media: **Print from USB**, **Update Firmware → Scan USB** and **Save
  summary to USB**. Mounting only for those requests leaves a stick
  unmounted the rest of the time.
- The [mount helper](../../ui/src/usb_media.c) is already in the preview
  and passed a [target review](USB_REVIEW_2026-12-14.md). Its host tests
  run in `deneb-usb-tests`.
- A system automounter, such as OpenWrt `block-mount` with hotplug or a
  new daemon, would add a package or process. It would keep each drive
  mounted, often writable, and would still need its own rules for
  filesystem type, mount flags, drive replacement and unplug. That is
  larger and gives weaker guarantees.
- The print service mounts nothing. It opens a job by the path it is
  sent.

## Mounts

Every mount uses only `/dev/sda1` and only when sysfs places it under a
USB bus. The Linux disk sequence must match before and after mounting.
The filesystem is VFAT with `utf8` and `umask=077`. A mount is refused when
the partition or `/mnt/sda1` is already mounted. Each mount runs in a
short child process that the touchscreen stops after 4 seconds.

| Operation | Mount | Flags | Lifetime |
| --- | --- | --- | --- |
| Scan USB for updates | Private, never named | `ro,nosuid,nodev,noexec` | One scan child |
| Save summary to USB | Private, never named | `rw,nosuid,nodev,noexec` | One export child |
| Print from USB | Named at `/mnt/sda1` | `ro,nosuid,nodev,noexec` | From a fresh listing until the screen closes |

**Export.** The child checks the summary text, mounts the drive, creates
`deneb-diagnostics.json` with exclusive creation and flushes the file and
the directory. It flushes the volume, checks the disk again and closes its
last reference to the mount. Only then does it send the result. The
screen shows success only after the child has exited with that result.
A mount failure, including a drive that is not FAT, reports **Insert a
writable USB drive first**. The RAM preview does not contain this code.
While a print still reads the same drive, Linux should refuse to mount
its volume writable, so the export reports the same message. That case
is untested.

**Print.** The print service
[opens the job once](../../printsvc/src/job_check.c) when it accepts it.
It takes a read lease, or copies a job of up to 2 MiB into sealed memory.
It then [streams the whole print](../../printsvc/src/job_streamer.c) from
that descriptor. It neither copies the job to the card nor reopens the
path. The listing, review and start therefore need the name, but the
running print does not. Each fresh listing replaces the mount with one of
the drive present now. Closing the screen detaches it, and so does a
touchscreen restart. Linux keeps the volume mounted for the print's open
descriptor after the name is detached. The touchscreen never waits for
the drive to detach the name.

If the screen is closed after **Start** but before the service has opened
the file, the service reports that it failed to open the job file. That
check comes before any heating or motion.

**Unplug during a print.** Reads from the open descriptor fail. The
streamer stops with `job stream read failed` and a storage fault. The
fault shutdown retires queued motion and sends `M401`, `M104 S0` and
`M140 S0`. A stick that stops answering without disconnecting is not
covered: the service reads in its control loop.

## Host checks

The [USB tests](../../ui/tests/test_usb_media.c) now also check:

- export flags with no `ro`, and print flags with `ro`, both always
  `nosuid,nodev,noexec`;
- a saved export: one volume flush while the volume is still mounted,
  then no descriptor left for the volume and no open descriptor added;
- an existing file and a drive replaced during the flush. Both fail and
  release the mount;
- a drive replaced while mounting, a drive that is not FAT, an absent
  drive and an already mounted partition. Each reports no drive, creates
  no file and leaves no mount;
- summaries that are empty, unterminated, too long or carry other
  characters, which are refused before mounting;
- the touchscreen side of the export, through a real child process: saved,
  existing and refused results;
- the print mount at `/mnt/sda1`, read-only, with no descriptor kept, and
  no mount when the move fails or the drive is replaced, not FAT, absent
  or busy;
- detaching with `MNT_DETACH` and `UMOUNT_NOFOLLOW` before every new
  print mount.

Eight mutations each removed one guarantee: the volume flush, its disk
check, the export close, the print close, the directory close, the read-only
option, the read-only mount flag and `noexec`. The tests failed for all eight.

A new [print service test](../../printsvc/tests/test_printsvc.c) replaces
the open job with an unreadable descriptor after preparation. The
streamer sends nothing more and reports a storage fault. The existing
fault test covers the shutdown commands.

The [presentation test](../../ui/tests/test_screen_presentation.c) builds
the screen as the installed image does. The button is enabled, and a tap
reports the host stub's missing drive. It also holds a Print screen
publish open, closes the screen and then lets the mount land. The screen
raises the publish cancel, the scan worker drops the name, and nothing
publishes again. Removing the closed flag from `print_destroy` fails it.
The [image policy check](../../image/check-image-policy.sh) requires the
export, the print mount child and an empty, real `/mnt/sda1` in the
installed filesystem. It rejects either of them in the RAM preview.

## Not covered

- No image was built and no printer, kernel or drive was used. The
  writable FAT mount, the named mount and the unplug path are untested on
  the target.
- `wifi.txt`, `eth.txt` and material profile imports still look for a
  drive that is already mounted. On the installed image only the Print
  screen names one.
