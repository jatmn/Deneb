# Step 4 — single-file transport rehearsal

2026-12-11 · **SOURCE + HOST**. Actual install, wipe, recovery from
interruption and both screen tests are **BLOCKED**. No installable
artifact is produced or published.

The [original builder](../../tools/build-get-started.sh) makes a plain
tar with an executable root-level update script. The stock screen used
an `.img` name. The [old Deneb screen](../../ui/src/screens/screen_update.c)
filters on `.deneb` and invokes the extracted script by path. The
[rehearsal](../../tools/rehearse-install.sh) creates one temporary tar,
checks its member list, extracts in private scratch, and runs only its
own fixed checksum stub. It renames the same archive and repeats.
The stub verifies its data from its own directory, refuses tampering
and always stops before install. No migration or second-stage package
is included. This is a candidate transport for the first install only.
Only the tar layout and script invocation follow the old builder here.
The stub, manifest and member list differ. Deriving the real first-install
package from that builder remains open and requires both screen tests.

## Measurements

The [upstream Omega2+ sysupgrade](OPENWRT_6.12_TARGET_PROBE_2026-12-09.md)
matched the recorded SHA-256. The printer previously accepted that
file in verify-only mode. On the host, the 6,160,661-byte image passed
the uImage header and kernel CRCs, load and entry address checks,
SquashFS 4 framing at offset `0x206873`, partition bound and OpenWrt
metadata CRC. The [layout checker](../../tools/check-install-layout.sh)
then **rejected** its generic board profile. The limit of `0x1f30000`
includes metadata and leaves the user partition at `0x1f80000` untouched
in the arithmetic.

Run `bash tools/rehearse-install-selftest.sh` with GNU tools and jq.
A synthetic header, fake kernel and filesystem superblock exercised both
names and corrupt-copy rejection. The negative cases also cover both
header and data corruption, a bad metadata CRC, a generic board, an
oversize filesystem and an overrun of the partition. These checks do
not authenticate an image, decode a kernel, mount a filesystem, check
the embedded device tree or establish bootability.

## Before enabling installation

Prove [stock recovery](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md) and the
controller recovery path first. Validate the actual MTD map and bootloader
on the supervised unit. Only then build printer sysupgrade output and
check its embedded device tree, image policy, signed identity, exact
extent, available scratch space and compatibility on both systems.
Require a separate owner decision for each write. Prove a clean wipe
without importing old settings or jobs, boot, protected-region integrity,
interrupted install and recovery on hardware. Retain the old builder
until that proof exists.
