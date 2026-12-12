# microSD checks and maintenance exclusion

2026-12-11 · Step 5, storage admission · **SOURCE + HOST**. No printer,
physical card, firmware write or controller connection was used. These
results cover existing, already mounted storage only.

On the [2026-12-12 RAM boot](OPENWRT_25.12.6_MONITOR_2026-12-12.md),
the monitor reported two partitions and no writable volume. The check
below covers inventory only. No card was mounted or enrolled.

## What runs

The OpenWrt packages enable `DENEB_IMAGE_STORAGE`. Existing builds on the
installed firmware keep their prior behavior. The RAM image remains a
status monitor, with the interactive print screen and job commands
disabled. It does not enroll a card on startup.

On the RAM boot, run `deneb-storage-status` without options. For an
otherwise eligible, partitioned card, expect `storage=no-writable-volume`,
a positive partition count, `data_partition=0` and exit status 1. The
image does not mount a data partition at `/home/3D`. This result can
confirm enumeration only. Writable storage and card acceptance remain
**BLOCKED**. Record any different result separately.

- `deneb-storage-status` reads the Linux `mmcblk0` inventory and reports
  a state, partition count and data partition number by default. Its exit status
  is zero only for an accepted, writable card. It never writes a receipt.
  `--check-empty` permits a full read on an unpartitioned candidate. Only a
  block device matching sysfs, of the reported size, containing exclusively
  zero bytes can return `empty`. A worker handles even the device open and
  close. The parent polls a Linux process descriptor for up to ten minutes,
  requests termination on timeout and allows 100 ms to reap the worker.
  Uninterruptible kernel I/O can outlive the parent. A timeout, read error
  or size mismatch gives no permission to initialize the card.
- For a verified empty card up to 4,294,967,295 sectors, the diagnostic
  previews a layout in 512-byte sectors. It reserves 1 MiB for alignment
  and the partition table, assigns 1 GiB for logs and uses all remaining
  sectors for data. This preview still exits with storage unavailable.
  Nothing in the RAM image partitions, formats or mounts the card.
- The [inventory](../../common/print/sd_card.c) requires type SD, a valid
  kernel card ID and at least 7,812,500 sectors of 512 bytes (4 GB decimal).
  It follows the sysfs class links and checks each partition against
  the corresponding child directory of the disk by device and inode.
  It checks partition numbers, device numbers and read-only flags. The
  directory at `/home/3D` and the upload spool, if present, must be writable
  on the same partition of that card with free blocks. A directory left on
  the internal overlay cannot qualify.
- An interactive startup, opening the print browser, a job or an upload can
  accept the first usable card without a prompt, as required by
  [Phase 3 item 3](../PLATFORM_MODERNIZATION_ROADMAP.md). Completing
  setup without storage allows status viewing. Jobs and uploads still
  require accepted storage. A private settings file at
  `/etc/deneb/card.cid` records the normalized kernel ID. Publication
  rechecks the card and uses a flushed temporary file and a hard link
  that cannot replace another receipt. The operation checks the published
  value and mount again. Unknown, corrupt and changed identities block
  admission. Receipts with any group or other permissions are rejected.
  The printer never displays or logs the ID here.
- In interactive builds, setup and the print browser offer **Use as is**
  for an already mounted writable replacement. The one-use choice binds
  the recorded and proposed identities. Acceptance takes the exclusive
  maintenance lock and pins the volume. It rechecks the pair and volume
  before replacing the private receipt by rename, then checks the result.
  A stale choice or a busy lock requires another explicit choice.
- The [print browser](../../ui/src/screens/screen_print.c) gives installation,
  size, volume or replacement guidance. The service checks job admission
  independently, including USB jobs. The API returns HTTP 503 before
  receiving a multipart upload without storage and checks again before
  preparation and publication. Each admitted job and upload keeps the
  volume open against ordinary unmount and holds a shared lock until
  cleanup. Uploads create the spool relative to the leased volume and
  pin its directory. Staging, publication and cleanup use the open spool,
  with volume and spool identity checks before and after rename. The upload
  worker reads metadata from the private staged file and passes it to
  registration. The queue records the published name and path. Exclusive
  maintenance checks use the same
  lock. The image omits the legacy reset and archive executors.

## Host checks

The 2026-12-12 upload fixture rejects metadata reads outside the private
staging directory. A simulated read failure returned HTTP 503 and left no
job or temporary file. A subsequent upload retained its published name,
path and 0.8 mm nozzle requirement and waited for confirmation. A readable
job without metadata remains valid. These checks ran on the host only.

The print-service storage fixture used a directory as the job path so
Linux could open it but the metadata read would fail. Before the fix,
the service accepted it. With the fix the service reported a storage
error, stayed idle, closed the stream and released the volume and lock
before preparation or a heater wait began. The same service then accepted
a readable file without metadata. This host test covers admission only.

The integrated host print-service suite passed 15 tests.
Its storage fixture builds the guarded job path even in the normal host
configuration. With storage enabled, the UI suite passed 14 tests and
the Web suite passed 10. The OpenWrt 25.12.6 MIPS musl toolchain linked
the status-only service and UI, the API and the inventory tool with the
package build options. No binary ran on the printer.

| Fixture | Covered behavior |
| --- | --- |
| [SD and job](../../printsvc/tests/test_sd_card.c) | Synthetic sysfs class links, mismatched partition links, stalled reads, layout arithmetic, stale or repeated replacement choices, receipt permissions, missing media, malformed identity and size, exact minimum, unmounted and read-only media, second partition, wrong device, spool symlink, short and nonzero reads, first acceptance, card swap during publication, competing writer, repeated use, replacement, invalid receipt, job rejection, fault cleanup and maintenance exclusion |
| [Upload](../../web/tests/test_storage_upload.c) | Local socket pair, no card, partial receive, disconnect cleanup and directory swaps before and during commit with sentinel and cleanup checks |
| [Prompt](../../ui/tests/test_storage_prompt.c) | English fallback for every blocked state, minimum and recommended sizes, replacement message and no prompt when ready |

## Remaining gates

- Prove the image kernel enumerates the physical card and its ID. Check
  actual capacity near the 4 GB threshold, the first writable partition,
  cold boot and power loss. The fixture models device numbers and never
  mounts a filesystem.
- Supply the mount manager, first-writable-partition selection, print and
  log directories, and checks for the remaining settings, history and
  material writers. Prove no writes fall back to internal flash, including
  during media removal or forced unmount.
- Exercise receipt retention in the real settings backup and restore path.
  Confirm reset preserves unrelated card content. A card ID detects a
  replacement in ordinary use and does not authenticate the card.
- Test **Use as is** with a real mounted replacement. Automatic blank-card
  setup and confirmed touchscreen and Web reformat remain blocked. Test these on disposable media only with
  authorization, including preservation of content before confirmation,
  exclusion during jobs and uploads, a 1 GiB log partition, and use of
  the remaining space for print data. Verify prompts on the actual panel.
