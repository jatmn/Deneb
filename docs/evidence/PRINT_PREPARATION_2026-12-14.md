# USB print preview and mismatch page

2026-12-14 · Phase 6 Part A item 2, print preparation · **SOURCE + HOST**.
No printer was used. Nothing was heated, moved or flashed.

## SOURCE

The touchscreen review of a USB G-code file now shows a 116 × 116 preview
when the file's comment header carries one. The reader looks for blocks
in this form:

```text
; thumbnail begin 220x124 6524
; <base64 PNG lines, 6524 characters in all>
; thumbnail end
```

It reuses the PNG layout check, the closest-size rule and the decoder
that already serve UFP previews, so the same color types, bit depth
and scanline budget apply.
It picks the complete block closest to 116 × 116. A file without a usable
block shows a **No preview** frame in the same place, and the review
works as before.

| Limit | Value | Why |
| --- | --- | --- |
| Bytes of the file read | 1 MiB, and never past the first command line | Previews sit in the leading comment block. A file without one stops at its first command, usually within the first few kilobytes. |
| Decoded PNG per block | 256 KiB | Previews are small compared with the 2 MiB UFP limit. A larger declared length is refused before any allocation. |
| Blocks considered | 8 | Bounds the work for a header full of blocks. |
| Line length | 512 bytes | A longer line inside a block discards that block. |

A block counts only if its base64 length is a positive multiple of four,
matches the declared length exactly, has no character outside the base64
alphabet and has padding only at its end. A command line, a NUL byte, a
nested `thumbnail begin`, the end of the file or the 1 MiB limit inside a
block discards it. The reader uses `pread`, so the review descriptor and
its offset are unchanged. At most two PNG buffers of 256 KiB are held at
once, plus the decoder's existing scanline budget and the 26,912-byte
output.

When the file's material or nozzle differs from what is loaded, the
review shows **Print mismatch** under the requirements. **Start Print**
then opens a separate page with one row for the material and one for the
nozzle, each with the installed and the required value. It is the same
layout as the network print mismatch page, which now shares its code.
**Cancel** returns to the review and sends nothing. **Continue Anyway**
rechecks the review token, the loaded material and the loaded nozzle and
sends the reviewed job only if none changed. Otherwise it reports that
the file or settings changed. The pages send no other command. A file
that matches starts from **Start Print** as before.

A mismatch warns and asks for confirmation. It does not block the job,
which matches the network page. Whether a mismatch should block is
recorded as an open owner decision in the
[roadmap](../PLATFORM_MODERNIZATION_ROADMAP.md#open-owner-decisions).

The interactive RAM preview reads the same preview in its USB child
process and shows it on its read-only review. It still cannot start a
print. UFP files keep their existing preview and still cannot start a
local print.

The print service does not stage G-code previews for the Status screen
during a print. Only UFP previews appear there.

## HOST

Linux x86_64, Debian 13, GCC 14.2.0, CMake 3.31.6, sources rebased on
`fc87dfe` with the pinned LVGL submodule.

```sh
cmake -S ui -B build/ci-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-ui --parallel
ctest --test-dir build/ci-ui --output-on-failure
```

All 29 UI tests passed, including the new `deneb-print-review-tests`.
The print service (24) and Web (21) suites, which share the reader's
source file, also passed. The interactive image and RAM preview
`deneb-ui` variants built without new warnings.

`deneb-print-review-tests` builds every fixture itself. No slicer output
or stock file is used.

- Valid previews: an exact 116 × 116 block, Windows line ends, three
  candidates in mixed order, a letterboxed 200 × 100 block and a PNG
  after a skipped `thumbnail_JPG` block.
- Refused input, each giving no preview: no block, a block after the
  first command, an empty file, four wrong declared lengths, a 300 × 300
  PNG over 256 KiB, eleven malformed begin or data lines, a 600-character
  line, a NUL byte, a block beyond 1 MiB, a ninth block, palette, 16-bit
  and interlaced PNGs, a 4096 × 4096 header and a PNG cut short.
- Seeded random damage to a valid two-block header, 1,500 rounds:
  truncation, inserted line ends, padding and spaces, and bit flips.
  Every round returned no preview or a whole one; 1,251 kept one.
- The descriptor offset is unchanged after every read.
- Pages: a matching file starts from the review. A malformed preview
  shows the frame and can still start. A material and nozzle mismatch
  opens the page with both rows; Cancel sends nothing; Continue sends
  the reviewed job once. A nozzle-only mismatch shows only the nozzle
  row. A nozzle setting or file changed after review sends nothing and
  reports the change. A rebuilt stack offers Cancel only. Stubs for
  pause, resume, stop, G-code, command and network-job sends counted
  zero calls.

The same test also passed with AddressSanitizer, UndefinedBehaviorSanitizer
and leak checking. A local run of 40,000 damage rounds under the same
sanitizers also passed; it is not part of the suite. Five deliberate
changes to the reader each made the test fail: dropping the length check,
the block limit, the stop at the first command or the padding check, or
inverting the size choice.

The [catalog capture](../touchscreen-screens/print-review.png) uses
`deneb-ui --screenshot-dir DIR --screenshot-screen print-review` with a
placeholder name, sample materials and a block drawn in code. The USB
mismatch page uses the same layout as the
[print conflict capture](../touchscreen-screens/print-conflict.png).

## Limits

No real slicer file, USB stick, panel or printer was used. Whether
common slicers' headers decode, how long a large header takes on the
printer's CPU and how the page looks on the panel remain **PLANNED**
target checks on the installed image. A [RAM boot on 2026-12-18](SLICER_PREVIEW_MATERIAL_RAM_2026-12-18.md)
later showed previews from both slicers and the mismatch line on one
printer. It could not reach the mismatch page.
