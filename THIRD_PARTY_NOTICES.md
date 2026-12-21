# Third-Party Notices

This file tracks third-party components and notice obligations for original
Deneb releases. This is not legal advice.

## Runtime Components

### Static MIPS toolchain runtimes

The verified OpenWrt toolchain build includes these runtime components:

- musl 1.2.5 with OpenWrt backports is linked into the native executables. The package includes the upstream MIT copyright and notices in `MUSL_COPYRIGHT.txt`. The OpenWrt build includes its small stack protector support archive.
- GCC 14.3.0 `libgcc` (including its unwinder) and `libstdc++` code is statically linked where used. The package includes GPL-3.0 and the GCC Runtime Library Exception 3.1 in `GCC_COPYING3.txt` and `GCC_COPYING.RUNTIME.txt`.

The compiler distribution and corresponding source are pinned in
[Source Provenance](docs/SOURCE_PROVENANCE.md#mips-cross-toolchain).

### Optional host simulation of Marlin 2.1.2.8

`motion-controller/modern/check.sh` compiles the upstream AVR example
(GPL-3.0-or-later) and uses the host's simavr library (GPL-3.0-or-later)
in a temporary directory. See [Source Provenance](docs/SOURCE_PROVENANCE.md#modern-marlin-host-probe).
The test does not distribute those components or replace the stock firmware.

### Cura plugin and material identifiers

- The optional Cura plugin is LGPL-3.0-or-later and integrates with Cura without copying Cura source.
- web/src/api_cluster_materials.h contains 280 GUID/version records derived from Ultimaker/fdm_materials commit 886e7ad927463493cc9c64f427b1ae2cf4ce12c1 under CC0-1.0. One malformed upstream GUID is omitted.

See docs/SOURCE_PROVENANCE.md for the audited source boundary.

### Mbed TLS and lighttpd

- Mbed TLS 4.3.0 and its bundled TF-PSA-Crypto 1.3.0 are statically linked into `deneb-dfsvc` under their Apache-2.0 OR GPL-2.0-or-later choice. Their shared license texts are packaged as `MBEDTLS_LICENSE.txt`. The [Mbed TLS release archive](https://github.com/Mbed-TLS/mbedtls/releases/tag/mbedtls-4.3.0) includes the corresponding source for both components.
- lighttpd 1.4.85 is distributed as the HTTP front end under its BSD license. The upstream COPYING notice is packaged as LIGHTTPD_LICENSE.txt.
- The OpenWrt image uses the same lighttpd release for mod_mbedtls, OpenWrt’s shared Mbed TLS 3.6.7 and [px5g](notices/px5g-mbedtls-NOTICE.txt) ([LGPL 2.1](LICENSES/LGPL-2.1-only.txt)). See the [image source pins](docs/SOURCE_PROVENANCE.md#openwrt-image-build-inputs).

### ESLint host checker

- [Bun 1.5.0](https://github.com/oven-sh/bun/releases/tag/bun-v1.5.0)
  runs the configured rules and website tests on the host. See the
  [source and license record](docs/SOURCE_PROVENANCE.md). Deneb does not
  distribute Bun.

- ESLint 10.16.0, with `@eslint/js` 10.0.1 and `globals` 17.15.0, checks the
  existing browser JavaScript and host-side Node.js scripts and tests during
  CI. Versions are locked in `tools/eslint/package-lock.json`.
- Upstream registry: https://registry.npmjs.org/eslint/-/eslint-10.16.0.tgz
- Globals archive: https://registry.npmjs.org/globals/-/globals-17.15.0.tgz
- License: MIT. The ESLint and `@eslint/js` notice is
  `notices/ESLINT-10.16.0-LICENSE.txt`. The `globals` notice is
  `notices/GLOBALS-17.15.0-LICENSE.txt`.
- This checker runs on the build host only. It is not part of a `.deneb`
  package, the get-started image, or the printer about/legal screen.

### Optional Web browser tests

[Playwright and Playwright Core](docs/SOURCE_PROVENANCE.md) 1.66.1
(Apache-2.0) drive the optional host tests. Deneb distributes neither
the test tools nor their separately installed browser binaries.

### LVGL

- Component: LVGL runtime subset
- Location: `ui/lib/lvgl`
- Upstream: https://github.com/lvgl/lvgl
- Revision: `776f4c4983aeaffa9cca2895845f7b3f59ad42da` (v9.6 maintenance)
- License: MIT
- Repository form: pinned git submodule
- Notice files kept in the LVGL submodule:
  - `ui/lib/lvgl/LICENCE.txt`
  - `ui/lib/lvgl/COPYRIGHTS.md`

Deneb builds against the pinned LVGL submodule for the native touchscreen UI.
The UI build applies [Deneb's LVGL patch](ui/patches/lvgl-v9.6-code-scanning.patch)
to the pinned sources for buffer bounds, size arithmetic, theme cleanup, and
measured-length copies in the C-library string wrappers.
The UI build omits a redundant assertion so the software renderer can skip a
rounded border when its mask allocation fails.
Release packages include LVGL's MIT license notice.

### Touchscreen fallback fonts

The Deneb 12, 14 and 16 px bitmap subsets are derived from
[Noto Sans CJK SC Regular 2.004](https://github.com/notofonts/noto-cjk/releases/tag/Sans2.004)
under the [SIL Open Font License 1.1](LICENSES/OFL-1.1.txt).
Copyright 2014-2021 Adobe (http://www.adobe.com/). Noto is a trademark of Google Inc.

### ZeroMQ / libzmq

- Component: ZeroMQ C library, statically linked into `deneb-ui`
- Upstream: https://github.com/zeromq/libzmq
- License: MPL-2.0
- Notice/source file included in release packages:
  - `notices/libzmq-4.3.5-NOTICE.txt`
  - `notices/MPL-2.0.txt`

Deneb links against a locally built static `libzmq.a` for backend IPC and the
Digital Factory bridge. Source is not vendored in this repository; builds
currently use the cached `zeromq-4.3.5` source noted in the release build
script. The release package notice tells recipients where to obtain the
corresponding libzmq source.

### LVGL bundled helpers used by the selected runtime subset

The selected LVGL runtime uses the following bundled helpers.

- `printf`, MIT license, notice in
  `ui/lib/lvgl/src/stdlib/builtin/LICENSE_SPRINTF.txt`
- `tlsf`, BSD-style license, notice in
  `ui/lib/lvgl/src/stdlib/builtin/LICENSE_TLSF.txt`
- Project Nayuki QR Code generator, MIT license, notice in
  `ui/lib/lvgl/src/libs/qrcode/LICENSE.txt`

These notices are retained in the LVGL submodule and included in release
packages.

### LodePNG

- Version `20261102`, [upstream source at 7b2893e](https://github.com/lvandeve/lodepng/tree/7b2893e35891c0c85bee5595caafaf3c2044b409)
- Copyright (c) 2005-2026 Lode Vandevenne
- Zlib license retained in `common/lodepng/lodepng.c` and `lodepng.h` and
  included in release packages as `LODEPNG_LICENSE.txt`

Deneb uses this snapshot in all four native executables that consume LodePNG.
The touchscreen build retains LVGL's allocation, filesystem, and draw-buffer
integration. The print service, web API, and Digital Factory service build the
same source with only the inflate/zlib decoder enabled.
`tools/build-get-started.sh` also compiles the PNG decoder into a build-host
splash converter that is not distributed.

### Stock motion-controller firmware

- Component: Marlin-based firmware for the printer's AVR Mega 2560 motion
  controller, built by UltiMaker (build stamp `Apr  4 2022 13:13:25`)
- Location: `motion-controller/stock/cygnus-marlin.hex`, unmodified, SHA-256
  `84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5`
- Origin: extracted from UltiMaker's firmware image
  [`UM2C_00100503.img`](https://software.ultimaker.com/releases/firmware/214588/stable/UM2C_00100503/UM2C_00100503.img)
- License: GPL-3.0-or-later, text in `LICENSES/GPL-3.0-or-later.txt`
- Source: UltiMaker built this file and Deneb does not have its source. Direct
  requests for the corresponding source to UltiMaker. Their public repository
  is https://github.com/Ultimaker/UltimakerMarlin (branch
  `Ultimaker2+Connect`), which names `support@ultimaker.com` as the contact.

The file is carried in the repository only. No `.deneb` package or release
includes it yet. See
[Source Provenance](docs/SOURCE_PROVENANCE.md#stock-motion-controller-firmware).

## Optional AVR comparison tools

The [host comparison](docs/SOURCE_PROVENANCE.md#optional-connect-comparison-on-debian-13-amd64)
uses UltiMaker Marlin and simavr 1.6 (GPL-3.0-or-later), Debian's AVR
GCC 14.2 and binutils 2.43 packages, avr-libc 2.2.1 and Arduino AVR core
1.8.7. Debian supplies the individual copyright and license records in
each package under `usr/share/doc`. These tools and the resulting test
program stay out of Deneb packages and firmware.

## Package Inventory Reconciliation

`.deneb` packages built from this source tree redistribute Deneb's MPL-2.0
components, LVGL and its selected bundled helpers, LodePNG 20261102, libzmq
4.3.5, Mbed TLS 4.3.0 with TF-PSA-Crypto 1.3.0, and lighttpd 1.4.85. That list
follows the current source pins. The last package payload audit, on 2026-07-22,
predates the current Mbed TLS pin. The Cura
plugin is distributed separately under LGPL-3.0-or-later; the material identifier dataset is retained
in source form under CC0-1.0. The stock legal screen was used only as a
comparison point: this notice inventory is derived from the actual Deneb
payload, not copied from stock notices.

## Public website (deneb3d.dev)

These components are used to generate or render the public docs site. They are
not installed on the printer.

- Hugo 0.171.0, Apache-2.0, https://github.com/gohugoio/hugo
- Hextra v0.13.0, MIT, https://github.com/imfing/hextra (Hugo module)
- FlexSearch 0.8.212, Apache-2.0, https://github.com/nextapps-de/flexsearch
  (fetched at build; pin in `website/vendor-pins/flexsearch.bundle.min.js.sha256`)
- Space Grotesk, OFL-1.1, loaded from https://fonts.bunny.net
- IBM Plex Sans and IBM Plex Mono, OFL-1.1, loaded from https://fonts.bunny.net
- bunny.net favicon, trademark of bunny.net, loaded at runtime from
  https://bunny.net/favicon.ico for the affiliate footer mark

## Ongoing Release Checks

- Re-run the dependency and provenance inventory when a dependency or generated dataset changes.
- Preserve notices for any open-source components we redistribute.
- Include the project license, this notice file, and any required third-party
  license files in release artifacts that redistribute binary or source forms.
- Reconcile this file against each actual release payload before publishing it.
- Update touchscreen and web UI about/legal screens when dependencies are added, removed, or replaced.
