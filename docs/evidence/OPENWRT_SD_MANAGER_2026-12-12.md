# Selecting a microSD volume and rehearsing a reformat

2026-12-12 · Step 5 · **SOURCE + HOST**. The
[earlier inventory checks](OPENWRT_SD_STORAGE_2026-12-11.md) covered
already mounted media. This test used synthetic device numbers, sysfs
records and temporary directories. No printer, block device, real mount or
filesystem formatter was used.

## Existing partitions

The [interactive startup path](../../common/print/sd_card.c) takes the
exclusive maintenance lock to mount an existing filesystem. It considers
a replacement only after the operator chooses **Use as is**. The offer
checks for an eligible partition device. Whether the filesystem works can
only be established after confirmation. First use and a matching saved
identity need no prompt.

The [mount manager](../../common/print/sd_card_mount.h) tries writable
partition numbers in ascending order. For each device it tries ext4 then
VFAT. It opens the partition without following links, compares its device
number with sysfs and passes the open descriptor to the Linux filesystem
API. Each candidate stays detached while the manager checks the device,
free space and directories. The mount disallows execution, set-ID bits,
device nodes and following symlinks. The manager creates `deneb-uploads`
and `deneb-logs` relative to the verified volume. It checks the card and
target again before attaching the volume to the empty `/home/3D` directory.
A directory on internal flash cannot qualify as a card.

The RAM monitor, inventory tool, print service and Web API compile without
this mount path. The UI package provides the empty directory. The product
still needs confirmation of kernel filesystem support and integration of
the log writers. The RAM package stays status-only.

## Reformat rehearsal

The [format preview](../../common/print/sd_card.h) reports a proposed
layout only when the card is eligible and maintenance can acquire the
exclusive lock. The preview grants no permission to erase. The
[host-only executor](../../common/print/sd_card_format.h) accepts an
injected backend and checks a single-use confirmation against the card
identity, saved receipt, disk sequence, size and partition count. Automatic
setup requires an unpartitioned card, no identity change and a successful
whole-card zero check. The fixture supplies the scan result for this
sequence. Separate tests exercise the actual byte scanner and timeout.

The executor rechecks the card between stages. The fixture simulates
detaching, laying out partitions, preparing two filesystems and mounting
both. With 7,812,500 sectors of 512 bytes, it reserved 2,048 sectors,
assigned 2,097,152 sectors to logs and assigned the remaining 5,713,300
sectors to data. After checking the layout and writable mounts, the
executor accepted the card and a new lease succeeded without restarting.

## Host results and remaining work

The [storage test](../../printsvc/tests/test_sd_card.c) passed in a Debug
host build and with image storage enabled under AddressSanitizer and
UndefinedBehaviorSanitizer. Cases included a nonempty mount point,
incorrect device numbers, card swap during mounting, a symlink blocking
the log folder on the first partition, successful selection of the second,
retention of unrelated content, stale and replayed choices, busy storage,
a failed detach, and rejection of unverified blank media.

**BLOCKED on target.** The product has no destructive backend. Neither the
Web nor touchscreen preview formats a card. Before enabling either, test
on authorized disposable media, including media replacement, failures
between stages, full-card scanning, both filesystems after restart, and
recovery from power loss. Verify log, catalog, history and print writers
during storage loss and prove no data falls back to internal flash.

The host fixture also blocked receipt creation after the mount became
visible. The manager requested a lazy detach through the descriptor it
retained for that mount and accepted a subsequent retry. A detach error
does not turn the rejection into admission. A kernel failure to detach
could still require recovery on the device. Actual kernel mount and
detach behavior needs a supervised check. Phase 3 item 3 specifies using
the first usable card as it is without an alert. This requires trusting
the inserted medium for filesystem parsing. A replacement still needs
the owner's explicit selection before mounting.
