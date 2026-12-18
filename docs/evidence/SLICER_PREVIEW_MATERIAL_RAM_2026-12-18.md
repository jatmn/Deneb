# Slicer previews, mismatch line and material picker on the wired RAM preview, 2026-12-18

**TARGET · PARTIAL** on one UltiMaker 2+ Connect, for a RAM boot only.
The touchscreen showed the previews that PrusaSlicer 2.9.2 and OrcaSlicer
2.5.4 wrote. Apart from the 69 pixels under the touch marker, every
pixel equalled the host decoder's output. Files without a usable preview
showed **No preview**. The **Print mismatch**
line appeared for a file that declared another material and nozzle. The
built-in material list was walked through, one choice was saved and
restored, and pulling the stick emptied the job list.

The RAM preview has no **Start Print** button, so the mismatch page, its
**Cancel** and **Continue Anyway** were not reached. Those and the other
[open checks](#not-covered) need the installed image.

There was no flash write, heating, motion or change to network settings.
Times are UTC on 2026-12-18. Console captures, panel captures and
addresses stay private.

## HOST · Slicer exports

The command lines of both slicers write no thumbnail, with or without a
display. The previews came from the slicers' own windows, run on a
virtual display without network access: PrusaSlicer 2.9.2 from the Debian
package and OrcaSlicer 2.5.4 from its AppImage. Each sliced one
20 × 20 × 10 mm cube with the repository's 0.4 mm profiles. Only the
thumbnail setting was changed.

| Export | Thumbnail setting | Blocks in the file | Host decoder |
| --- | --- | --- | --- |
| PrusaSlicer, preview | `116x116/PNG` | `thumbnail begin 116x116 2276` | Preview |
| PrusaSlicer, two sizes | `16x16/PNG, 220x124/PNG` | `thumbnail begin 16x16 496`, `thumbnail begin 220x124 4064` | Preview from the 220 × 124 block, letterboxed |
| PrusaSlicer, QOI | `16x16/QOI, 313x173/QOI` | two `thumbnail_QOI` blocks | No preview |
| PrusaSlicer, published profile | none | none | No preview |
| OrcaSlicer, preview | `116x116/PNG` | `thumbnail begin 116x116 1236` | Preview |
| OrcaSlicer, published profile | none | none | No preview |

All six files passed `deneb-slicer-preflight --absolute-profile` with
`rejected=0`. The host decoder is
`deneb_print_job_file_read_gcode_thumbnail_fd()` built from the tested
revision and called from a scratch program that is not in the
repository.

## Files on the stick

No job was meant to run, so the stick carried a copy of each export with
every line from the first command on removed. The reader stops at the
first command, and the host decoder returned the same pixels for each
full file and its copy. `MISMATCH.gcode` was written by hand: three
comment lines that declare Generic ABS and a 0.8 mm nozzle.

| File | Bytes | SHA-256 |
| --- | --- | --- |
| `PS-PNG.gcode` | 2,941 | `eef946df2a4c2af13fcce2274ffe2c95e21908c70c82822a29b0ee8c925bb260` |
| `PS-WIDE.gcode` | 5,364 | `a9ff3bf8a66f93fde683a45d40fefd4cf05cfe948ef06442d5fe260a11b4b81d` |
| `PS-QOI.gcode` | 9,909 | `6a57a8033ed054a2b37c3ee24a91cffe8fd56d21d6ebf3a27eb4c42c8786e9dd` |
| `PS-NONE.gcode` | 523 | `46c47b33b2e64bc8e9e093934f48d1e3f147446ef9b2b789f74a3cdebd1bfd97` |
| `OS-PNG.gcode` | 2,030 | `1d408cc84b500737e6ff562904d02c41c52460a7e06f49a6422434b83ae5bceb` |
| `OS-NONE.gcode` | 649 | `0b414f7381137afcb252cee0c424983f1e26240fc85e97a05372c3136e7d8dd6` |
| `MISMATCH.gcode` | 136 | `3199ed8490c5e69574aa8ce5422029eeee59c9a9124d82f75efa7798bd80477b` |

The installed firmware received the files over the console, checked each
SHA-256 in RAM, wrote them to the FAT stick and matched all seven again
on readback. The stick already held this RAM image from the previous
day's boot and the comment-only `Preview.gcode` of the
[December 14 review](USB_REVIEW_2026-12-14.md).

## Build and boot

The [wired preview build](https://github.com/jatmn/Deneb/actions/runs/50210159515)
used the shared test revision `422e8d40559b0d41f6dd0bd89c6c7d1e3cf07dd1`.
That revision contains this change's commit `0e84a70e`. The two differ
only in documents, the image inventory scripts, Web test files and the
build rules for those tests. The
RAM image is 11,010,457 bytes with SHA-256
`66a09bb34cd02402660672d45f998da77e4ac665de3151861b37b78d1c1ff038`.

**HOST.** All 59 private pseudo-terminal cases of the runner passed
before the boot. The runner and its captures stay private.

**TARGET.** Before the boot the installed 4.14.81 system matched all six
baseline flash hashes. The owner authorized one reboot, held reset and
inserted the stick at the bootloader prompt.

| Check | Complete fields from the calibrated decoder |
| --- | --- |
| 4 KiB test load | 5 reports of `0x1000` |
| Full image load at `0x80000000`, 458 s | 3 reports of `0xa80199` (11,010,457 bytes) |
| CRC-32 query 1 over that range | None |
| CRC-32 query 2 | One eight-digit field, `4f9d04db`, matching the host CRC-32 |

No decoded value conflicted with another. The reply to the single
`usb stop` matched the [calibrated pattern](../../image/stock-ram/stop-reply.ere).
After `go 0x80000000`, Linux 6.12.112 reported board
`ultimaker,um2-connect` and version `0.0.0-test+422e8d40559b`. The print
service and the touchscreen program ran. The Web UI stayed off and no
storage was mounted. As on the earlier boot of this image, the runner's
last step did not recognise the shell prompt and a separate console
check confirmed the kernel.

## TARGET · USB list and review

The owner completed setup by hand and opened **Print from USB**. The
list showed the eight files, `Preview.gcode` first and then the seven
test files in alphabetical order, with **RAM preview - Read only**. The
owner opened **Review print** for each test file. The console read the
framebuffer every few seconds.

| File | Preview | Installed | File requires | Mismatch line |
| --- | --- | --- | --- | --- |
| `PS-PNG.gcode` | Shown | Generic PLA / 0.4 | Unknown / ? | No |
| `PS-WIDE.gcode` | Shown, letterboxed | Generic PLA / 0.4 | Unknown / ? | No |
| `PS-QOI.gcode` | **No preview** | Generic PLA / 0.4 | Unknown / ? | No |
| `PS-NONE.gcode` | **No preview** | Generic PLA / 0.4 | Unknown / ? | No |
| `OS-PNG.gcode` | Shown | Generic PLA / 0.4 | Unknown / ? | No |
| `OS-NONE.gcode` | **No preview** | Generic PLA / 0.4 | Unknown / ? | No |
| `MISMATCH.gcode` | **No preview** | Generic PLA / 0.4 | Generic ABS / 0.8, amber | **Print mismatch** |

Each shown preview was compared with the host decoder's output for the
same file as 16-bit pixels. In all three, 13,387 of the 13,456 pixels
were equal. The other 69 are the red marker the touchscreen draws at
the last touch.

The review has no **Start Print** button in the RAM preview. The owner
confirmed that no print could be started.

Neither slicer writes the material or nozzle keys the review reads, so
their files show **Unknown / ?** and cannot raise the mismatch line.
[Issue 362](https://github.com/jatmn/Deneb/issues/362) records that.
[Version 2 of the profiles](SLICER_MATERIAL_NOZZLE_2026-12-18.md) adds
those lines. No file on this stick had them.

## TARGET · Material picker

The owner asked for the picker to be stepped through without them. The
console wrote position, press and release events to the touch input
device. A first tap on an
empty part of the screen put the touch marker where it was aimed. Every
later step was confirmed from a framebuffer capture before the next. No
finger touched the picker, so this checks the screens and not touch
accuracy.

- **Material** showed **Load / Change Material** as disabled in the RAM
  preview and **Set Material** as available.
- **Set Material** showed **Current material: Generic PLA**, the heading
  **Choose brand** and one brand, **Generic**. A storage warning stayed
  on every page because the RAM preview mounts no card.
- **Generic** listed ten types in this order: ABS, CPE, CPE+, Nylon, PC,
  PETG, PLA, PP, Tough PLA, TPU 95A. Tough PLA before TPU 95A is the
  [case-insensitive order](MATERIAL_BROWSER_2026-12-14.md) the browser
  is meant to use. The list scrolled under an injected drag.
- Each type opened one color row, **Generic**, under a heading such as
  **Generic / CPE+**. No row showed an internal identifier. Only the PLA
  row carried the check mark. The heading button returned to the types.
- Tapping the ABS color row moved the check mark there. The setting
  `deneb.system.material_guid` then held the Generic ABS identifier. The
  root filesystem was `tmpfs`, so the choice lived in RAM only.
- After leaving and reopening the screen it showed **Current material:
  Generic ABS**. The review of `MISMATCH.gcode` then showed **Installed
  Generic ABS / 0.4** and kept **Generic ABS / 0.8** in amber with
  **Print mismatch**: the nozzle still differed, and the page colors the
  whole line.
- Generic PLA was chosen again and the setting held its identifier.

With ten built-in types there is one page at every level, so the page
arrows stayed hidden and page boundaries were not exercised.

## TARGET · Stick removed

With **Print from USB** open the owner pulled the stick. After an
injected tap on the refresh icon the list read **Insert a trusted FAT
USB drive** and an injected tap on **Review print** changed nothing. No
USB block device and no mount remained. The capture taken before the
refresh did not decode, so whether the list had already emptied on its
own was not recorded.

## Return to the installed firmware

The owner approved one more reboot with the stick out. The installed
4.14.81 system started and all six flash regions matched their baseline
SHA-256 values again.

## Not covered

- The mismatch page, **Cancel** and **Continue Anyway**. They need a
  build with **Start Print**.
- Imported material profiles, the color import, paging beyond 16 rows
  and labels of imported profiles. The RAM preview has no import.
- `wifi.txt`, `eth.txt` and profile imports, USB export, the update
  scan, the package verifier, notices and the format dialog.
- Failed, stale and replaced mounts. Only one removal was checked.
- A full slicer job on the stick, and decode time for a large header.
- Any print, heating or motion, and anything on the installed image.
