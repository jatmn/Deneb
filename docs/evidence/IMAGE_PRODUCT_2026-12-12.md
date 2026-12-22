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

### Source records and kernel identity on 2026-12-14

Status: **HOST** and **SOURCE** only. No OpenWrt build ran locally and
nothing was published.

The CI artifacts of `e0fe884` and `6fef9f6` were inspected offline. Both
initramfs APK databases list 100 packages, each with a license field and an
origin. Every origin maps to an OpenWrt recipe under `package/`, a feed
recipe or a Deneb recipe. OpenWrt 25.12.6 writes feed origins as
`feeds/packages/feeds/packages/PATH`. Its CycloneDX option
(`CONFIG_JSON_CYCLONEDX_SBOM`, off in this build) records names, versions,
split license words and CPE identifiers. It has no source location or
archive hash, and it adds a random serial number and the current time, so
Deneb does not use it.

The kernels of both builds contain `Linux version 6.12.112
(runner@ip-10-0-129-94)` and `(runner@ip-10-0-142-50)`. The kernel
timestamp comes from the OpenWrt revision and was the same in both.
`CONFIG_KERNEL_BUILD_USER` and `CONFIG_KERNEL_BUILD_DOMAIN` were empty, so
Linux recorded the runner's user and host name. The build now sets
OpenWrt's buildbot values `builder` and `buildhost` and fails unless the
shipped kernel names `builder@buildhost`. The check rejected the
`e0fe884` image and accepted a copy with the banner replaced.

`/etc/apk/keys/public-key.pem` differs between the two images: OpenWrt
makes a new package signing key for each build and `base-files` installs
its public half. The RAM image hash, and with it the build identifier in
`build.json`, therefore still changes between builds of one commit. The
Deneb version string is the 12-character commit, and the remaining
inventory files take no time, host or path. Two builds of the same commit
have not been compared. A
[later change](VERSION_IDENTITY_2026-12-14.md#two-runners-without-the-build-key)
keeps that key out of the image.

The first CI image build of this change failed on `fstools`. OpenWrt's
package scan names git snapshots with the full commit
(`fstools-2026.05.23~16718b6e3c0f….tar.zst`), because `version_abbrev` in
`rules.mk` does not shorten during the scan. The download uses the
8-character form (`fstools-2026.05.23~16718b6e.tar.zst`). The build no
longer reads the scan. It asks each recipe for `PKG_SOURCE`, `PKG_HASH`
and `PKG_MIRROR_HASH` (or `LINUX_SOURCE` and `LINUX_KERNEL_HASH`) through
OpenWrt's `var.NAME` target, and requires the archive to match the pinned
hash. In a checkout of the pinned OpenWrt revision, with the `e0fe884`
configuration and Deneb recipes, those queries resolved all 98 installed
OpenWrt and Deneb packages in 7 seconds. Their archives include 20 git
snapshots. The two feed packages were not part of that check.

CI run 49458959479 then built `18fea47` (merge revision `30a95e3`) and
wrote source records for all 100 installed packages. Run offline on that
artifact, the inventory now lists for each Deneb package the paths its
recipe takes from `deneb-src`. For example, `deneb-ui` lists `common` and
`ui`. `deneb-controller-firmware` lists its notice and
`LICENSES/GPL-3.0-or-later.txt` as sources and names the HEX separately
as stock controller firmware built by UltiMaker.

[The inventory self-test](../../image/inventory-selftest.sh) passed with
synthetic recipes that answer the same query, archives, a feed link and
Git checkouts of the OpenWrt tree and the feed. It checked records for
OpenWrt, git snapshot, feed, Deneb, controller firmware, kernel, C
library and compiler runtime packages, change flags for an edited feed
recipe and an added kernel file, the SPDX locators and notes, the Deneb
paths read from recipes, and the `SOURCES.txt` lines. It rejected a
missing or empty license, a missing, private, parent or unknown origin,
an absent or broken recipe, an unknown toolchain package, a missing,
linked or changed archive, an unpinned snapshot, a moved feed link, a
missing `sources.json`, a missing Deneb recipe and records with a
missing recipe or change flag, an archive without a digest, an extra or
missing package or an extra field.

### Licence notices and corresponding source on 2026-12-14

Status: **HOST** only. Local builds of the RAM profile ran on Linux.
Nothing was published and no printer was used.

[notices.sh](../../image/notices.sh) ran offline on the 100 packages of
the CI artifact of `1c6f9ad` with the archives they record. It took
8.6 seconds. Their labels use 14 words. The map gives each a text from
`LICENSES/` or from the `LICENSES/` folder of the kernel archive. The C
library is labelled GPL-2.0 by OpenWrt but is musl, which is MIT, so the
map adds MIT and its notice. The bundle of the local build below holds 11
license texts, the GCC runtime library exception among them, and 18
notice files for the 35 packages under BSD, ISC, MIT or Apache-2.0 terms.
`deneb-ui` carries the license files of LVGL and its bundled libraries.

A local build of the working tree on `319359d` then built the RAM image
with the bundle in `/usr/share/doc/deneb/`. Collecting the packages and
writing the bundle took 15 seconds, and the second `make world` that
installs it took 69 seconds. The second pass installed the same packages,
and the rootfs held exactly the generated bundle. The policy, Python and
RAM-boot checks passed.

| Measure | Bytes |
| --- | ---: |
| Bundle, uncompressed | 256,272 |
| Bundle, `notices.tar.gz` in the image artifact | 69,272 |
| Bundle, tar with xz -9e | 43,488 |
| SquashFS growth with OpenWrt's xz options and 256 KiB blocks | 46,855 |
| RAM image, this build | 10,595,585 |
| RAM image, CI build of `1c6f9ad` | 10,564,545 |

The image compresses the bundle already, so the build does not compress
it again. Its GPL-3.0 text is the same file as
`/usr/share/deneb/LICENSES/GPL-3.0-or-later.txt`, which SquashFS stores
once. The 31,040-byte RAM image difference also includes the dirty-tree
version strings.

A clean build of `5b8ec6d` in the same tree then rebuilt the image with
the same result. Its bundle took 16 seconds and the second pass 49
seconds, and it grew the SquashFS by 46,911 bytes. From that build and its
inventory, [corresponding-source.sh](../../image/corresponding-source.sh)
assembled the corresponding source in 9.4 seconds. It holds 379,280,570
bytes, of which 332 MiB are the 38 upstream archives. Linux (142 MiB), GCC
(91 MiB, for the compiler runtime libraries) and U-Boot (33 MiB, for
`uboot-envtools`) are the largest. The Git archives of the OpenWrt tree,
the packages feed, LVGL and Deneb add 11, 14, 4 and 1.3 MB. The archives
are compressed already, so the workflow uploads the artifact without
compressing it again.

The review of the change kept copyright lines that also name a license,
and read `libzmq-nc` as MPL-2.0 only. Run on the packages of that clean
build, the bundle then held 256,523 bytes and three more copyright lines,
and the offer no longer counted `libzmq-nc` among the GPL packages.


[The notices self-test](../../image/notices-selftest.sh) passed with
synthetic archives, a kernel archive, recipes and Git trees. It checked
the index lines, the stripped kernel license header, top-level license
files, copyright lines, `paths` and `adds` entries, the offer and
reproducible output. It rejected an unknown or filtered label word, a
missing or empty Deneb text, a missing kernel text, a notice license
without a copyright line in an archive, a recipe or Deneb paths, a missing
recipe or path, an unknown map entry, a changed, missing or linked
archive, disagreeing records and an existing destination. Every Deneb
text the real map names exists. The corresponding-source part rejected a
changed or missing archive, a changed build output and another feed
revision. [The policy self-test](../../image/check-image-policy-selftest.sh)
rejected a rootfs without the index, with a package missing or at another
version, with a missing notice file, and with an offer that does not route
the stock controller firmware to its notice.

The touchscreen and Web settings do not show the notices yet. The Web
server denies `.txt` files and has no alias for `/usr/share/doc`, so a
route needs its own change. That stays a follow-up.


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
