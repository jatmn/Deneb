# Step 5 — signed image format and independent upgrade decisions

2026-12-11 · **SOURCE + HOST**. This is a candidate format for review.
There is no signing service, release key, publisher or installed updater.
Nothing in these checks accesses a device. The Deneb image build selects
an [unavailable screen](../../ui/src/screens/screen_image_maintenance.c)
instead of linking the legacy archive executor and firstboot reset.

## Host contract

[The checker](../../tools/check-image-update.sh) snapshots at most the
firmware partition size plus one byte. The one known official stock
archive is identified by its exact length and SHA-256 and stops for the
separate return-to-stock flow. A different file needs an externally
trusted public key and a valid Ed25519 signature. Raw Omega2+ firmware
and historical update packages fail. No embedded script is executed.

| Field | Encoding |
| --- | --- |
| Candidate sysupgrade | Printer [framing checks](INSTALL_REHEARSAL_2026-12-11.md) including the inner fwtool information record |
| Metadata | Up to 4,096 bytes of JSON with board, firmware offset and size, OS and controller versions |
| Metadata size | Eight ASCII decimal digits |
| Format marker | ASCII `DENEB001` |
| Signature | 64 bytes, Ed25519 over all preceding bytes |

The installer must verify before parsing metadata. The host rehearsal
also checks the inner and outer board and the partition bound including
the trailer. It compares three decimal components numerically and rejects
malformed or unbounded components. It recommends upgrading only the older
component. If two components cannot be updated independently, the eventual
installer must reject the combination instead of downgrading either one.

## Checks and limits

`bash tools/check-image-update-selftest.sh` uses OpenSSL 3 and a temporary
key. It exercises a synthetic payload, a change from 1.9.9 to 1.10.0,
independent keep and upgrade decisions, a modified signed byte, unsigned
raw and tar inputs, a leading zero and wrong inner and outer boards.
A separate offline check recognized the pinned UltiMaker download and
stopped. No key or image is retained by the test.

**BLOCKED** until the earlier installation and recovery proofs. Verify
trailer handling by both the bootloader and the installed verifier, select
and provision release trust anchors, bind the carried controller content
to its version, cover key rotation, rollback and interrupted updates,
and measure memory on the printer. An authenticated wrapper cannot
establish that its contents are bootable. Release channels, SBOM and
source offers, settings migration, reset confirmation and preservation of
unrelated card files still need implementation and acceptance. No
publishing job is enabled.
