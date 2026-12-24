# Compliance Notes

This is not legal advice. It is the working project boundary for Deneb.

## Repository Boundary

- Do not commit full UltiMaker firmware images.
- Do not commit extracted full root filesystems.
- Do not commit `/home/cygnus`, `/home/lib/stardustWebsocketProtocol`, stock web assets, binaries, or modified complete firmware images.
- One stock binary is carried: the unmodified motion-controller firmware at
  `motion-controller/stock/cygnus-marlin.hex`, extracted from the firmware
  image UltiMaker provides. It is a GPL-3.0-or-later Marlin build, and the
  publication-boundary check pins its exact content. Its record is in
  [Source Provenance](docs/SOURCE_PROVENANCE.md#stock-motion-controller-firmware).
- Do not commit recovered or decompiled vendor source unless a license clearly permits it.
- Do not commit private keys, signing secrets, device credentials, access tokens, or device-unique identifiers.
- Do commit original Deneb code, documentation, build scripts, installer scripts, compatibility implementations, and minimal patch/transformation logic where needed.

## License Plan

- Original Deneb installer, web UI, LAN API shim, touchscreen replacement, and service code: `MPL-2.0`.
- LVGL runtime dependency: MIT; keep `ui/lib/lvgl` as a pinned submodule,
  preserve `LICENCE.txt` and `COPYRIGHTS.md`, and include the LVGL notice in
  release packages.
- Statically linked libzmq: MPL-2.0; keep release notices current with the
  exact libzmq source used by the release build, and tell recipients where to
  obtain that source.
- The Cura plugin is LGPL-3.0-or-later; preserve its SPDX notices and Cura-compatible terms.
- The compact material identifier catalog is derived from the CC0-1.0 Ultimaker/fdm_materials dataset at the pinned revision in docs/SOURCE_PROVENANCE.md.
- Marlin firmware work: keep in a clearly separate GPL-compatible tree or fork and satisfy Marlin obligations.
- Stock motion-controller firmware: GPL-3.0-or-later, with its license text in
  `LICENSES/GPL-3.0-or-later.txt`, a `REUSE.toml` override, and a
  `THIRD_PARTY_NOTICES.md` entry. The publication-boundary check rejects the
  file without the override and the notice, and `reuse lint` rejects the
  override without the license text. UltiMaker built the file and Deneb does
  not have its source, so requests for the corresponding source are directed
  to UltiMaker. The check also rejects the file unless the README beside it,
  `THIRD_PARTY_NOTICES.md` and `docs/SOURCE_PROVENANCE.md` each carry that
  statement. Any release that includes the file must repeat that notice.
  Deneb's own Marlin build, when it exists, ships with its source.
- Original Deneb documentation and example configuration files: `MPL-2.0`
  under the project default unless a file declares different terms.

## Publication Approach

Deneb should be an addon/mod kit built around user-supplied firmware or a
user-owned printer. Release artifacts should contain only Deneb-owned files,
metadata, manifests, signatures, scripts needed to install or remove Deneb
changes, and license/notice files for third-party components that Deneb
redistributes or links into shipped binaries. GitHub Releases may attach
`DenebUM2CNetworkPrinting.curapackage` because it is the Deneb-owned Cura
plugin. `Deneb_get_started.img` is a Deneb-owned overlay
(`contains_vendor_files=false`). Its install is retired: the `get-started`
pre-release keeps an earlier build as a developer test tool, and no workflow
publishes it; do not add one. Do not attach UltiMaker firmware,
extracted root filesystems, or other vendor images.

That described old Deneb, which is retired. Today the Cura plugin package and
its SHA-256 checksum file are all that a workflow publishes, and the
`get-started` pre-release still holds the earlier build named above. The decided direction is one Deneb-built
firmware image
([roadmap](docs/PLATFORM_MODERNIZATION_ROADMAP.md#direction)). It is built
from public upstream sources and redistributes OpenWrt and other third-party
components, so each image release needs its SBOM, license texts, and source
offers before it is published. It still contains no UltiMaker application
files. The one UltiMaker-built file it carries is the stock motion-controller
firmware, a GPL-3.0-or-later Marlin build. That file may be carried only
together with its origin, license text, notice and source-request routing,
recorded in [Source Provenance](docs/SOURCE_PROVENANCE.md). UltiMaker's
printer firmware image stays linked, never attached.

## Image Notices and Corresponding Source

Every Deneb image carries its notices in `/usr/share/doc/deneb/`. The build
generates them from the installed packages and fails without output when a
license label has no text, or a license that requires notices has no
copyright notice in the package's sources.

- `README.txt` lists each installed package, its version, its license label
  and the files that apply to it.
- `licenses/` holds every distinct license text once, from `LICENSES/` or
  from the Linux kernel archive the build used.
- `notices/` holds the license files and copyright lines from the sources of
  each package under BSD, ISC, MIT, X11 or Apache-2.0 terms.
- `SOURCE-OFFER.txt` names the revisions and every upstream archive with its
  SHA-256, and states where the corresponding source is.
- `index.html` links each of these files.

While the Web pages are on, the printer serves this folder read-only at
`/legal/`, without a sign-in. The Web About page links it, and the
touchscreen About page points there.

[image/licenses.map](image/licenses.map) maps each label word to a text and
says whether it requires notices. The `deneb-corresponding-source` artifact
of the image workflow holds the complete corresponding source of the image
from the same run. It keeps the same retention as the image. An image
release must attach that same source, or a written offer that meets the GPL
terms, next to the image. Until a release exists, the offer states that the
image is a developer test build.

The stock motion-controller firmware is the one exception. Its offer routes
source requests to UltiMaker as described above, and the image policy check
rejects an offer that does not route it to that notice.

## Official Firmware Escape Hatch

Deneb should preserve a documented way for a user to intentionally install official UltiMaker firmware. Deneb signatures must never be presented as UltiMaker signatures.

Link to UltiMaker's own download for the official image; never mirror or attach it. The linked image and its SHA-256 are in [Official UltiMaker firmware](website/content/docs/quick-start.md#official-ultimaker-firmware).


The machine-readable license map is REUSE.toml; canonical license texts are under LICENSES/. Run reuse lint before publication or release.
