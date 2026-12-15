# SD Card Storage Findings

**TARGET · 2026-06-27.** Both ext4 filesystems on one UltiMaker 2+
Connect had metadata errors. Both passed an unmounted check after
repair. The simultaneous splash-screen hang had a separate cause.
Backend services were running but `deneb-ui` had not started. Starting
the service restored the screen and enabling it recreated the boot link.

## Live block layout before repair

The inventory used `/proc/partitions`, `fdisk -l /dev/mmcblk0`, `df -h`,
`mount`, `block info` and sysfs. The card reported 30,244,864 sectors,
date `10/2019`, OEM ID `0x5048`, manufacturer ID `0x000027` and CSD
`400e00325b590000735f7f800a400025`. Its factory origin was unknown.

| Device | Size | Label | Mounted At | Used | Purpose |
| --- | ---: | --- | --- | ---: | --- |
| `/dev/mmcblk0` | 14.4 GiB | `SD16G` card | n/a | n/a | Physical SD card |
| `/dev/mmcblk0p1` | 4.0 GiB | `3D` | `/home/3D` | 20.3 MiB | Print-file area and Deneb print metadata |
| `/dev/mmcblk0p2` | 4.0 GiB | `log` | `/tmp/log/ultimaker` via `/var -> /tmp` | 144.5 MiB | Persistent Ultimaker and Deneb logs |
| Unpartitioned | about 6.4 GiB | n/a | n/a | n/a | Unused by stock partitioning |

- `/home/3D` held `deneb-uploads/` with G-code, UFPs and fixtures,
  `deneb-materials/`, `deneb-print-history.json`, `model.gcode` and
  `lost+found/`.
- `/var` linked to `/tmp` on tmpfs. The persistent log mount held
  `system.log`, `system.log.old`, `deneb-printsvc.log` and older
  `print.log*`, `menu.log*`, `coordinator.log*`, `digitalfactory.log*`
  and `wificonnect.log*` files.
- The printer booted from internal flash. `/dev/root` supplied the
  read-only squashfs and `/dev/mtdblock6` the writable JFFS2 overlay
  with Deneb binaries, configuration and service scripts.

## Stock SD initialization

**SOURCE.** The live `/etc/init.d/sdcard` ran as `S13sdcard` before
`S40fstab`. If either expected partition was missing, mislabeled or
unmounted, the script logged `Creating partitions on SD card` and
**replaced the entire DOS partition table**. It created both fixed
4 GiB ext4 partitions without journals, wrote fstab entries, remounted
the devices and moved the system log to `/var/log/ultimaker/system.log`.
If both mounts matched, it logged `No need to create partitions on SD card`.
Stock fstab set `check_fs '0'`.

The two fixed partitions explain the unused space on this 16 GB card.
They require slightly more than 8 GiB including alignment and table
overhead. The script assumed an empty factory card and warned that
Linux could keep the old table on a nonempty card until reboot. The
script did not reboot the printer.

## Filesystem errors and repair

The kernel reported unchecked mounts and inconsistent metadata.

```text
EXT4-fs (mmcblk0p2): warning: mounting unchecked fs, running e2fsck is recommended
EXT4-fs (mmcblk0p1): warning: mounting unchecked fs, running e2fsck is recommended
EXT4-fs error (device mmcblk0p2): ext4_mb_generate_buddy:757: group 2, block bitmap and bg descriptor inconsistent
EXT4-fs (mmcblk0p1): error count since last fsck: 51
EXT4-fs (mmcblk0p2): error count since last fsck: 9
```

Mounted read-only `e2fsck -n` checks on both partitions returned 4
(`Filesystem still has errors`). Both reported inode block count,
block bitmap and free block count mismatches. Free counts from a live
filesystem can change during a check. In particular, later attempts
to unmount the log partition found it busy again while `coordinator.py`
and logging services held files open.

The local backup was `sd-backup-20260627-121240/deneb-sd-backup.tgz`.
After stopping print-file writers and logging services, the tester
unmounted both partitions. On each, `e2fsck -f -y` corrected all three
types of mismatch and the immediate unmounted `e2fsck -f -n` returned 0.

After reboot the API reported `idle`. The UI, API, print service and
lighttpd ran and both filesystems mounted.

```text
/dev/mmcblk0p1 -> /home/3D           3.9G size, 19.8M used
/dev/mmcblk0p2 -> /tmp/log/ultimaker 3.9G size, 16.7M used
```

The final boot log showed normal mounts without the earlier unchecked
filesystem warnings, bitmap errors or error counts. This was one boot
after repair. It did not establish long-term card health.
