# Step 2 — reading the bootloader's transfer count

**TARGET · FAILED, 2026-12-13.** Attempt 20 on one UltiMaker 2+ Connect
with a PL2303-type adapter recovered both file lengths and the Deneb
CRC-32. The host rejected the USB stop reply before Deneb ran. Stock
RAM digests and physical USB state were unmeasured. Recovery and
return to stock were **BLOCKED**.

## SOURCE — a fresh count for each load

The [reference loader](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/common/cmd_fat.c#L118-L137)
stores successful lengths as volatile hexadecimal `filesize`.
[Named queries](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/common/cmd_nvedit.c#L120-L147)
can repeat names. The [parser](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/common/main.c#L759-L846)
can continue after an error, exposing a stale count. The installed
bootloader was neither rebuilt nor replaced.

The new reader required a complete field of the expected width and
value, no conflicting counts or load errors, and a count change for
each full load. A 4 KiB probe tested reception but could itself return
a stale count. No load followed stock. The [timing fallback](STOCK_RAM_SERIAL_2026-12-13.md)
was unused. Repeated reports cannot verify content.

## TARGET — calibration on installed Linux

A temporary RAM helper sent patterns at 119,048 baud. The [custom rate](STOCK_RAM_VERIFIER_2026-12-12.md#why-measure-in-deneb)
had failed. At 115,200 8N1, zero of 220 Deneb lengths, 207 stock
lengths or 65 Deneb CRCs survived. At 115,200 7N1 shifted symbols
could be decoded with [LF then CR](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/board/rt2880/serial.c#L258-L274)
endings.

| Synthetic field | Correctly decoded / sent | Decoded as different / altered | False matches |
| --- | ---: | ---: | ---: |
| Deneb length | 44 / 196 | 94 / 392 | 0 |
| Stock length | 67 / 187 | 181 / 374 | 0 |
| Deneb CRC-32 | 10 / 63 | 22 / 126 | 0 |

Negative bursts changed the last digit or cycled substitutions from
the first. Remaining altered fields were undecodable. Results apply
only to these fields and widths. Console settings were restored after
each burst and temporary helpers removed.

## HOST — decoding and replay

The private reader required a size marker `31 15 4d 25 69 15 75` or
CRC marker `6a 6a 72 02`, fixed width and both line endings. It never
inferred missing digits from expected values. On this adapter the next
symbol's low bits classified the current hex digit.

| Current digit | Next symbol | LF if final, followed by CR `0d` |
| --- | --- | --- |
| Numeral | Ends in binary `010` | `0a` |
| Letter | Ends in binary `01` | `29` |

The first digit and those following numerals carried the low four
ASCII bits shifted left three places with suffix `010`. After letters
the low five bits shifted left two places with suffix `01`.

| Synthetic hex bytes after size marker | Six-digit result |
| --- | --- |
| `0a 41 32 55 02 0a 0a 0d` | `A0F501` |
| `0a 41 32 55 02 12 0a 0d` | `A0F502`, mismatch |
| `0a 41 32 55 0a 0a 0d` | Incomplete |

Forcing six digits on seven-digit stock examples yielded `144002`
in 40 of 187 cases. The reader fixed width before each request and
checked every decoded value.

All 54 private `./bench` pseudo-terminal cases passed, including
attempts 13 and 19 with calibrated responses, stale or conflicting
counts, short or missing probes, bad CRCs, damaged USB replies and
incomplete or conflicting Linux reports. Physical timing was outside
the simulator. [Public checks](../../image/README.md#investigating-a-stopped-transfer-offline)
use separate fixtures.

## Supervised RAM test

**HOST** The [diagnostic and inputs](STOCK_RAM_TRANSFERS_2026-12-12.md#host--inputs-and-checks)
(`d6708c6`), archive, controller file and backups passed verification.

**TARGET** Both SHA-256 values matched on read-only USB. The automatic
recovery name was absent. For one approved reboot the owner held reset
with the stick out until the confirmed prompt, then inserted it.
One process used [menu option 1 and paired bytes](OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md#boot-method)
and sent no blank line after `usb start`.

Each `fatload usb 0:1` command ended with a semicolon and one `printenv`
with twelve `filesize` arguments. The probe used limit `1000` hex.
Only the 115200 7N1 decoder recovered complete counts. No plain text
count survived.

| Load | Address | Bytes | Matches / 12 | Time including quiet |
| --- | --- | ---: | ---: | ---: |
| `v13.bin` probe | `0x80000000` | 4,096 | 5 | Short probe |
| `v13.bin` full | `0x80000000` | 10,548,481 | 7 | 439 s |
| `r12.bin` data only | `0x84000000` | 21,233,843 | 12 | 855 s |

Full loads required output within 15 s and had limits of 940/1,780 s
including 25 s quiet. The first `crc32 0x80000000 0xa0f501` after both
loads returned `b2974b41` for Deneb alone. On one line the host asked
for five more copies of the last count to allow mode switching, then
sent `usb stop` once. The reader exited on the unrecognized reply.

The owner powered off, removed the stick and restarted with reset
released. Home returned without alerts. Linux 4.14.81 answered on the
expected board, USB absent. [Six hashes](STOCK_RAM_READ_2026-12-12.md#target--return-to-installed-firmware)
matched baseline before and after, excluding the overlay. No flash
write, motion or heating was requested.

## HOST — why the USB check stopped

The calibration generator appended LF and CR to its prompt. The bootloader
instead waited for input. The same nine-symbol prompt followed both full
loads and the CRC reply. The message, separator and first eight prompt
symbols matched a 23-symbol sequence seen eleven times in calibration.
The last symbol fell outside the reader's pattern. This receiver mismatch
left physical USB shutdown unconfirmed.

**SOURCE** The [reference command](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/common/cmd_usb.c#L497-L500)
prints before calling stop and discards the result. The [EHCI driver](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/drivers/ehci-hcd.c#L833-L836)
calls a [Ralink routine](https://github.com/OnionIoT/omega2-bootloader/blob/aa4d13314f6e2553d8aaf871acb6bd2643b32199/drivers/ehci-ra.c#L80-L83)
returning zero. A complete reply shows command return only. Installed
code and physical shutdown remain unverified by this comparison.

### Offline replay

Private `python3 -ISB recheck` reproduced the stop on five saved
responses from probe through USB stop. With serial disabled, accepting
one exact additional ending passed 64 cases.

- All 54 previous cases retained their results.
- `actual20` reached a synthetic kernel report. Captured data ended
  at USB stop.
- Nine variants stopped before entry for extra data, changed final
  symbol, message or prompt, either field alone, USB busy, wrong CRC
  or a conflicting count.

### HOST — regression test

At this revision the [pattern](../../image/stock-ram/stop-reply.ere)
used lowercase hex for 13 message symbols, LF and CR, eight prompt
symbols and either `0a0d` (line ending) or `7e` (idle).
`bash image/stock-ram/selftest.sh` checked both and ten negatives on
synthetic input. The pattern requires an isolated reply after error
and replay checks.

Private `./bench` confirmed pattern equality, all 64 results and
three earlier matching prompts. Disabling the new match failed
`actual20` at USB stop. This **HOST** result left the live test
**FAILED**. [Phase 0 item 3](../PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline)
still needed the [stock count and both digests](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md#files-and-offsets)
in one boot. It authorized no write.
