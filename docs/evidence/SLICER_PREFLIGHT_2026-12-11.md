# Offline slicer command check for the Connect controller

2026-12-11 · Step 7 · **SOURCE + HOST**. The
[checker](../../printsvc/tools/slicer_preflight.c) is built only for native
host tests. The image, job reader and controller service are unchanged.
[Usage and exit codes](../SLICER_COMPATIBILITY.md#offline-check-for-a-generated-file)
cover plain G-code. Archives, binary formats and direct serial input are
outside this interface.

## Scope

The [controller audit](MARLIN_COMMAND_PROTOCOL_AUDIT.md) identifies the
missing G4, G10 and G11 handlers and the conflicting meanings of M290,
M401 and M405 through M407. The checker also blocks machine-private
commands and unverified host prime and homing sequences. It recognizes
common lowercase, padded and numbered forms of blocked commands for
diagnostics. Unknown or ambiguous syntax is rejected. No job text or path
is copied into a diagnostic.

The regular file is read through EOF with a bounded command buffer.
Overlong records fail as one physical line. The production stream reader
can truncate input and rewrite or discard commands, so it cannot preserve
the raw file evidence. The checker instead uses the
[production rewriter](../../printsvc/src/gcode_rewrite.c) for every candidate
that passes the file restrictions. It requires an unchanged result for each
pass-through command, suppression of M117 and the expected output opcode,
wait flags and exact target round trip for M109 and M190. The file rules
can reject more input than the runtime accepts. Pass-through commands are limited to 96 bytes, based on the
[published Connect configuration](https://github.com/Ultimaker/UltimakerMarlin/blob/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin/Configuration_adv.h).
The heater target ceilings come from
[Deneb's existing command constants](../../common/print/gcode_command.h).
This is a syntax and command policy check. There is no simulation of
motion, temperatures, coordinate modes, feed rates or material limits.

## Host evidence

The [synthetic fixture](../../printsvc/tests/test_slicer_preflight.sh)
passed in the Debug host suite and under Clang AddressSanitizer and
UndefinedBehaviorSanitizer. It covers the positive subset, all five
collisions, raw retracts, private commands, rejected waits and malformed
fields. It checks exact line numbers through CRLF, long records, embedded
NUL, comments and an unterminated final line. It also verifies input
preservation, redaction, empty input and rejection of symlinks and FIFOs.

No hardware test is required to exercise this offline tool. A released
profile still needs versioned exports, real generated files, a reviewed
start and end sequence, enforcement before job admission, and separately
authorized printer testing. The public source and installed controller
binary have not been shown equivalent by these tests.
