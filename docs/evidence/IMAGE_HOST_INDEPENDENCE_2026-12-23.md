# Same commit, same image — why two machines built different bytes

**HOST · 2026-12-23.** A local build and a workflow build of one commit
used to give images of the same size with different bytes
([issue 681](https://github.com/jatmn/Deneb/issues/681), first seen in
the [install path record](INSTALL_PATH_2026-12-22.md#builds)). This
record names the three causes, the fix for each, and the comparison
after the fixes: the two machines now build the same bytes, for the
RAM-boot image and for the installable image.

Nothing here ran on a printer. No image from these builds was started,
installed or written to flash.

## The two machines

| | Local | Workflow |
| --- | --- | --- |
| System | Debian 13, x86-64 | GitHub's Ubuntu 24.04 runner, x86-64 |
| umask of the caller | 002 | 022 |
| Work directory | under the builder's home directory | `/home/runner/work/_temp/openwrt-build` |
| Host tools and compiler | built from source in each build | restored from the workflow's cache of an earlier run |
| Parallel jobs | 16 | 4 |

Every local build named here started from an empty work directory
(`--clean`). `DENEB_RELEASE_VERSION` and `DENEB_UPDATE_KEY` were not
set on either machine, and no build used `--release-check`.

## Before the fix

Three builds of `d9e42c50`, default profile (the RAM-boot image):

| Build | Image size | Image SHA-256 |
| --- | --- | --- |
| Local | 10,671,585 bytes | `5d72569b28a02be91a3febe5fb8f694069c3f4957bff016ebd6bc18614d643a1` |
| [Workflow run 51207157492](https://github.com/jatmn/Deneb/actions/runs/51207157492), on the push | 10,671,201 bytes | `385cadf39c0d5386fe64ac8f38f2d904c5a9d1b287acb182bde5cc8cdd72a050` |
| [Workflow run 51207364537](https://github.com/jatmn/Deneb/actions/runs/51207364537), started by hand | 10,671,201 bytes | `385cadf39c0d5386fe64ac8f38f2d904c5a9d1b287acb182bde5cc8cdd72a050` |

The workflow agreed with itself. Only the local build differed.

The image is a kernel with a root filesystem archive inside it and the
device tree after it. Both archives were taken out of the images and
compared entry by entry. Each had 849 entries in the same order.

- **182 entries differed only in their mode**, each by the write bit for
  the group. The local image had it; the workflow image did not.
- **Three files differed in content:**
  `usr/lib/libstdc++.so.6.0.33` (same size, 426,119 bytes differ), and
  the package database files `lib/apk/db/installed` and
  `lib/apk/db/scripts.tar.gz`, which record the modes and the hash of
  the files above.

## Cause 1 — the caller's umask

git gives a checkout the file modes the umask allows. OpenWrt copies
some files of its own checkout into the root filesystem as they are, and
creates directories there with `mkdir`. Under umask 002 these are
writable by their group; under umask 022 they are not.

Fix: `image/build.sh` sets umask 022 before it does anything else.

A clean Deneb checkout was never part of this. The build takes Deneb's
own files from a Git export with fixed modes, not from the working tree.
A checkout with uncommitted changes is staged from the working tree, so
`build.sh` and `stage-packages.sh` now set the modes of what they stage.

## Cause 2 — the build directory in `libstdc++`

`libstdc++` uses `__FILE__` in its assertion messages, so the library
held the absolute path of the build tree seven times. OpenWrt maps that
path away for packages and for the kernel, but not for the libraries
that GCC builds for the target.

Fix: patch `009-gcc-target-libs-no-build-path.patch` adds the same
mapping to the flags GCC uses for its target libraries.

## Cause 3 — the build directory in the kernel's vDSO

With causes 1 and 2 fixed, a local build and
[workflow run 51219171523](https://github.com/jatmn/Deneb/actions/runs/51219171523)
of `d25204da` were compared:

| Build | Image size | Image SHA-256 |
| --- | --- | --- |
| Local | 10,671,169 bytes | `2c809a854beae5ca611bc89c634167cf39de0dd3bec6173d14bf41d97276cbe1` |
| Workflow | 10,671,169 bytes | `73e6083857a19bf379afb13ebd1e857fb09dee411abedc5c3af1267424d1fe7d` |

The root filesystem archives were identical, and so were the device
trees. The images differed in **20 bytes**, at offsets 5,829,296 to
5,829,315. They are the build ID of the kernel's vDSO, the small library
the kernel maps into every program. It is the only build ID in the
image.

The kernel compiles the MIPS vDSO with debug information and links it
with a build ID, which is a hash over the unstripped file. The debug
information named the kernel's build directory. The stripped vDSO that
goes into the kernel keeps the build ID.

Fix: patch `010-mips-vdso-no-build-path.patch` adds a kernel patch that
maps the kernel's source and build directories to `.` for the vDSO's
objects. Checked in a kernel tree before and after: the vDSO's objects
and the unstripped vDSO no longer hold the path, and the stripped vDSO
differs from the earlier one in exactly the 20 bytes of its build ID
(offsets 688 to 707 of 3,584). Its code is unchanged.

Three other ways were tried and dropped. OpenWrt's
`CONFIG_REPRODUCIBLE_DEBUG_INFO` does not reach the vDSO's assembly
objects. Turning the kernel's debug information off is undone by the
kernel's own configuration. Building the vDSO without debug information
changes its machine code.

## After the fix

### RAM-boot image, `bc79cd7d`

| Build | Image size | Image SHA-256 |
| --- | --- | --- |
| Local, umask 002, empty work directory | 10,671,361 bytes | `5fd2cbd56b621a4b0490c54990a3bef85dd9cfa138d2bf4df38fe56539690ac7` |
| [Workflow run 51227999145](https://github.com/jatmn/Deneb/actions/runs/51227999145) | 10,671,361 bytes | `5fd2cbd56b621a4b0490c54990a3bef85dd9cfa138d2bf4df38fe56539690ac7` |

`cmp` reports no differing byte. The manifest, `packages.json`,
`sources.json`, `openwrt.config`, `build-info.json` and the licence
notices archive are also identical.

### Installable image, `afc8c8af`

This is the profile whose image would be written to a printer
(`--install-image`). The workflow keeps no file from this profile, so
the comparison is between the SHA-256 that each build prints.

| Build | Image size | Image SHA-256 |
| --- | --- | --- |
| Local, umask 002, empty work directory | 6,750,491 bytes | `6f86c36373971935c778986215214da3943b2379f890334aef50c3a2a5c422ab` |
| Local again, umask 022, an empty work directory at another path | 6,750,491 bytes | `6f86c36373971935c778986215214da3943b2379f890334aef50c3a2a5c422ab` |
| [Workflow run 51234932135](https://github.com/jatmn/Deneb/actions/runs/51234932135) | 6,750,491 bytes | `6f86c36373971935c778986215214da3943b2379f890334aef50c3a2a5c422ab` |

The two local builds answer the issue's question whether one machine
agrees with itself. `cmp` finds no differing byte between their images.
Their other output files are identical too, except `build-metadata.txt`
with the stage times and `SHA256SUMS`, which lists it.

All three builds also made the two packages from that image and removed
them again. Their digests agree as well: the verification package
`0ada026d89055fc7039f4c9850f6283b7c6a34649aceab23798d0e38c7792e05` and
the install package
`2dce20734144186aa428d110d7b681f56dea7a75cbbff5723412b8d87dcfe7e9`,
6,768,640 bytes each. These are test builds: the image trusts the
test-only update key.

One commit earlier, at `3616538e`,
[workflow run 51231652113](https://github.com/jatmn/Deneb/actions/runs/51231652113)
printed `bb2d8414840d8c152cfc7b49192733367c64fea10437ab6d853ae6a9db29375e`.
The local build of that commit wrote an image with the same digest and
then stopped in a later check, because the command that started it left
the squashfs tools off the path. It is not counted as a finished build.

## What the build checks now

`image/check-build-host.sh` runs in every build, after the image policy
check. It fails the build when

- a file or directory in the finished root filesystem is writable by its
  group or by everyone (a directory with the sticky bit is exempt; the
  image has none);
- a file in the root filesystem holds the path of the work directory or
  of the checkout;
- the kernel's unstripped vDSO holds one of those paths.

Run on the local root filesystem of `d9e42c50` it reports 183 findings:
the 182 modes and `libstdc++`. Run on the unstripped vDSO of a kernel
built without patch `010` it reports the build path. Its self-test
covers each kind of finding, and a mutant of each rule is caught.

A work directory keeps its host tools and compiler between builds, and
OpenWrt does not build them again when a patch changes them. `build.sh`
now records what they were built from and refuses a work directory whose
record is missing or different, with the advice to use `--clean`.
Without this, a work directory from before patch `009` would keep the
old `libstdc++`.

That check could not be reached before. A second build in a used work
directory stopped while it applied the patches: three of them create a
kernel patch file, and `patch` refuses to create a file that exists. The
build now removes what an earlier build left untracked before it applies
the patches. Tried at `afc8c8af` in the work directory of the `d9e42c50`
build: all ten patches applied, and the build then stopped at the
record check and asked for `--clean`, as it should for tools made before
the record existed. A complete second build in a used work directory was
not run. The installable profile refuses a used work directory in any
case.

## Limits

- **Two machines, one architecture.** Both are x86-64 Linux. Another
  distribution, another host compiler or another architecture is not
  covered. The check catches the three known causes, not unknown ones.
- **Same inputs only.** The image holds its version, which names the
  commit. Two commits give two images. So do two profile options, a
  build with `--release-check` and one without, two values of
  `DENEB_RELEASE_VERSION` or two update keys (`DENEB_UPDATE_KEY`). A
  workflow build of a pull request builds GitHub's merge commit, not the
  branch head, so it does not match a local build of the head; start the
  workflow by hand on the branch to compare. The
  [image guide](../../image/README.md#same-commit-same-image) lists what
  to keep the same.
- **Empty work directories only.** Every compared build started from
  one. A build in a used work directory has not been compared.
- **Two files beside the image still differ.** `kernel.config` and
  `build-metadata.txt` in the output directory name the build directory,
  the builder's user number, the host's Rust compiler version and the
  time each stage took. `SHA256SUMS` lists them, so it differs too. None
  of this is in the image.
- **A build from a checkout with changes** reports a `.dirty` test
  version and is not a build to compare or install.
- **Not started on a printer.** Patches `009` and `010` change bytes of
  `libstdc++` and of the kernel image. No image with them has been
  RAM-booted. The next approved RAM boot covers that.
