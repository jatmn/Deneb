# Source Provenance

Last audited: 2026-12-10

This document records the source and license boundary for material that is not
original Deneb work. It is an engineering inventory, not legal advice.

| Path or component | Source | Revision/version | License | Treatment |
| --- | --- | --- | --- | --- |
| jq | Distribution package of [jq](https://github.com/jqlang/jq) | Build host version | MIT | Parses image metadata and writes the build inventory on the host. No jq binary is bundled in the verification package |
| Bun | [oven-sh/bun](https://github.com/oven-sh/bun/releases/tag/bun-v1.5.0) | 1.5.0, Linux x64 ZIP SHA-256 `a88270d43012c3dd0bf41f1977af753851c383b179c889ae1dba822c43533b8e` | [MIT and bundled component licenses](https://github.com/oven-sh/bun/blob/bun-v1.5.0/LICENSE.md) | Host-only frozen package installs, ESLint rules, provenance and website tests. No binary shipped to the printer or site |
| squashfs-tools | Distribution package of Squashfs-tools | Build host version | GPL-2.0-or-later | The update and first-install checks use mksquashfs and unsquashfs on the host. Neither utility enters the image |
| BusyBox (host) | Distribution package of [BusyBox](https://busybox.net/) | Build host version | GPL-2.0-only | The first-install self-test runs the package scripts under its `ash` where it is installed, and CI installs it. It is separate from the BusyBox that OpenWrt builds into the image |
| Optional browser smoke test | npm registry, [Microsoft Playwright](https://github.com/microsoft/playwright) | `playwright` and `playwright-core` 1.66.1 | Apache-2.0 | Host-only automation of Chromium, Firefox and WebKit. Installed separately for the [Web check](WEB_UI.md#optional-browser-smoke-test) |
| Original Deneb files | This repository | Current tree | MPL-2.0 | Default declared by `REUSE.toml` |
| Cura integration plugin | Deneb adapter for UltiMaker Cura | Tested with Cura 5.13 and 5.14.1 | LGPL-3.0-or-later | Separate override; no Cura source is copied |
| `common/print/builtin_materials.h` | `Ultimaker/fdm_materials` | `886e7ad927463493cc9c64f427b1ae2cf4ce12c1` | CC0-1.0 | 83 records of brand, type, color, GUID, version and print temperature: the 10 generic and 73 UltiMaker profiles that name the Ultimaker 2+ Connect |
| LVGL | [`lvgl/lvgl` submodule](https://github.com/lvgl/lvgl/tree/0d86ec44b4ff112f764ca2be6816282d9e2374a2) | v9.6 maintenance / `0d86ec44b4ff112f764ca2be6816282d9e2374a2` | MIT plus bundled helper notices | License files retained and packaged |
| Noto Sans CJK SC Regular | [Simplified Chinese OTF](https://raw.githubusercontent.com/notofonts/noto-cjk/523d033d6cb47f4a80c58a35753646f5c3608a78/Sans/OTF/SimplifiedChinese/NotoSansCJKsc-Regular.otf) | Sans2.004, SHA-256 `2c76254f6fc379fddfce0a7e84fb5385bb135d3e399294f6eeb6680d0365b74b` | [OFL-1.1](https://github.com/notofonts/noto-cjk/blob/523d033d6cb47f4a80c58a35753646f5c3608a78/LICENSE) | Only the Deneb bitmap subsets in `ui/src/fonts/` ship |
| LVGL font converter | [lv_font_conv 1.5.3 with bundled dependencies](https://registry.npmjs.org/lv_font_conv/-/lv_font_conv-1.5.3.tgz) | SHA-256 `9f64fb8eb553dbab1990402eae74afbafd80b4f39a8314a01484083b6ed1000d` | MIT | Maintainer-only input to `tools/render-touch-fonts.sh` |
| LodePNG | [lvandeve/lodepng](https://github.com/lvandeve/lodepng/tree/7b2893e35891c0c85bee5595caafaf3c2044b409) | 20261102 / `7b2893e35891c0c85bee5595caafaf3c2044b409` | Zlib | `common/lodepng/`; upstream archive SHA-256 `e0b571062acdbe187fd4e8b0ff46f6e7d1b634457ff1a4b383aaac4c78bfd59b` |
| ZeroMQ/libzmq | `zeromq/libzmq` | 4.3.5 | MPL-2.0 | Statically linked; source URL and notice packaged |
| Mbed TLS | [Official Mbed TLS release archive](https://github.com/Mbed-TLS/mbedtls/releases/tag/mbedtls-4.3.0) | 4.3.0 | Apache-2.0 OR GPL-2.0-or-later | Static dependency for `deneb-dfsvc` |
| TF-PSA-Crypto | `tf-psa-crypto/` in the Mbed TLS release archive | 1.3.0 | Apache-2.0 OR GPL-2.0-or-later | Bundled cryptography library used by Mbed TLS and `deneb-dfsvc` |
| lighttpd | lighttpd upstream | 1.4.85 | BSD-3-Clause | HTTP front end built from pinned, hashed source; not vendored |
| musl libc | OpenWrt MT76x8 toolchain, see [MIPS cross-toolchain](#mips-cross-toolchain) | 1.2.5 with OpenWrt backports | MIT and bundled notices | Statically linked; upstream copyright and license packaged |
| GCC runtime libraries | OpenWrt MT76x8 toolchain, see [MIPS cross-toolchain](#mips-cross-toolchain) | 14.3.0 | GPL-3.0-or-later WITH GCC-exception-3.1 | `libgcc` and `libstdc++` code statically linked where used; license and exception packaged |
| ESLint host checker | registry.npmjs.org `eslint` 10.17.0, `@eslint/js` 10.0.1, and `globals` 17.15.1 | Locked by `tools/eslint/package-lock.json`. `eslint-10.17.0.tgz` SHA-256 is `a162884e80353f0a7931c38b55885104700a563b90e9d0994c00a9e7c4067248` and `globals-17.15.1.tgz` SHA-256 is `9d176691dd323e551125209b36090192a392022776da63182d6f12a976391aa1` | MIT | Host CI checker for existing browser JavaScript. Not installed on the printer and not copied from `web/www` into firmware packages |
| API, IPC, and Cura compatibility | Public printer APIs, public repositories/documentation, and interoperability observations | Current Deneb implementation | MPL-2.0 | Clean-room Deneb code; no stock application source copied |
| Print-service macros and G-code policies | Public G-code/controller documentation and observed printer behavior | Current Deneb implementation | MPL-2.0 | Minimal Deneb-authored sequences; no stock macro file copied |
| Hugo | `gohugoio/hugo` | 0.174.0 (pinned in `website/vendor-pins/hugo.version`; `hugo_0.174.0_linux-amd64.tar.gz` SHA-256 `c3367adda12042c316a01adcb5da05ad2bc1780bc8d0edb75ee825123e66146d`) | Apache-2.0 | Public-site generator only; not a printer runtime |
| Hextra | `github.com/imfing/hextra` | v0.13.1, locked by `website/go.sum`, [Go module ZIP](https://proxy.golang.org/github.com/imfing/hextra/@v/v0.13.1.zip) SHA-256 `5d39af8527675460f76f729c41310df5e4322375604be76c836df8714d86dd6f` | MIT | Docs theme for `website/` |
| FlexSearch | `nextapps-de/flexsearch` via the npm registry | 0.8.212 in `website/package-lock.json`, bundle SHA-256 `62e33d2d18493ebd341e5692df6e0c7fc74a24bf038f2770f903f6da19525003` | Apache-2.0 | Only the verified browser bundle is copied into the generated static site |
| Space Grotesk | Bunny Fonts / OFL project | Runtime CSS from `fonts.bunny.net` | OFL-1.1 | Public-site webfont |
| IBM Plex Sans and IBM Plex Mono | Bunny Fonts / OFL project | Runtime CSS from `fonts.bunny.net` | OFL-1.1 | Public-site webfonts |
| `motion-controller/stock/cygnus-marlin.hex` | UltiMaker 2+ Connect firmware image `UM2C_00100503.img`, path `/home/atmel_programmer/cygnus-marlin.hex` | Build stamp `Apr  4 2022 13:13:25`; SHA-256 `84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5` | GPL-3.0-or-later (Marlin) | Unmodified stock motion-controller firmware, extracted from UltiMaker's image. Source requests go to UltiMaker; see [Stock motion-controller firmware](#stock-motion-controller-firmware) |
| OpenWrt image build source (`image/openwrt-pin.sh`) | [`openwrt/openwrt`](https://github.com/openwrt/openwrt/tree/64900e756efa667774214f9c6b17c113222e01f7) (official mirror of `https://git.openwrt.org/openwrt/openwrt.git`) | Tag `v25.12.6` / commit `64900e756efa667774214f9c6b17c113222e01f7` | GPL-2.0-only (build system) and per-package upstream licenses | Fetched at build time by `image/build.sh`; never vendored in Git. See [OpenWrt image build inputs](#openwrt-image-build-inputs) |
| OpenWrt `packages` feed (`image/openwrt-pin.sh`) | [`openwrt/packages`](https://github.com/openwrt/packages/tree/093d551675b1119a06ef224d419905e8d6b2af1a) (official mirror of `https://git.openwrt.org/feed/packages.git`) | Commit `093d551675b1119a06ef224d419905e8d6b2af1a` (from OpenWrt `v25.12.6` `feeds.conf.default`) | Per-package upstream licenses | Fetched at build time by `image/build.sh`; only the `packages` feed is enabled (`luci`, `routing`, `telephony`, and `video` feeds are omitted) |

The previously tracked `docs/ultimaker-api-v1.json` was a 77,019-byte Swagger
description obtained from the unauthenticated REST documentation surface of a
publicly accessible UltiMaker printer from another model family. It was used as
an interoperability reference, not as application source, and was removed when
it was no longer needed. The historical Git object is intentionally retained.
This origin record does not claim that public accessibility alone grants a
redistribution license.

Full vendor firmware images, extracted root filesystems, proprietary binaries,
device identifiers, and credentials remain outside the repository boundary.
Deneb's API, IPC, touchscreen, services, compatibility code, and macro sequences
are clean-room implementations based on publicly available resources and
observed interoperability behavior.

LodePNG's upstream `lodepng.cpp` is compiled as C. To refresh the snapshot, copy
the pinned upstream source and header, retain the license headers, and reapply
the marked LVGL integration and scanline sizing changes in `lodepng.c`. The
LVGL adapter uses the vendored header and receives a draw buffer owned by LVGL's
image-cache handlers. The touchscreen builds the PNG decoder. The native
services use libc and the existing zlib-only build flags.

When a dependency version or generated dataset changes:

1. Record its upstream URL, immutable revision, license, and archive SHA-256.
2. Reproduce generated content from that exact source and review any local-only
   records rather than silently carrying them forward.
3. Update `REUSE.toml`, `LICENSES/`, this inventory, and release notices.
4. Run `reuse lint`, the publication-boundary check, and the full-history secret
   scan before publication or release.

## Host JavaScript tooling

The owner requested Bun adoption across compatible host tools in December
2026. Bun 1.5.0 runs the JavaScript lint, dependency notice checks and site
tests. The printer and published site do not run Bun. Keep Node for the
authorization tests that exercise the Actions environment and for the native
Web CTests that rely on Node VM behavior.

On Linux x64, the median time to install the same host lint dependencies
and run the browser lint self-test fell from 1.97 seconds to 0.29 seconds
over three warm-cache runs per toolchain. That includes lock conversion,
checks and installation. It excludes runtime setup and runner queue time.

The npm v3 locks remain the reviewed source for Dependabot and the notices.
The installer migrates each lock in a temporary directory and verifies the
manifest, package versions and integrity hashes before a frozen install.
The cache path includes the lock digest. Run `bash tools/install-host-js-selftest.sh`
to check that a competing lock, changed range and invalid digest fail.

## Optional Connect comparison on Debian 13 amd64

Run `bash motion-controller/reference/check.sh` on a development host with
a C compiler, binutils, libelf, curl, dpkg and the usual build tools.
The [script](../motion-controller/reference/check.sh) pins each input by
SHA-256 and unpacks it in a temporary directory. For an offline run, pass
a directory containing `reference.tgz` and the six packages named
`gcc-avr.deb`, `binutils-avr.deb`, `avr-libc.deb`, `arduino-core-avr.deb`,
`libsimavr-dev.deb` and `libsimavr2.deb`. Neither mode installs packages
or keeps a generated controller image.

The [public Connect tree](https://github.com/Ultimaker/UltimakerMarlin/tree/acb22046c69a50b8266d9cb047b0bdde217ec7a2)
needs a missing include marker, raw port aliases, interrupt helpers
and diagnostic strings to build. The script supplies those in scratch
space and fixes the build time at the commit date. The probe boots the
reference and stock programs separately in simavr. It models board
straps, power feedback, SPI transfers and fixed sensor readings. It
checks startup, the three status responses and their acknowledgements.
A second simulation uses Deneb's commands for Pause in place and Stop.
It counts X step pulses, checks the planner acknowledgement against the
move and compares two position reports. Any other axis, extruder or heater
activation fails the check. The simulation cannot measure real inertia
or motor slip.
The two programs differ in size, machine identity and position format.
Never use the reference build for programming or recovery.

## Stock motion-controller firmware

Recorded 2026-12-09.

The printer's AVR Mega 2560 motion controller runs a Marlin build that the
stock Linux image carries as an Intel HEX file. The repository carries that
file unmodified, exactly as extracted from the firmware image UltiMaker
provides. UltiMaker built it; Deneb did not build or change it. Marlin is licensed
GPL-3.0-or-later, so this one stock file can be redistributed under that
license's terms where the rest of the vendor image cannot.
`tools/check-publication-boundary.sh` allows it
at `motion-controller/stock/cygnus-marlin.hex` only, and only with the exact
content below, in the working tree and in every reachable commit.
`.gitattributes` marks the path `binary` because the file has CRLF line
endings that must not be normalized. The license text is
`LICENSES/GPL-3.0-or-later.txt`.

Why a copy is carried: old Deneb installed over the stock image and
read the copy that image already holds. The independent image planned in
[Phase 3 of the roadmap](PLATFORM_MODERNIZATION_ROADMAP.md) replaces the whole
firmware partition, including that copy, and bootloader USB recovery installs
it without running any Deneb code that could save the file first. A printer
installed that way can verify or restore its controller firmware only if the
image brings the file. Two alternatives avoid carrying it: preserve the
printer's own copy during an in-place migration, or have the user extract it
from the official image. Neither covers a printer recovered through the
bootloader. The project owner decided on 2026-12-09 to carry the file.

| Property | Value |
| --- | --- |
| Origin | `/home/atmel_programmer/cygnus-marlin.hex` in [`UM2C_00100503.img`](https://software.ultimaker.com/releases/firmware/214588/stable/UM2C_00100503/UM2C_00100503.img), image SHA-256 `774632587fc8b434f78efdde01f040483d1eb4616ddb38bcf3f216e322c939c7` |
| File | 202,019 bytes, 4,491 CRLF-terminated records, SHA-256 `84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5` |
| Decoded flash | 71,816 bytes at `0x00000`-`0x11887`, SHA-256 `76f7ae033620434e99989a02cf73962fa08104a31404522115e60c1131aa6e82` |
| Build stamp in the image | `Apr  4 2022 13:13:25` |
| Published source | [`Ultimaker/UltimakerMarlin`, branch `Ultimaker2+Connect`, commit `acb22046c69a50b8266d9cb047b0bdde217ec7a2`](https://github.com/Ultimaker/UltimakerMarlin/commit/acb22046c69a50b8266d9cb047b0bdde217ec7a2), dated 2021-02-19 |

Source requests: Deneb does not have the source of this build. Direct
requests for the corresponding source to UltiMaker, which built and
distributes the file. Its public repository names `support@ultimaker.com` as
the contact.

Known gap: the published commit is not the complete corresponding source
for this build. The build contains message text that no branch of the public
repository contains, including `Detected ADS7828 ADC chip`,
`Fail: Power supply has invalid voltage %dV`,
`LOG:HOTEND Temperature Table not found` and `LOG:I2C RETRY`. A GitHub code
search on 2026-12-09 returned no match for any of them. GPL-3.0 requires
whoever conveys the binary to make the corresponding source available.
Publishing the file in this repository conveys it just as a release does.
Deneb cannot supply the missing source itself, which is why requests are
directed to UltiMaker.

Planned end state: Deneb builds its own Marlin controller firmware and
publishes that source
([roadmap Phase 5](PLATFORM_MODERNIZATION_ROADMAP.md)). The stock file is
carried until then, and afterwards only as the way back to stock.

The separate AVR bootloader image in the stock programmer directory is not
covered by this entry and stays outside the repository.

## Modern Marlin host probe

Run `motion-controller/modern/check.sh` on Debian 13 with the host packages
listed in the script. An optional argument supplies the upstream tarball
offline. The script verifies the [Marlin 2.1.2.8 archive](https://codeload.github.com/MarlinFirmware/Marlin/tar.gz/1cd56c4ccd483045eb5a92c99e3ad3b5ab1bea6d)
against SHA-256 `01c72492f086e549647d031f1539241e2e8e16b620a1a434e8ce2e107d829e27`.
It builds the default RAMPS Mega 2560 example twice, enabling
`EMERGENCY_PARSER` and `ADVANCED_OK` only for the second build.
The simavr 1.6 probe measures time from submitting the newline of
`M410` to the first planner quick-stop call during a dwell. It uses
simulated temperature inputs with no movement. This measures protocol
handling only and gives no stopping distance or timing guarantee for a printer.

## MIPS cross-toolchain

The native package uses the [OpenWrt 25.12.7 ramips/mt76x8 toolchain](https://downloads.openwrt.org/releases/25.12.7/targets/ramips/mt76x8/).
Its package archive has SHA-256 `1242ff819925de15163d90f6c41136ab549e389ceeb2dfa854c160c711b2bd8b`.
The compiler identifies OpenWrt build source revision
[`be3d18fc70e57c6bda02945756935599bf4bb56b`](https://github.com/openwrt/openwrt/tree/be3d18fc70e57c6bda02945756935599bf4bb56b/toolchain),
which records the build recipes and patches.

| Runtime upstream source | Version | Source archive SHA-256 |
| --- | --- | --- |
| [musl](https://musl.libc.org/releases/musl-1.2.5.tar.gz) | 1.2.5 | `a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4` |
| [GCC](https://ftp.gnu.org/gnu/gcc/gcc-14.3.0/gcc-14.3.0.tar.xz) | 14.3.0 | `e0dc77297625631ac8e50fa92fffefe899a4eb702592da5c32ef04e2293aca3a` |

OpenWrt's [musl patch set](https://github.com/openwrt/openwrt/tree/be3d18fc70e57c6bda02945756935599bf4bb56b/toolchain/musl/patches)
backports the upstream `iconv` and `qsort` fixes for CVE-2026-6042 and
CVE-2026-40200. The standard OpenWrt build omits the EUC-KR converter
affected by CVE-2025-26519 through its `900-iconv_size_hack.patch`.
OpenWrt supplies `libssp_nonshared.a` in the musl sysroot and
`libgcc_eh.a` from GCC. GCC patches and target settings are pinned by the
same OpenWrt source revision.

## OpenWrt image build inputs

Recorded 2026-12-10.

`image/build.sh` and `.github/workflows/image.yml` fetch only public upstream
sources from the following pins.

| Input | Source URL | Pinned revision | Verification |
| --- | --- | --- | --- |
| OpenWrt tree | `https://github.com/openwrt/openwrt.git` | Tag `v25.12.6`, commit `64900e756efa667774214f9c6b17c113222e01f7` | Tag peeled commit and checked-out `HEAD` are both asserted equal to the pinned commit SHA |
| OpenWrt `packages` feed | `https://github.com/openwrt/packages.git` | Commit `093d551675b1119a06ef224d419905e8d6b2af1a` | Matches `feeds.conf.default` of OpenWrt `v25.12.6`; checked-out feed `HEAD` is asserted equal to the pinned commit SHA |
| Upstream source tarballs (`dl/`) | Upstream project URLs and OpenWrt mirrors (`sources.openwrt.org`) referenced by the pinned OpenWrt Makefiles | Pinned by `PKG_HASH` / `HASH` inside OpenWrt `v25.12.6` and the pinned `packages` feed | OpenWrt's download step verifies every fetched or cached tarball against its Makefile SHA-256 digest before extraction |
| LVGL | `https://github.com/lvgl/lvgl.git` | Gitlink `ui/lib/lvgl` | The builder checks HEAD and archives the pinned commit |
| Interactive storage drivers | [Filesystem modules](https://github.com/openwrt/openwrt/blob/64900e756efa667774214f9c6b17c113222e01f7/package/kernel/linux/modules/fs.mk) and [USB modules](https://github.com/openwrt/openwrt/blob/64900e756efa667774214f9c6b17c113222e01f7/package/kernel/linux/modules/usb.mk) | Pinned OpenWrt 25.12.6 kernel | Linux ext4, VFAT and USB mass storage, GPL-2.0-only. Built from the same kernel source as the image |
| Web TLS and certificate generation | [px5g](https://github.com/openwrt/openwrt/tree/64900e756efa667774214f9c6b17c113222e01f7/package/utils/px5g-mbedtls) and [shared Mbed TLS](https://github.com/openwrt/openwrt/tree/64900e756efa667774214f9c6b17c113222e01f7/package/libs/mbedtls) | OpenWrt 25.12.6, px5g package release 11, Mbed TLS 3.6.7 | Generator from the pinned tree ([LGPL-2.1-only notice](../notices/px5g-mbedtls-NOTICE.txt)). Shared library uses the OpenWrt recipe and hash, GPL-2.0-or-later |
| Update signature verifier | [usign](https://github.com/openwrt/openwrt/tree/64900e756efa667774214f9c6b17c113222e01f7/package/system/usign), source `https://git.openwrt.org/project/usign.git` | OpenWrt 25.12.6, usign `c4c72b1b07945ee192361dc751291a7c98d6adcd` (2025-10-03), package release 1 | ISC. OpenWrt checks the source archive against the recipe's `PKG_MIRROR_HASH`. Already in the image as a `base-files` dependency; `deneb-ui` also depends on it, see [image update signatures](evidence/IMAGE_UPDATE_SIGNATURES_2026-12-14.md) |
| Private Mbed TLS for Digital Factory | Mbed TLS upstream release tarball | 4.3.0 | SHA-256 in [the connector recipe](../image/packages/deneb-dfsvc/Makefile) |
| Ubuntu build-host packages (CI only) | Standard Ubuntu 24.04 archives via `tools/ci-apt-install.sh` | Runner archive versions (`binutils`, `build-essential`, `file`, `gawk`, `gettext`, `git`, `libncurses-dev`, `libssl-dev`, `python3-setuptools`, `rsync`, `unzip`, `wget`, `zlib1g-dev`, `zstd`) | Host build tools only; none are copied into the target image |

The packages feed supplies lighttpd 1.4.85 with mod_proxy and mod_mbedtls ([BSD notice](../notices/LIGHTTPD-1.4.85-LICENSE.txt)) and shared
ZeroMQ 4.3.5 (`libzmq-nc`). The application and carried firmware inputs
are tracked in this repository. The [stock firmware notice](../motion-controller/stock/README.md)
and GPL text accompany the exact controller file.

The workflow keeps three caches between runs. None fetches anything from
outside the table above. The download cache holds the upstream source
tarballs, and OpenWrt verifies each one again before use. The host tools
cache holds the host tools and the cross-toolchain that an earlier run of
this workflow built. They are binaries built on a runner with its Ubuntu
compiler and libraries, and they are not verified again when restored.
`image/build.sh --host-cache` uses them only when they were built from the
same OpenWrt commit, the same patches that reach the tools or the toolchain,
and the same toolchain options, with the same host compiler, linker and C
library versions, for the same work directory. A patch to a package, to the
kernel of the target or to its image is not part of that check; see
[image/README.md](../image/README.md#which-patches-rebuild-the-host-tools).
Other packages of the runner are not part of that check either.
`build-metadata.txt` in the workflow artifact records whether a run built
them or restored them (`host_tools_source`).

The build tree cache holds what a full build on `main` built: the tools and
the toolchain again, the kernel build, and the built packages. It holds no
private key: `image/build.sh` leaves the key pair that signed the package
index of that build out of it, and every build makes its own. Pull request
builds start from the tree under the same check with matching patches,
panel inputs and packages feed commit. The [panel preparation script](../image/splash/prepare.sh) converts Deneb’s
[320 × 240 artwork](../assets/branding/deneb-boot-320x240.png) with the
[existing converter](../tools/png-to-rgb565.c) and vendored LodePNG. It
checks the pinned RGB565 digest and compresses the result with host XZ.
The target uses the kernel’s [built-in XZ decoder](evidence/OPENWRT_STARTUP_2026-12-11.md#kernel-xz-linkage).
The target cache key
covers the artwork, digest, converter, decoder sources, script and panel headers.
The artifact of such a build records `target_build_source=build-cache`.
A change to the pin, a patch or a panel input invalidates the tree.
The first build after the change builds the kernel
and every package and saves its own tree, which only the later builds of the
same pull request can read. The image of such a later build can therefore
hold what an earlier commit of that pull request built. A push to `main`
builds the kernel and every package from nothing. Only a manual run of the
workflow with the caches switched off builds everything from the pin. See
[image/README.md](../image/README.md#full-and-incremental-builds).

No UltiMaker firmware image, proprietary package feed, LuCI feed, or target
Python package is fetched or installed. The build ends with
`image/check-no-python.sh` and `image/check-image-policy.sh` against the
finished root filesystem and installed-package manifest.
