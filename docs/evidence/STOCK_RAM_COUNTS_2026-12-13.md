# Step 2 — reading the bootloader's transfer count

**TARGET · FAILED, 2026-12-13.** On one UltiMaker 2+ Connect with
one PL2303-type adapter, the bootloader reported both expected file
lengths and the correct Deneb CRC-32. The host rejected the USB stop
reply before Deneb ran. USB hardware state was unmeasured. The stock
application in RAM remains unverified. Recovery and return to stock are **BLOCKED**.

## SOURCE — a fresh count for each load

The [earlier test](STOCK_RAM_SERIAL_2026-12-13.md) stopped when the
final load reply lost its prompt and byte count. In attempt 20,
the host requested repeated length reports on the same line as each
load and changed the receive format for those replies.
It did not use the simulated fallback based on timing and progress
marks.

The [reference FAT loader](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/common/cmd_fat.c#L118-L137)
stores a successful read's length in hexadecimal in the volatile
`filesize` variable. [Named queries](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/common/cmd_nvedit.c#L120-L147)
can repeat a single name. The [parser](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/common/main.c#L759-L846)
can continue after an error. A failed read can therefore report the
**previous** length. These sources describe the reference implementation.
The printer's bootloader was not rebuilt or replaced.

The host requested twelve copies of `filesize` per load. A short
4 KiB read of the diagnostic came first. The full diagnostic and the
stock application have different lengths from it and from each other.
The initial probe tested reception. Its count alone cannot exclude an
old value from before the probe. Each full load had to change the
reported count. The runner required at least one complete field of
the expected width and value, with no conflicting decoded count or
recognized load error. No further load followed the stock file.
Multiple reports of a single variable cannot verify file contents.

## TARGET — calibration on installed Linux

A temporary helper in RAM sent synthetic text over the console at
119,048 baud. The host stayed at 115,200 baud and compared 8N1 and 7N1.
The earlier [custom rate test](STOCK_RAM_VERIFIER_2026-12-12.md#why-measure-in-deneb)
had failed. In the new 8N1 control, none of 220 diagnostic size,
207 stock size or 65 diagnostic CRC fields arrived intact.

At 7N1, the adapter returned a repeatable pattern of shifted bits.
The host decoded individual hexadecimal digits before comparing
the field to the expected value. It discarded incomplete fields.
The earlier framing test looked for readable text. The new reader
recognizes a binary pattern even where the text is illegible.
The following counts use the [bootloader's LF then CR line endings](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/board/rt2880/serial.c#L258-L274).

| Synthetic field | Sent | Decoded correctly | Wrong values sent | Wrong values accepted as correct |
| --- | ---: | ---: | ---: | ---: |
| Deneb length | 196 | 44 | 392 | 0 |
| Stock length | 187 | 67 | 374 | 0 |
| Deneb CRC-32 | 63 | 10 | 126 | 0 |

For each field, one negative burst changed the final digit. Another
cycled through substitutions starting at the first digit. Of those
negative examples, 94, 181 and 22 respectively yielded complete but
different values. The rest could not be decoded. These results apply
only to the tested fields and widths. The helper restored the Linux
console settings after each burst. All temporary helpers were removed.

## HOST — decoding and replay

For this adapter the private reader checked the field prefix, digit
count and line ending. For each digit, it used the next symbol to
distinguish a decimal digit from a letter. If the next symbol ended in
binary `010`, the current one was a numeral. A trailing `01` indicated
a letter. The first digit and digits after a decimal digit carried
the low four bits of the ASCII character shifted left three places,
with low bits `010`. After a letter, the low five bits were shifted
left two places with low bits `01`. The LF symbol
also distinguished the two cases for the final digit. The reader never
filled in a missing digit from the expected file size or checksum.
This is an empirical decoding rule for the tested combination.

The size marker was `31 15 4d 25 69 15 75` and the CRC marker was
`6a 6a 72 02`. These synthetic examples expect six symbols after the
size marker. All bytes are hexadecimal. The reader accepts LF as `0a` after
a digit or `29` after a letter and requires CR (`0d`) next.

| Bytes after the marker | Six-digit result |
| --- | --- |
| `0a 41 32 55 02 0a 0a 0d` | `A0F501` |
| `0a 41 32 55 02 12 0a 0d` | `A0F502`, a mismatch |
| `0a 41 32 55 0a 0a 0d` | Incomplete |

Width matters. When deliberately parsed as six digits, 40 of the
187 seven-digit stock examples yielded `144002`. The host fixed the
width for each request in advance and compared every decoded value
at that width. Independent checks of memory are still necessary.

The private `./bench` run for attempt 20 passed all 54 pseudo-terminal
cases. They included the load streams from attempts 13 and 19 with
new responses supplied from calibration, a stale length, conflicting
counts, a short or missing test read, bad CRCs, damaged USB shutdown
replies and incomplete or conflicting Linux reports. The simulator
did not reproduce physical serial timing. The runner and captures are private. The public
[host checks](../../image/README.md#investigating-a-stopped-transfer-offline)
test the verifier and offline comparison separately.

## Supervised RAM test

**HOST** The [manual full build](https://github.com/jatmn/Deneb/actions/runs/49067820491)
at `d6708c6` supplied the same [diagnostic and test inputs](STOCK_RAM_TRANSFERS_2026-12-12.md#host--inputs-and-checks).
The offline archive, controller file and backup checks passed.

**TARGET** Both files matched their SHA-256 values on the read-only
stick. The automatic recovery filename was absent.

The owner approved one RAM test reboot, held reset with the stick
out and inserted it only at the confirmed bootloader prompt. The
host used [menu option 1 and the paired-byte sender](OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md#boot-method).
One process held the port throughout and sent no blank line after
USB startup. After `usb start`, each
`fatload usb 0:1` command ended with a semicolon and one `printenv`
with twelve `filesize` arguments. The adapter switched to 115200 7N1
for the responses. The first read used the optional hexadecimal
limit `1000`.

| File | RAM address | Expected bytes | Complete matching counts out of 12 | Time including quiet |
| --- | --- | ---: | ---: | ---: |
| Diagnostic prefix, `v13.bin` | `0x80000000` | 4,096 | 5 | Short probe |
| Full Deneb diagnostic, `v13.bin` | `0x80000000` | 10,548,481 | 7 | 439 s |
| Stock application, `r12.bin`, data only | `0x84000000` | 21,233,843 | 12 | 855 s |

Both full loads required output within 15 seconds. They had limits of
940 and 1,780 seconds respectively, including 25 seconds of quiet.
The host used timeouts to stop the test or collect the complete reply.
Only the decoded fields established the reported lengths. No plain
text count survived in the named reports.

After both loads, the first `crc32 0x80000000 0xa0f501` query returned
all eight digits of the expected Deneb CRC-32, `b2974b41`. This check
covered only the diagnostic. On one line the host requested five more
copies of the last count to allow the adapter to switch modes, then
sent `usb stop` once. The runner rejected the reply and exited before
kernel entry. **No stock CRC-32 or SHA-256 was measured in RAM.**

The owner switched the printer off, removed the stick and restarted
with reset released. The owner reported the normal Home screen with
no alerts. Installed Linux 4.14.81 answered on the expected board
with no USB storage present. Each of the six SHA-256 values matched
its baseline before and after the test. They covered the
bootloader, its environment, factory data, kernel, user partition
and the first 324 firmware blocks of 64 KiB each. The writable
overlay was excluded. The test requested no flash write, motion or
heating.

## HOST — why the USB check stopped

The calibration generator ended its synthetic prompt with LF and CR.
The bootloader waited for input instead. Its received prompt had nine
symbols. That same nine-symbol ending followed both full loads and the
CRC reply. The shutdown message, line break and first eight prompt
symbols matched a 23-symbol sequence seen eleven times in calibration.
The final symbol fell outside the reader's pattern. This was a
receiver mismatch. It does not show that the printer failed to stop USB.

**SOURCE** The [reference USB command](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/common/cmd_usb.c#L497-L500)
prints the message before calling the stop function and discards its
return code. The reference [EHCI driver](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/drivers/ehci-hcd.c#L833-L836)
calls a [Ralink stop routine](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/drivers/ehci-ra.c#L80-L83)
that simply returns zero. Even a perfectly legible reply establishes
only that the command returned. The printer's installed implementation
and physical USB state were not verified by this source comparison.

### Offline replay

The private `python3 -ISB recheck` harness replayed five responses
from the short read through the USB stop reply. The original matcher
reproduced the stop. A revised matcher accepts one additional exact
ending. It requires the full calibrated message,
line break and nine-symbol prompt. It does not strip arbitrary trailing
characters or accept silence. The revised reader passed 64 private
pseudo-terminal cases with the serial device disabled.

- All 54 previous cases kept their expected results.
- In `actual20`, the same five replies reached a **simulated** kernel
  report. The serial data ended at the USB stop reply. All Linux
  output after it was synthetic.
- Nine variants stopped before simulated kernel entry. They added a
  trailing character, changed the last character, changed the message
  or prompt, left only the prompt or only the message, added a USB busy
  error, supplied a wrong CRC or added a conflicting count.

### HOST — regression test

The [public pattern](../../image/stock-ram/stop-reply.ere) describes
one adapter's complete calibrated reply as lowercase hexadecimal.
The first 13 symbols represent the synthetic stop message, followed by
LF and CR and eight prompt symbols. The line-terminated case ends in
`0a0d`, the idle case in `7e`. The [host self-test](../../image/stock-ram/selftest.sh)
uses synthetic inputs for both endings and ten negative examples.
Run `bash image/stock-ram/selftest.sh` from the repository root.
The pattern applies to the isolated reply after checking for errors
and replay. It cannot validate an entire serial stream.

The private runner checks the same pattern before exiting on an
unrecognized reply. Its `./bench` confirmed pattern equality, passed
all 64 cases again and confirmed that the idle prompt matched three
earlier replies in `actual20`. In a test copy that ignored the new
match, `actual20` failed at the USB reply check. This is a regression
test for the reader. It provides no independent evidence of USB
shutdown. The revised reader has **HOST** evidence only. The live
test remains **FAILED**.

[Phase 0 item 3](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline)
still requires a verified RAM read. For this diagnostic, the stock
length, CRC-32 and SHA-256 from one supervised RAM boot must match the [pinned application](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#files-and-offsets).
A RAM test never authorizes a write.
