# Installed firmware packaging rehearsal

**HOST · 2026-12-14 · Steps 4 and 5.** The [full installed-layout build](https://github.com/jatmn/Deneb/actions/runs/49432480632/job/152160880523)
at `5a45b69` passed the [installed profile checks](../../image/README.md#rehearse-the-full-firmware-layout).
The [validation record](https://github.com/jatmn/Deneb/pull/249)
reports the following sizes.

| Output | Bytes |
| --- | ---: |
| Audited firmware | 6,553,883 |
| Signed update | 6,554,171 |
| Verification-only first-install archive | 6,563,840 |

Both packages contained the exact audited firmware. The host verified
both signatures, rebuilt the first-install archive independently and
checked a settings backup and restore. The rehearsal used a temporary
key and test version. The sizes apply only to this build.

The workflow kept the installed image private. The device tree retained
read-only flash partitions. Neither printer menu ran, and no printer
authenticated or installed a package. The [stock console check](FIRST_INSTALL_2026-12-13.md)
used a different candidate. Boot from flash, persistence, controller
verification on the installed system and both recovery routes remain open.
