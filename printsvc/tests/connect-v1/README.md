# Connect v1 host contract

These tab-separated fixtures describe the current Connect protocol for
offline comparison. Version 1 targets the published [Connect source at
acb22046c69a](https://github.com/Ultimaker/UltimakerMarlin/tree/acb22046c69a50b8266d9cb047b0bdde217ec7a2/Marlin)
and the [dated comparison with Marlin 2.1.2.8](../../../docs/evidence/MARLIN_COMMAND_PROTOCOL_AUDIT.md).
The version names the test data. A controller does not negotiate this version.

## Tables

- [commands.tsv](commands.tsv) records one identifier per row. The parameter
  column lists recognized letters with exact case. Order does not constrain
  the input. A dash means no lettered parameters are specified here.
  `existing` and `added` refer to the Connect dispatcher. `removed` and
  `disabled` have no active handler in this configuration. `stub` marks an
  empty handler and `host` marks a Deneb operation. A response name identifies
  output in addition to the normal ACK, or a host operation. The table grants
  no permission to execute commands. In particular, entries include private
  machine controls and disabled handlers.
- [responses.tsv](responses.tsv) contains synthetic parser inputs. The
  `host_result` column names the expected check. `unparsed` documents a
  current gap or deliberately ignored output. When adding support, change
  the expectation and verify each field in the host test.
- [stops.tsv](stops.tsv) binds stop IDs to their source names, simplified
  error samples and current host categories. Reason 12 emits no normal
  controller error line. The second extruder cases are source definitions
  outside the single-extruder build. The serial text does not carry the
  numerical ID in these samples.
- [packets.tsv](packets.tsv) gives fixed hexadecimal frames and reply text
  without line endings. Each independent vector uses the specified sequence
  and a reply advertising 15 available planner slots. Packet bytes are test
  data. Never feed these files to a serial device.

## Wire format

The two `FF` bytes precede a sequence in 0..254, a byte count and printable
ASCII. The published receiver uses a 96-byte command limit. CRC16-CCITT
starts at `FFFF`, uses polynomial `1021`, covers sequence, length and payload
and is stored high byte first. The controller replies with `o` for an ACK,
`r` for a resend request or `q` for a capacity update. Two uppercase hex
digits each encode the sequence, free slots and CRC8. CRC8 starts at zero
and uses polynomial `07` over the first five ASCII bytes. A capacity update
uses sequence zero and cannot acknowledge a command.

## Verification

After building with `BUILD_HOST_STUB=ON`, run all three offline checks.

```sh
ctest --test-dir build/ci-printsvc --output-on-failure -R '^deneb-connect-'
```

- `deneb-connect-inventory` compares additions, conflicts and the six
  parameter lists spelled out in the dated audit. Other letters (including
  PID `I` and `i`) and response labels use hand-entered expectations.
- `deneb-connect-contract-tests` runs the host encoder, parser and rewrites
  against synthetic data.
- `deneb-connect-mutations` verifies that both tests accept the original
  files and reject targeted changes to temporary copies.

The [host record](../../../docs/evidence/CONNECT_CONTRACT_2026-12-11.md)
separates these tests from the manual source comparison.
