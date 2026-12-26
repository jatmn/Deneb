<p align="center">
  <img src="assets/branding/deneb-readme-banner.jpg" width="640" alt="Deneb: Tail of Cygnus artwork">
</p>

# Deneb

Deneb transforms the UltiMaker 2+ Connect with a rebuilt native touchscreen,
enhanced swipe and drag interaction, local-network printing that the stock
firmware did not provide, and a basic browser Web UI. Local Cura/Web/API jobs
and Digital Factory cloud jobs converge on the same native print backend while
preserving hardware safety and a path back to official firmware.

Deneb is being rebuilt as one complete firmware image. CI builds that image
for developers. Nothing can be installed yet, because recovery and
installation are not proven on a printer. The earlier install,
`Deneb_get_started.img` followed by a `.deneb` update package on top of
UltiMaker's firmware, is retired. The public site states what a user can
install and do right now: [Installing Deneb](https://deneb3d.dev/docs/quick-start/).

The image is built from public OpenWrt sources and contains no Python and no
UltiMaker application files. Deneb's services are written in C. On the earlier
stock-based install they reduced the measured idle memory of the services
from 113.2 MB to 26.7 MB of virtual memory.

> Experimental. There is no installable release.

## Name

The stock firmware/application layer appears to use the codename `Cygnus`.
Cygnus is both a mythological swan and a northern constellation, which fits a
cloud-first printer identity. Deneb is the brightest star in Cygnus. The name
keeps a respectful relationship to that lineage while making clear this is a
separate community mod, not official UltiMaker firmware.

## Current Status

| Area | Status | Key gap |
| --- | --- | --- |
| Deneb image | **Developer builds** | CI builds one image from public sources. It runs from RAM on one printer and, as installed, on an [emulated printer](docs/evidence/INSTALLED_IMAGE_EMULATION_2026-12-24.md). Installing it, starting it from flash and recovering from a failed install are not proven on a printer. |
| Touchscreen | **Experimental** | Printing, material, leveling, setup, network and diagnostics work on the emulated printer. Most screens have not been used on a printer that runs the image. |
| Print service | **Experimental** | One service runs jobs from USB, saved jobs, Cura, the Web UI and Digital Factory. Pause and Stop need supervised proof on a printer. |
| Web UI, API and Cura | **Experimental** | Upload, monitoring, control, settings and saved jobs over the local network. Cura was last proven on the earlier install. |
| UltiMaker parity | **In progress** | [Every UltiMaker function](docs/STOCK_UI_COVERAGE.md) is listed with its state in Deneb. |
| Modern Marlin | **Planned; last** | The controller keeps UltiMaker's stock Marlin build until the image ships. Deneb's own build with published source follows. |

**Pause limitation.** If a job has already turned the nozzle off when you
pause, Resume is unavailable. Stop ends the job. Deneb will not guess a
temperature or continue printing cold. Host tests and the remaining
printer checks: [Pause](docs/evidence/PAUSE_PARK_2026-12-23.md) and
[Stop](docs/evidence/PAUSE_STOP_2026-12-11.md).

See [Project Status](docs/PROJECT_STATUS.md) for the detailed work board and
[Modernization Roadmap](docs/PLATFORM_MODERNIZATION_ROADMAP.md) for phase gates.

## Components

| Component | Role |
| --- | --- |
| `deneb-ui` | Native LVGL touchscreen UI with swipe scrolling and drag sliders |
| `deneb-printsvc` | Native backend for USB, local-network Cura/Web/API, and Digital Factory print jobs |
| `deneb-api` and static Web UI | Local-network REST, upload/control, status, and basic browser interface |
| `deneb-mdns` and Cura plugin | Local-network Cura discovery and UM2+ Connect profile mapping |
| `deneb-dfsvc` | Native Digital Factory cloud connector and remote-job bridge |
| USB network setup | Client-only WiFi and Ethernet configuration |
| `.deneb` update package | Retired install. Kept only to load test builds onto a printer until the one-file install of the image works |

Implementation does not imply that a workflow is proven on a printer.
[Project Status](docs/PROJECT_STATUS.md#in-progress) says which are.

## Documentation

The public site, [deneb3d.dev](https://deneb3d.dev/), is the source of truth
for what a user can install and do. Planning, evidence, and agent checklists
remain in this repository. A change that alters what a user can install, do,
or must know updates the site in the same pull request.

| Need | Document |
| --- | --- |
| Public site | [deneb3d.dev](https://deneb3d.dev/) |
| Whether Deneb can be installed, and progress | [Installing Deneb](https://deneb3d.dev/docs/quick-start/) |
| A printer on the retired two-file install | [Earlier two-file install](https://deneb3d.dev/docs/earlier-install/) |
| Cura plugin downloads | [cura-plugin release](https://github.com/jatmn/Deneb/releases/tag/cura-plugin) (`DenebUM2CNetworkPrinting.curapackage`) |
| Documentation map | [docs/README.md](docs/README.md) |
| Current work, defects, and priorities | [Project Status](docs/PROJECT_STATUS.md) |
| Goals, direction, and the gates of each step | [Modernization Roadmap](docs/PLATFORM_MODERNIZATION_ROADMAP.md) |
| Debian/Linux cross-build setup | [Debian/Linux Build Environment](docs/BUILD_ENVIRONMENT.md) |
| Web/API and Cura internals | [Web UI](docs/WEB_UI.md) / [Cura](docs/CURA_INTEGRATION.md) |
| Third-party slicer command/profile rules | [Slicer Compatibility](docs/SLICER_COMPATIBILITY.md) |
| Touchscreen and backend | [UI](ui/README.md) / [IPC](docs/BACKEND_IPC_PROTOCOL.md) |
| Contribution and source provenance | [CONTRIBUTING.md](CONTRIBUTING.md) / [Provenance](docs/SOURCE_PROVENANCE.md) |

Dated investigations are under `docs/evidence/`; superseded plans are under
`docs/archive/`. Neither is a current work queue.

## Install

Deneb cannot be installed yet. The plan is one install file on a USB drive,
chosen in the firmware-update screen the printer already has. That install is
a full wipe, and no install file is offered until recovery and the return to
UltiMaker firmware are proven on a printer and the known safety and release
blockers are closed on the image.
[Installing Deneb](https://deneb3d.dev/docs/quick-start/) has the user-facing
state and [Project Status](docs/PROJECT_STATUS.md) has the work board.

The earlier two-step install, `Deneb_get_started.img` and then
`Deneb_Update_<version>.deneb`, is retired: no releases, fixes, or user
documentation. Its builders stay in the repository only so developers can load
test code onto a printer. [Getting Started](docs/GETTING_STARTED.md) keeps the
bootstrap builder's host-package list; this README does not keep a second apt
recipe.

## Build

Target binaries require a Debian/Linux host and the documented MIPS
musl toolchain. Follow the [Debian/Linux build guide](docs/BUILD_ENVIRONMENT.md). There is no Windows build path.

[`image/`](image/README.md) builds the Deneb image. CI runs the same script
for every change. The images are for developers: do not write one to a printer.

These two commands build the retired two-file install, which is kept as a
developer test tool and is not a release:

```sh
# Bootstrap package, after Getting Started Step 2
bash tools/build-get-started.sh

# MIPS update package
bash tools/build-update-release.sh
```

```sh
# Touchscreen host-stub build
cmake -S ui -B build/ci-ui -DBACKEND_COMM_STUB=ON
cmake --build build/ci-ui --parallel
```

A package is valid only when the release wrapper's audits finish successfully.

## Safety and Repository Boundary

Deneb controls motion, heating, networking, and updates. Treat changes as
hardware-affecting until target-proven, and never expose control endpoints to
untrusted networks.

This repository may contain original Deneb code, documentation, build/install
scripts, and compatibility layers. It must not contain proprietary firmware or
extracted filesystems, decompiled source, private keys, device secrets, or
modified firmware images. One stock file is carried as a recorded exception:
the unmodified motion-controller firmware under `motion-controller/stock/`
(see [COMPLIANCE.md](COMPLIANCE.md)).

## License

Deneb is an independent community project and is not endorsed by UltiMaker.
Original Deneb files are intended to use MPL-2.0 unless stated otherwise. See
[LICENSE](LICENSE), [COMPLIANCE.md](COMPLIANCE.md), [source provenance](docs/SOURCE_PROVENANCE.md), and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
