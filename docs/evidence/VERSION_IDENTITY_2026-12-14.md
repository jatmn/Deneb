# Image version identity

**SOURCE + HOST · 2026-12-14 · Roadmap Phase 4 item 8.** One build input
now names the image version, and every place that reports or compares a
version gets the same string. The original tests used host fixtures.
The follow-up below inspects one CI development image. Neither run used
a printer. On 2026-12-17 two pairs of clean builds were
[compared](#two-runner-build-comparison), and a wired RAM preview
[showed the version on one printer](#printer-check) (**TARGET**). On
2026-12-22 two builds on separate runners
[gave the same image](#two-runners-without-the-build-key). No
release was tagged, signed with a release key or published.

## Before this change

| Place | Version it carried |
| --- | --- |
| Image programs (About screen, Web API) | The 12-digit commit from `image/stage-packages.sh` |
| Host builds | `git describe --tags --always --dirty`: a tag such as `1.2.3` on a clean checkout looked like a release |
| `/etc` in the image | No version file |
| Signed update metadata | Any version given to `tools/prepare-image-update.sh`, unrelated to the image |
| `build-metadata.txt`, `build.json`, SPDX | The commit only |

The touchscreen install flow (#320) and the Check for update parser
(#323) compare `MAJOR.MINOR.PATCH`. With a commit as the installed
version both can only answer that the build cannot be compared.

## Source

[`image/version.sh`](../../image/version.sh) owns the rules.

| Rule | Choice |
| --- | --- |
| Build input | `DENEB_RELEASE_VERSION`, read by `image/build.sh` only |
| Release grammar | `MAJOR.MINOR.PATCH`, each part `0` or one to six digits without a leading zero, the grammar of `install_file_version_valid()`; `0.0.0` is not a release |
| Refused before the build starts | Any other value, and a release version on a checkout with changes |
| Test build (input unset or empty) | `0.0.0-test+` and the first 12 commit digits, `.dirty` for a checkout with changes |
| Signed metadata version | A release signs as itself. A test build signs as `0.0.0` |
| Host builds without `-DGIT_VERSION` | The same test name, from [`common/deneb_version.cmake`](../../common/deneb_version.cmake). Git tags are not read |

The test name fails the release grammar, so `install_file_version_compare`
(#320) and `deneb_release_parse` (#323) cannot order it. It cannot compare
as newer than any release. Its signed form, `0.0.0`, is older than every
release because a release cannot be `0.0.0`.

The string reaches each place this way:

| Place | Path |
| --- | --- |
| About screen, `GET /api/v1/deneb/version`, `GET /api/v1/system/firmware` | `deneb-src/version` → `-DGIT_VERSION` → `DENEB_VERSION` |
| `/etc/deneb/version` | Copied from `deneb-src/version` into the root filesystem overlay |
| Signed metadata | `prepare-image-update.sh` reads `/etc/deneb/version` from the SquashFS and signs only its version. `check-image-update.sh` refuses a package whose signed `os` differs. `check-install-candidate.sh` signs a candidate with the version it reports |
| `build-metadata.txt` | `deneb_version=` |
| `build-info.json` | New build output, below |
| Inventory | `version` and `sha256.build_info` in `build.json`, the image package's `versionInfo` in `packages.spdx.json` (it held the commit), a `Deneb version` line in `SOURCES.txt`, and `build-info.json` itself |
| Corresponding source | `build-info.json`, checked against the inventory checksum and the recorded Deneb commit, and the version in `README.txt` |

After the policy checks, `image/build.sh` fails unless `/etc/deneb/version`
holds exactly the build's version and a newline, `deneb-ui`, `deneb-api`
and `deneb-dfsvc` each hold it as one NUL-terminated string, and none holds
another test name. These are the image programs whose source uses
`DENEB_VERSION`. The print service and `deneb-mdns` define it but do not
use it, and the test fails if that changes.

## Version identity record

`build-info.json` holds the version, whether it is a release, the Deneb
commit, the OpenWrt tag, commit and packages feed commit, and a source date
epoch. The keys are in `jq -cS` order with no spaces. A test build of
`319359d` writes 277 bytes:

```json
{"commit":"319359d207d39930c29ae8d46d5d53acbd42316b","openwrt":{"commit":"64900e756efa667774214f9c6b17c113222e01f7","packages_feed":"093d551675b1119a06ef224d419905e8d6b2af1a","tag":"v25.12.6"},"release":false,"source_date_epoch":1700000000,"version":"0.0.0-test+319359d207d3"}
```

The epoch here is the fixture value. The pinned OpenWrt tree supplies the
image epoch in `version.date`. OpenWrt also runs
`scripts/get_source_date_epoch.sh` for individual packages, which can have
their own source dates.

The inventory renders the record again from the build's pinned revisions,
the metadata version and the record's own epoch, and refuses any other
bytes. The SPDX tool name moved to `deneb-inventory-5` because the image
package's `versionInfo` changed meaning.

## Checks

Run on a Debian host with squashfs-tools 4.6.1, OpenSSL 3 and GCC.

| Check | Result |
| --- | --- |
| `bash tools/image-version-selftest.sh` | Passed: 8 releases accepted; 27 malformed, 8 leading-zero and 8 overflow values and `0.0.0` refused, in the C and C.UTF-8 locales. The C metadata rule agrees on all of them except `0.0.0`, which it accepts as the signed form of a test build |
| The same test: test names and `0.0.0` | `0.0.0` stays older than every accepted release in the C version rule. Test names cannot be ordered |
| The same test: determinism | Two runs under different time zones, locales, umasks and directories wrote identical bytes, equal to a fixed expected record and to its `jq -cS` form. Eighteen inconsistent identities were refused |
| The same test: root filesystem | Refused a missing, symlinked or malformed version file, a different version, a version only inside a longer string, and a stray test name |
| The same test: host builds | `common/deneb_version.cmake` named a clean and a dirty commit exactly as `image/version.sh` does, ignored an annotated release tag, passed explicit versions through and refused a quote |
| The same test: signed metadata | `prepare-image-update.sh` signed only the image's version, refused four others and images without or with an invalid version file. `check-image-update.sh` refused a hand-signed package naming 1.2.4 for an image reporting 1.2.3 |
| Sixteen mutants of the rules and tools | All sixteen failed the test, including allowing leading zeros, seven digits or `0.0.0`, ignoring the input or the clean-checkout rule, a time in the record, signing test builds as `0.0.1`, a substring match in programs, removing either signing check, leaving `deneb-dfsvc` out of the program check, and four changes to `deneb_version.cmake`: an 11-digit commit, a `-dirty` suffix, a `dev` name and Git tags |
| `bash image/inventory-selftest.sh` | Passed, with build-info copied, checksummed and named in `build.json`, SPDX and `SOURCES.txt`, a release run naming 1.2.3, and 15 refusals of missing or altered records and metadata versions |
| `bash image/notices-selftest.sh` | Passed. The corresponding source carries `build-info.json` and names 1.2.3 in `README.txt`, and refused a record of another build and one the inventory did not checksum |
| `bash tools/check-image-update-selftest.sh`, `bash tools/first-install-selftest.sh` | Passed with version files in their synthetic images |
| UI and Web host builds and `ctest` (25 and 19 tests), print service `ctest` (24 tests) | Passed. The UI and API binaries carry `0.0.0-test+319359d207d3.dirty` as one string |
| UI built `MinSizeRel` for the image profile with `-DGIT_VERSION=1.2.3`, stripped | `1.2.3` found as one NUL-terminated string |
| `-DGIT_VERSION='1.2.3"x'` | CMake refused it |
| CI shellcheck batches and `bash tools/check-shell-scripts.sh` | Passed |

The connector was configured to the point where the host lacks `libzmq`.
Its build and tests run in the CI native lane.

## CI artifact check

**HOST.** [Run 49609040674](https://github.com/jatmn/Deneb/actions/runs/49609040674)
built `b4647b9bde608dc534b11d9b9208718d4a293a37`. The development image
(artifact 16913198347) matched the RAM SHA-256 in the inventory
(16915051151), `a3425893e850125426f56db0bb0f58a5513f62eb2614e2f19e81349282d5d7b4`.
The inventory checksums passed and both copies of `build-info.json`
matched byte for byte. The version was `0.0.0-test+b4647b9bde60` in that
record, `build.json`, the Deneb SPDX entry and the embedded
`/etc/deneb/version`. The UI, API and Digital Factory binaries each
contained the same complete version string. None was executed.

The kernel banner used `builder@buildhost`. All 100 package names matched
their source records and had license labels. All 89 named source archives
had SHA-256 values. This is one build.

## Two-runner build comparison

**HOST · 2026-12-17.** The shared test revision
`422e8d40559bf910c830586ef6c23c77e2e979f6` was built twice for each of two
profiles. All four builds ran on separate GitHub-hosted runners with no
target cache. `bash image/inventory.sh --compare` ran from a checkout of
that revision on downloaded artifacts. No image was executed on the host.

| Profile | Builds | RAM image SHA-256 and size |
| --- | --- | --- |
| Development | [first](https://github.com/jatmn/Deneb/actions/runs/50208868305) | `4ecaffb095b3facafee755802b062672c5d7826f283340cbb7ed233f625ac2cf`, 10,602,849 bytes |
| | [second](https://github.com/jatmn/Deneb/actions/runs/50208871359) | `7a6a2700485f544c5b2cf6f4d24f1543367509ba85be7084a5bbc63aaf9b8537`, 10,603,137 bytes |
| Wired preview | [first](https://github.com/jatmn/Deneb/actions/runs/50210159515) | `66a09bb34cd02402660672d45f998da77e4ac665de3151861b37b78d1c1ff038`, 11,010,457 bytes |
| | [second](https://github.com/jatmn/Deneb/actions/runs/50210165537) | `b5c26d908c5d43e6301840520df02cd716bd377fb76ca515f89b6c9c17ffe5a2`, 11,009,497 bytes |

For both pairs the command exited 1 and reported one changed field,
`sha256.ramboot`. `build-info.json`, `kernel.config`, `openwrt.config`,
`packages.json`, `sources.json`, `notices.tar.gz` and the package manifest
were identical, and so was the version, `0.0.0-test+422e8d40559b`.

The images were then unpacked on the host to find what differed. The
initramfs held 846 entries in the development pair and 885 in the wired
pair. Within each pair every entry had the same path, mode, owner, time,
size and SHA-256 except three:

| File | Difference |
| --- | --- |
| `etc/apk/keys/public-key.pem` | The APK signing key each build generates |
| `lib/apk/db/installed` | Nine packages record a different archive checksum, most with an archive size 1 to 3 bytes apart. Their installed sizes are equal |
| `lib/apk/db/scripts.tar.gz` | Same members and contents. The member names of those nine packages carry the archive checksum |

The nine packages were the same in both pairs, out of 100 and 109:
`base-files`, `deneb-avr`, `deneb-controller-firmware`, `deneb-dfsvc`,
`deneb-printsvc`, `deneb-ui`, `deneb-web`, `mtd` and `swconfig`. Outside
the initramfs each pair differed in six bytes of the kernel image,
consistent with the different initramfs length.

Two builds of one revision therefore carry the same programs and files,
apart from the three entries above, but do not share an image digest.

### Package timestamp replay

**HOST · 2026-12-21.** Repacking the files and scripts from the four
images with OpenWrt's pinned `apk-tools` 3.0.5 reproduced all 36 recorded
package IDs and archive sizes for the nine packages above. The six staged
Deneb recipes have no OpenWrt history. For `mtd` and `swconfig`, the
default prepare step wrote an empty `version.date` before copying local
sources. All eight packages fell back to the checkout time of the date
helper, which differed between runners.

With the [package date patch](../../image/patches/007-package-source-date-epoch.patch)
the eight packages used the tree's epoch (`1792273538`). Each reconstructed
APK then matched its counterpart byte for byte within both profiles.
Replacing only the public key in the reconstructed `base-files` inputs
reproduced the other build's package in both directions.

### Full development builds with the patch

**HOST · 2026-12-21.** Two builds of
`435099ad3ca17a253e6eae045aee8c600903a769` on one host used fresh
OpenWrt checkouts and rebuilt the kernel and every target package. The
second reused downloads, host tools and the cross-compiler. Both passed
the image checks, the [package date test](../../image/package-epoch-selftest.sh)
and inventory generation.

| Helper modification time | RAM image SHA-256 |
| --- | --- |
| `1797871445` | `c0007244fc7213adc4affd4151cca0d184e9aab377ae83abfb828559f34ad6b4` |
| `1797872566` | `7b057a5a72ca19707e74b86617ae83ba1d3bd3d7963dcf8581f634098f6620cf` |

Direct comparison found 99 of 100 APKs byte-identical. All 59 files in
the eight affected APKs carried epoch `1792273538` in both builds.
Only `base-files` differed, with a different public key. Of 850 initramfs
entries, only that key and the two APK database files above differed.
`bash image/inventory.sh --compare` exited 1 on `sha256.ramboot` alone.

### Two runners without the build key

**HOST · 2026-12-22.** The owner decided to leave the per-build key out
of the image ([issue 294](https://github.com/jatmn/Deneb/issues/294)).
A [patch to `base-files`](../../image/patches/008-base-files-no-build-key.patch)
stops the copy, and the [image policy check](../../image/check-image-policy.sh)
fails when `/etc/apk/keys` holds anything but OpenWrt's release keys.
The build still signs its package index with that key and reads the key
from the build tree while it assembles the root filesystem. OpenWrt does
not sign the package archives themselves.

Two manual full builds of `74a1f83d3d7430bdee41310296db5d0ad43f2460`
ran at the same time on two GitHub-hosted runners, from two branch names
at that commit. Each rebuilt the kernel and every target package. Both
restored the host tools and the cross-compiler from the cache.

| Run | RAM image SHA-256 |
| --- | --- |
| [50961957228](https://github.com/jatmn/Deneb/actions/runs/50961957228) | `d89af5f904830a11bb06df0ad7f22bbc089cfb7476f6783ed9c7b998035a5a15` |
| [50961960359](https://github.com/jatmn/Deneb/actions/runs/50961960359) | `d89af5f904830a11bb06df0ad7f22bbc089cfb7476f6783ed9c7b998035a5a15` |

- Both image artifacts passed their `SHA256SUMS`. Every file in them was
  identical except `build-metadata.txt`, which differed only in nine
  elapsed-time fields, and the `SHA256SUMS` line for it.
- `bash image/inventory.sh --compare` exited 0 with "Build identities and
  recorded image digests match."
- The two inventory artifacts were identical in every file, `build.json`
  and the Deneb source archive included.

An earlier pair of builds of the first version of this change failed the
policy check: it refused every file in `/etc/apk/keys`, and the image
carries `openwrt-25.12.pem` from OpenWrt's keyring package. That key is
the same in every build and stays. The per-build key was already absent
from those images.

Not covered: the wired, interactive and installed profiles, a build
with the caches off, and a second build host or a later date.

## Printer check

**TARGET · 2026-12-17.** The first wired preview build above was started
from RAM on one printer. `/etc/deneb/version` and
`GET /api/v1/deneb/version` reported `0.0.0-test+422e8d40559b`, and the
image that booted had the SHA-256 in `build.json`. The touchscreen About
page showed only parts of the same name in a scrolling row, so the About
check stays open. The [record](WIRED_PREVIEW_IDENTITY_2026-12-17.md#version)
has the detail.

## Remaining proof
- Show the whole version on the About page. No single capture held the
  test name.
- Show the version on an installed image. The printer check used a RAM
  preview.
- Repeat the [two-runner comparison](#two-runners-without-the-build-key)
  for the other profiles and with the caches off.
- The release process of Phase 4 item 9 sets the input, ties it to a tag
  and signs with a release key. None of those exist yet.
- The printer's update scan cannot read SquashFS, so it trusts the signed
  `os` value. The host signing and verification tools enforce the match.
