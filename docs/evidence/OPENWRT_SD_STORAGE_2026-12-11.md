# microSD checks and maintenance exclusion

2026-12-11 · Step 5, storage admission · **SOURCE + HOST**. No printer,
physical card, firmware write or controller connection was used. These
results cover existing, already mounted storage only.

## What runs

The OpenWrt packages enable `DENEB_IMAGE_STORAGE`. Existing builds on the
installed firmware keep their prior behavior. The RAM image remains a
status monitor, with the interactive print screen and job commands
disabled. It does not enroll a card on startup.

- `deneb-storage-status` reads the Linux `mmcblk0` inventory and reports
  only a state, partition count and data partition number. Its exit status
  is zero only for an accepted, writable card. It never writes a receipt.
  `--check-empty` permits a full read on an unpartitioned candidate. Only a
  block device matching sysfs, of the reported size, containing exclusively
  zero bytes can return `empty`. A read error, size mismatch or timeout
  between reads cannot count as empty. A card with an empty prefix and
  unknown data later on is kept. No state invokes a formatter.
- The [inventory](../../common/print/sd_card.c) requires type SD, a valid
  kernel card ID and at least 7,812,500 sectors of 512 bytes (4 GB decimal).
  It checks partition numbers, device numbers and read-only flags. The
  directory at `/home/3D` and the upload spool, if present, must be writable
  on the same partition of that card with free blocks. A directory left on
  the internal overlay cannot qualify.
- An interactive startup, opening the print browser, a job or an upload can
  accept the first usable card. A private settings file at
  `/etc/deneb/card.cid` records the normalized kernel ID. Publication
  rechecks the card and uses a flushed temporary file and a hard link
  that cannot replace another receipt. The operation checks the published
  value and mount again. Unknown, corrupt and changed identities block
  admission. The printer never displays or logs the ID here.
- The [print browser](../../ui/src/screens/screen_print.c) gives installation,
  size, volume or replacement guidance. The service checks job admission
  independently, including USB jobs. The API returns HTTP 503 before
  receiving a multipart upload without storage and checks again before
  preparation and publication. Each admitted job and upload keeps the
  volume open against ordinary unmount and holds a shared lock until
  cleanup. Exclusive maintenance checks use the same
  lock. The image omits the legacy reset and archive executors.

## Host checks

The host print-service suite passed 14 tests on the step 5 source copy.
Its storage fixture builds the guarded job path even in the normal host
configuration. With storage enabled, the UI suite passed 12 tests and
the web suite passed 9. The OpenWrt 25.12.6 MIPS musl toolchain linked
the status-only service and UI, the API and the inventory tool with the
package build options. No binary ran on the printer.

| Fixture | Covered behavior |
| --- | --- |
| [SD and job](../../printsvc/tests/test_sd_card.c) | Synthetic sysfs, missing media, malformed identity and size, exact minimum, unmounted and read-only media, second partition, wrong device, spool symlink, short and nonzero reads, first acceptance, card swap during publication, competing writer, repeated use, replacement, invalid receipt, job rejection, fault cleanup and maintenance exclusion |
| [Upload](../../web/tests/test_storage_upload.c) | Local socket pair, no card, partial receive, disconnect cleanup and media change before commit |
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
- The changed-card notice blocks use. The interactive choice to accept a
  replacement, automatic blank-card setup, and the confirmed touchscreen
  and web reformat remain open. Test these on disposable media only with
  authorization, including preservation of content before confirmation,
  exclusion during jobs and uploads, a 1 GiB log partition, and use of
  the remaining space for print data. Verify prompts on the actual panel.
