# Source Provenance

Last audited: 2026-09-25

This document records the source and license boundary for material that is not
original Deneb work. It is an engineering inventory, not legal advice.

| Path or component | Source | Revision/version | License | Treatment |
| --- | --- | --- | --- | --- |
| Original Deneb files | This repository | Current tree | MPL-2.0 | Default declared by `REUSE.toml` |
| Cura integration plugin | Deneb adapter for UltiMaker Cura | Tested with Cura 5.13 | LGPL-3.0-or-later | Separate override; no Cura source is copied |
| `web/src/api_cluster_materials.h` | `Ultimaker/fdm_materials` | `886e7ad927463493cc9c64f427b1ae2cf4ce12c1` | CC0-1.0 | 280 exact GUID/version records; one malformed upstream GUID omitted |
| LVGL | [`lvgl/lvgl` submodule](https://github.com/lvgl/lvgl/tree/776f4c4983aeaffa9cca2895845f7b3f59ad42da) | v9.6 maintenance / `776f4c4983aeaffa9cca2895845f7b3f59ad42da` | MIT plus bundled helper notices | License files retained and packaged |
| LodePNG | [lvandeve/lodepng](https://github.com/lvandeve/lodepng/tree/7b2893e35891c0c85bee5595caafaf3c2044b409) | 20261102 / `7b2893e35891c0c85bee5595caafaf3c2044b409` | Zlib | `common/lodepng/`; upstream archive SHA-256 `e0b571062acdbe187fd4e8b0ff46f6e7d1b634457ff1a4b383aaac4c78bfd59b` |
| ZeroMQ/libzmq | `zeromq/libzmq` | 4.3.5 | MPL-2.0 | Statically linked; source URL and notice packaged |
| Mbed TLS | [Official Mbed TLS release archive](https://github.com/Mbed-TLS/mbedtls/releases/tag/mbedtls-4.3.0) | 4.3.0 | Apache-2.0 OR GPL-2.0-or-later | Static dependency for `deneb-dfsvc` |
| TF-PSA-Crypto | `tf-psa-crypto/` in the Mbed TLS release archive | 1.3.0 | Apache-2.0 OR GPL-2.0-or-later | Bundled cryptography library used by Mbed TLS and `deneb-dfsvc` |
| lighttpd | lighttpd upstream | 1.4.85 | BSD-3-Clause | HTTP front end built from pinned, hashed source; not vendored |
| musl libc | OpenWrt MT76x8 toolchain, see [MIPS cross-toolchain](#mips-cross-toolchain) | 1.2.5 with OpenWrt backports | MIT and bundled notices | Statically linked; upstream copyright and license packaged |
| GCC runtime libraries | OpenWrt MT76x8 toolchain, see [MIPS cross-toolchain](#mips-cross-toolchain) | 14.3.0 | GPL-3.0-or-later WITH GCC-exception-3.1 | `libgcc` and `libstdc++` code statically linked where used; license and exception packaged |
| Pillow bootstrap host tool | `https://github.com/python-pillow/Pillow` | 13.0.0 / `293218ad059d994baf1777d882911bed6a49704a` | MIT-CMU | Host-only splash converter dependency; wheels are version/hash locked in `tools/bootstrap-requirements.txt`; source archive `pillow-13.0.0.tar.gz` SHA-256 is `cdcd1ba258178f7356d74170c9a81ba4eab6a5d55748bc402a5a2a6fe6be3510` |
| ESLint host checker | registry.npmjs.org `eslint` 10.16.0, `@eslint/js` 10.0.1, and `globals` 17.15.0 | Locked by `tools/eslint/package-lock.json`. `eslint-10.16.0.tgz` SHA-256 is `dd276c6ce30dce8c2a2ab63db48f814baa2f492e85e7b124d9976d7bb023b751` and `globals-17.15.0.tgz` SHA-256 is `83dfd75e6d44180de7fd2db6a3695114bfbaf92d5c9c7f6ea13595f3f35df6e0` | MIT | Host CI checker for existing browser JavaScript. Not installed on the printer and not copied from `web/www` into firmware packages |
| API, IPC, and Cura compatibility | Public printer APIs, public repositories/documentation, and interoperability observations | Current Deneb implementation | MPL-2.0 | Clean-room Deneb code; no stock application source copied |
| Print-service macros and G-code policies | Public G-code/controller documentation and observed printer behavior | Current Deneb implementation | MPL-2.0 | Minimal Deneb-authored sequences; no stock macro file copied |
| Hugo | `gohugoio/hugo` | 0.171.0 (pinned in `website/vendor-pins/hugo.version`; `hugo_0.171.0_linux-amd64.tar.gz` SHA-256 `1529ee0f88812ade2f8b3dbea82f5947e39af2e95e1d68b2c184deb066180150`) | Apache-2.0 | Public-site generator only; not a printer runtime |
| Hextra | `github.com/imfing/hextra` | v0.13.0, locked by `website/go.sum` | MIT | Docs theme for `website/` |
| FlexSearch | `nextapps-de/flexsearch` via the npm registry | 0.8.212 in `website/package-lock.json`, bundle SHA-256 `62e33d2d18493ebd341e5692df6e0c7fc74a24bf038f2770f903f6da19525003` | Apache-2.0 | Only the verified browser bundle is copied into the generated static site |
| Space Grotesk | Bunny Fonts / OFL project | Runtime CSS from `fonts.bunny.net` | OFL-1.1 | Public-site webfont |
| IBM Plex Sans and IBM Plex Mono | Bunny Fonts / OFL project | Runtime CSS from `fonts.bunny.net` | OFL-1.1 | Public-site webfonts |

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

## MIPS cross-toolchain

The native package uses the [OpenWrt 25.12.6 ramips/mt76x8 toolchain](https://downloads.openwrt.org/releases/25.12.6/targets/ramips/mt76x8/).
Its package archive has SHA-256 `628559363d3e41da6cc298ed0a27b81fbc3843a2758228c7697861defd324da3`.
The compiler identifies OpenWrt build source revision
[`981c978eff636fc7d81f0ed17b00e2a6317c949a`](https://github.com/openwrt/openwrt/tree/981c978eff636fc7d81f0ed17b00e2a6317c949a/toolchain),
which records the build recipes and patches.

| Runtime upstream source | Version | Source archive SHA-256 |
| --- | --- | --- |
| [musl](https://musl.libc.org/releases/musl-1.2.5.tar.gz) | 1.2.5 | `a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4` |
| [GCC](https://ftp.gnu.org/gnu/gcc/gcc-14.3.0/gcc-14.3.0.tar.xz) | 14.3.0 | `e0dc77297625631ac8e50fa92fffefe899a4eb702592da5c32ef04e2293aca3a` |

OpenWrt's [musl patch set](https://github.com/openwrt/openwrt/tree/981c978eff636fc7d81f0ed17b00e2a6317c949a/toolchain/musl/patches)
backports the upstream `iconv` and `qsort` fixes for CVE-2026-6042 and
CVE-2026-40200. The standard OpenWrt build omits the EUC-KR converter
affected by CVE-2025-26519 through its `900-iconv_size_hack.patch`.
OpenWrt supplies `libssp_nonshared.a` in the musl sysroot and
`libgcc_eh.a` from GCC. GCC patches and target settings are pinned by the
same OpenWrt source revision.
