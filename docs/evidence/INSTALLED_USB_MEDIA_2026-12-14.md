# USB media on the installed image, 2026-12-14

**SOURCE + HOST**. No printer, image build or USB drive was used.

## One owner

The touchscreen service, `deneb-ui`, mounts every USB drive on the
installed image, as it already does in the RAM preview. Nothing else
mounts one.

- The touchscreen is the only part of the image that asks for USB
  media: **Print from USB**, **Update Firmware → Scan USB**, **Save
  summary to USB**, **Import Wi-Fi Config**, **Import Ethernet Config**
  and **Set Material → Import Material**. Mounting only for those requests leaves a stick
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

Every mount uses only the first partition of a disk from `/dev/sda` to
`/dev/sdp`, and only when sysfs places it under a USB bus. (Added on
2026-12-25; it was only `/dev/sda1` before. A drive keeps its letter while its
volume is still in use. So when it was pulled out with **Print from USB** open
and plugged in again, it came back as `/dev/sdb` and was not found.)
The Linux disk sequence must match before and after mounting.
The filesystem is VFAT with `utf8` and `umask=077`. A mount is refused when
a partition of any such disk or `/mnt/sda1` is already mounted. Each mount runs in a
short child process that the touchscreen stops after 4 seconds.

| Operation | Mount | Flags | Lifetime |
| --- | --- | --- | --- |
| Scan USB for updates | Private, never named | `ro,nosuid,nodev,noexec` | One scan child |
| Save summary to USB | Private, never named | `rw,nosuid,nodev,noexec` | One export child |
| Print from USB | Named at `/mnt/sda1` | `ro,nosuid,nodev,noexec` | From a fresh listing until the screen closes |
| Import `wifi.txt` or `eth.txt` | Private, never named | `ro,nosuid,nodev,noexec` | One read child |
| Import material profiles | Private, never named | `ro,nosuid,nodev,noexec` | One read child |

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

**Unplug during a print.** This is no longer the behavior: a failed read now
ends the job as Stop does, see [the policy](../FAULT_POLICY.md#a-job-file-that-is-gone).
Before, reads from the open descriptor failed, and the
streamer stopped with `job stream read failed` and a storage fault. The
fault shutdown retired queued motion and sent `M401`, `M104 S0` and
`M140 S0`. The printer then stayed in the error state until a restart. A stick
that stops answering without disconnecting is not covered: the service reads
in its control loop.

## USB consumers

Every place in the source that reads a USB drive, and what the installed
image did before this change:

| Consumer | How it found the drive | Installed image before | Now |
| --- | --- | --- | --- |
| Print from USB | Its own named mount | Routed | Unchanged |
| Update Firmware → Scan USB | Its own private mount | Routed | Unchanged |
| Save summary to USB | Its own private writable mount | Routed | Unchanged |
| Import Wi-Fi Config (`wifi.txt`) | Looked at `/mnt/sda1`, `/mnt/usb` and `/media/usb`, and followed links | Nothing mounted there, so it reported no file | Private read-only mount |
| Import Ethernet Config (`eth.txt`) | Same as `wifi.txt` | Same | Private read-only mount |
| Set Material → Import Material | Read `/mnt/sda1` on the touchscreen thread | Imported nothing, without saying why | Private read-only mount |
| Legacy update screen (`screen_update.c`) | Looked at the three paths | Not in the image build | Unchanged |
| `deneb_diagnostics_export_usb` | Looked at mounted drives | Compiled out of the screen when `DENEB_USB_MEDIA` is set | Unchanged |
| Web API, print service, Digital Factory | Mount nothing. The print service opens the path it is sent | — | Unchanged |

There is no settings or log export to USB besides the summary. The
top-level **Import Material** shortcut is gone from the source. The import
is only under **Set Material**.

## Imports

`deneb-ui --usb-read wifi.txt`, `--usb-read eth.txt` and
`--usb-materials` run in the same short child as the scan. The child
mounts the drive read-only, opens the root and checks that the root is
the drive it mounted. It reads, checks the drive again, closes the root
and its last reference to the mount, and only then sends one reply. The
parent reads it after the child has exited, so no import holds a mount
once its result is shown. The touchscreen keeps its 4 second limit for
every child.

**Network files.** The name must be a plain name in the root. The child
looks at it without following a link. Only a regular file is opened, with
`O_NOFOLLOW|O_NONBLOCK`. The open file must be the same file on the same
mount, with the same size, and at most 4096 bytes. One more read must
return end of file. A link, a FIFO, a socket, a folder or a file that
changed between the check and the open is refused. The reply is
4104 bytes. Bytes from a refused read are cleared before the reply, and
the touchscreen clears the text and the parsed settings after use.

The [parsers](../../ui/src/wifi_setup.c) take the whole text and its
length. A line is at most 255 bytes, a longer one refuses the file. A NUL
or control byte other than tab refuses it. Each setting may appear only
once, including through an alias. An SSID is 1 to 32 bytes. A WPA2
passphrase is 8 to 63 printable ASCII characters or 64 hexadecimal digits;
WPA3 needs one; WEP takes 5 or 13 characters or 10 or 26 hexadecimal
digits; an open network refuses a password. The country is two letters.
The address, netmask and gateway must be IPv4. A DNS list takes IPv4 or
IPv6 addresses, an NTP list also takes host names, and a host name is at
most 63 letters, digits, dots and hyphens. A refused file changes
nothing. The import still sets only the Wi-Fi station and the wired
client. It enables no access point and no DHCP server.

**Material profiles.** The child walks the drive to the earlier importer's
depth, four levels below the root, and keeps at most 256 profiles. It
skips hidden names and never follows a link. It also stops after 4096
directory entries, which the earlier importer did not, so a crowded
drive ends as an incomplete import rather than outlasting the 4 second
limit. Each folder must be the same folder on the same mount when
opened. Each profile goes through the catalog's own parser, with its
128 KiB limit and its GUID and label checks. The child returns the
parsed records, never file contents. The reply is at most
12 + 256 × 188 = 48,140 bytes in one packet. The touchscreen saves the
records on its own thread under an SD card lease, as before. The catalog
checks every record again before writing. Closing the screen during the
read drops the reply.

**Print from USB open.** The Print screen names `/mnt/sda1`, and the
mount helper refuses another mount of the same partition. An import while
the Print screen is open, such as Print → Material → Set Material →
Import, reports **Close Print from USB, then try again.** It never reads
the named mount. Keeping one mount per partition is simpler than sharing
the Print screen's mount, and shows the user what to do.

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

The import checks, also in `deneb-usb-tests`:

- each network file read whole, a read-only mount, no mount left and no
  descriptor added;
- the four mount failures from the export checks, each with no mount;
- a drive replaced after the read: refused, and the read bytes cleared;
- files of exactly 4096 bytes and of 4097 bytes;
- a link out of the drive, a link inside it, a FIFO, a socket and a folder;
- a name replaced after its check, by a link to the same file or by a
  copy of the same size;
- a file that the mount check places on another mount;
- an absent file, and names with a slash, a leading dot, `..` or 64 bytes,
  which mount nothing;
- profiles: labels, a GUID that differs only in case, depth 4 read and
  depth 5 ignored, hidden files, bad and late GUIDs, links to a file and a
  folder and a FIFO, 257 profiles, and 4096 entries;
- the touchscreen side through real children, with nothing left running.
  The records it receives are saved, read back, and tampered records are
  refused.

The [network test](../../ui/tests/test_network_locale.c) checks the
parsers' bounds and errors, that the example files in `ui/` parse,
that every read error shows its own message, and that no import sets an
access point or DHCP option. It runs in three builds: the source default,
the image default, and the installed image with the USB owner. The new
[Set Material test](../../ui/tests/test_set_material_import.c) builds the
installed screen. It checks the messages for each failure, a card that
cannot be leased, saved records, refused records, a save that cannot be
confirmed, a second tap, and closing the screen before and after the read.

Twenty-four mutations each removed one import guarantee. All failed the
tests: the regular-file check, `O_NOFOLLOW` on files and folders, the
open-file identity check, the mount check on files and folders, the drive
check after a network or profile read, slashes in names, the size limit,
the end-of-file read, the folder depth, the entry budget, the profile
limit, the mount close, the line length, the SSID length, and in the
screen: the abandon and second-tap guards, the busy message, the lease
failure, refused profiles, an unconfirmed save, and dropping a reply on
close.

The [image policy check](../../image/check-image-policy.sh) requires both
import children in the installed `deneb-ui` and refuses `/mnt/usb` or
`/media/usb` in it. It refuses both children in the RAM preview, where the
import rows are locked or hidden.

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
- The imports are untested on the target. A drive with many large
  profiles may take longer than the 4 second child limit. The import then
  reports that the read failed and saves nothing.
