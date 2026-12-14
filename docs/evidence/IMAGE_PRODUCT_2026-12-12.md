# Step 5 development image and update checks

2026-12-12 · **SOURCE + HOST**. All checks used local files. Neither a
release nor an installed update was produced. The printer was off.

## Signed development package

[Prepare](../../tools/prepare-image-update.sh) and
[check](../../tools/check-image-update.sh) use the
[original framing](IMAGE_UPDATE_FORMAT_2026-12-11.md) with marker
`DENEB002`. This supersedes the first rehearsal. Both enforce the
printer layout. The checker authenticates the entire signed region with
a separately supplied Ed25519 key before interpreting the metadata or
reading the filesystem. It reconstructs the exact compact, sorted JSON
object including its final newline. Extra fields, alternate encodings,
duplicate keys and the earlier marker fail.

The new `controller_sha256` field must match the digest pinned in the
[stock controller notice](../../motion-controller/stock/README.md).
The checker reads only the packaged controller file from the candidate
SquashFS with a memory, time and output limit and checks its SHA-256.
The version paired with those bytes is `2022.4.4`, from the
[package date](../../image/packages/deneb-controller-firmware/Makefile).
This is a Deneb package identifier. It cannot identify the controller
running on a printer. Unknown installed builds still need identification
before any update. A new controller build needs review of both the date
and the digest.

Run `bash tools/check-image-update-selftest.sh` with OpenSSL 3, jq and
the distribution's squashfs-tools on the build host. It passed with
a temporary key, a synthetic kernel and a real compressed filesystem.
Checks covered independent version ordering, signed content changes,
a missing controller, a false controller version, duplicate fields,
wrong boards and unsigned inputs. No key is provisioned by CI.

## Development inventory

[The inventory tool](../../image/inventory.sh) takes the local build
directory and a new output directory. The image workflow keeps that
directory in a separate short-lived artifact. It includes an SPDX 2.3
package inventory, the license texts in this repository, source revision
links, controller notice and checksums. The build identifier is the SHA-256
of `build.json`. It binds the source revisions, Deneb source archive, configuration, manifest,
RAM image, optional install candidate and projected installed-package
metadata in `packages.json`, including architecture and license labels.
Machine paths and timing are excluded. The SPDX creation
timestamp uses the source commit time for reproducibility.

The [self-test](../../image/inventory-selftest.sh) passed with different
build times, changed image bytes and a duplicate package. On the retained
`961ed38` build the inventory contained 100 installed packages plus the
image. This is package-level metadata. The manifest supplies no package
license conclusions. Complete source and license accounting remains
open, including the controller source gap. The development channel
explicitly marks installation and rollback unavailable.

### Host check on 2026-12-13

The OpenWrt SDK's APK 3.0.5 queried an isolated installed database offline.
`inventory.sh --collect` returned `fixture` version `1-r1`, architecture
`noarch` and license `MIT`. A manifest naming version `2-r1` was rejected.
The inventory self-test passed with exact SPDX architecture comments and
rejected changed architecture or license values under the original build
checksum. Recomputing the checksum for each change produced a distinct
SPDX document namespace.

### Host check on 2026-12-14

The inventory self-test staged Deneb files in a temporary Git repository
with a small LVGL fixture. After advancing the checkout it compared the
package inputs and archived application, recipe, patch, artwork and notice
files with the earlier revision. A commit outside that history was refused.
Reordering packages and changing
build time produced identical archives. The tool rejected stale checksums,
dirty build metadata and conflicting OpenWrt, feed and LVGL revisions.
The archive excludes the controller HEX, LVGL and upstream downloads.

The local build checks rejected an untracked application source and
staged, unstaged and untracked changes in the LVGL fixture. After adding
the application file to Git, staging included its latest working copy
and omitted an ignored object file. The same checks covered a new
package recipe, its subsequent edits and an ignored makefile. The
self-test also checked both workflow filters against the archive path
list. A newer commit with a changed archive helper failed before the
helper ran or an inventory was published. Restoring the matching helper
allowed the older build's inventory to succeed.

## Remaining gates

**BLOCKED** for an installed updater. The USB page only identifies
candidates. A match grants no authority to install. Still required are
recovery and initial installation proof, release trust anchors and key
rotation, an interrupted-update and rollback test, and a versioned
state migration. An in-place upgrade must retain the root password,
Dropbear preference and host keys, network settings, Web visibility,
pairing and authentication state, TLS identity, card receipt, setup
marker and user data. Check this on a disposable installation across
a restart and an interrupted update. Never restore these settings
during a clean install or a factory reset. The card needs its own
preservation test, including unrelated files.

No scheduled or public release is enabled. Hardware acceptance of
setup, card handling, reset, HTTPS resource use and the SSH controls
remains open. The RAM monitor cannot perform those operations.
