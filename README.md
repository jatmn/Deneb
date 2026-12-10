<p align="center">
  <img src="assets/branding/deneb-readme-banner.jpg" width="640" alt="Deneb: Tail of Cygnus artwork">
</p>

# Deneb

Deneb transforms the UltiMaker 2+ Connect with a rebuilt native touchscreen,
enhanced swipe and drag interaction, local-network printing that the stock
firmware did not provide, and a basic browser Web UI. Local Cura/Web/API jobs
and Digital Factory cloud jobs converge on the same native print backend while
preserving hardware safety and a path back to official firmware.

Deneb is rewriting the firmware's Python application layer in C so Python can
be removed from the final image entirely. The completed C replacements have
reduced the measured idle Python-service footprint by 76.4%, from 113.2 MB to
26.7 MB VSZ. All seven coordinator-replacement workstreams are covered: three
are closed and four need final target proof or fixes. Remaining work to remove
Python completely covers those hardware gates, replacing the Python AVR
programmer/recovery path (a host-tested STK500v2 readback verifier exists, but
flashing and recovery remain open), retiring the stock-patching bootstrap and
stock rollback paths, and building a Deneb-owned OpenWrt image without the
read-only stock Python base.

> Experimental: not yet a stable replacement firmware or independent image.

## Name

The stock firmware/application layer appears to use the codename `Cygnus`.
Cygnus is both a mythological swan and a northern constellation, which fits a
cloud-first printer identity. Deneb is the brightest star in Cygnus. The name
keeps a respectful relationship to that lineage while making clear this is a
separate community mod, not official UltiMaker firmware.

## Current Status

| Area | Status | Key gap |
| --- | --- | --- |
| Touchscreen | **Experimental** | Native LVGL UI adds vertical swipe scrolling and horizontal drag sliders; Pause safety, material, leveling Cancel, update UX, and diagnostics remain open. |
| Print service | **Experimental** | One native backend executes USB, local-network Cura/Web/API, and Digital Factory jobs; Pause/Resume and long-soak stability are not release-ready. |
| Web/API/Cura | **MVP** | Adds the stock-missing local-network discovery, upload, monitoring, control, and basic Web UI; connection cleanup, storage UX, security, and failure recovery need work. |
| Python elimination | **In progress** | 76.4% of measured stock Python-service VSZ is removed from the idle stack. All 7 coordinator workstreams have implementation/decision coverage: 3 are closed and 4 await bounded target proof or fixes for material, leveling Cancel, Pause/Resume, diagnostics, and recovery. Native AVR flashing/recovery (beyond the host-only readback verifier) also remains. Python leaves the printer completely only when the Deneb-built image replaces the read-only stock squashfs base image. |
| Resource optimization | **In progress** | Retain lighttpd as the HTTP front end and move more generic HTTP work into it where that improves reliability without exceeding resource limits. |
| Deneb-built image | **Planned; primary direction** | One image built from public upstream sources replaces the stock base. The upstream kernel boots on the printer from RAM; the build recipe, display and touch drivers, installer, and recovery proof do not exist yet. |
| Stock parity and Deneb features | **Planned; after the image rollout** | Deneb does not yet match everything UltiMaker firmware does, such as print thumbnails, the material browser, and the stock start-up and fault pages, and several of its own features are unfinished. Both are picked up when the image rollout is done: the image installs, updates, and recovers on hardware, and printing is proven on it. |
| Modern Marlin | **Planned; last** | The controller keeps UltiMaker's stock Marlin build until the image ships. Deneb's own build with published source follows. |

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
| `.deneb` update package | Installs and audits the native stack |

Implementation does not imply that every workflow is hardware-proven. The
76.4% figure is a measured idle runtime footprint reduction, not a claim that
76.4% of functional de-Pythonization gates are complete; see the
[baseline measurements](docs/evidence/BASELINE_MEASUREMENTS.md). Likewise, the
coordinator count distinguishes implemented replacement coverage from final
target acceptance. Its per-workstream status is recorded in the
[coordinator completion ledger](docs/archive/COORDINATOR_PARITY_COMPLETION_PLAN.md).

## Documentation

Operator install and feature guides are published at
[deneb3d.dev](https://deneb3d.dev/). Planning, evidence, and agent checklists
remain in this repository.

| Need | Document |
| --- | --- |
| Public site | [deneb3d.dev](https://deneb3d.dev/) |
| First install from stock firmware | [Getting started](https://deneb3d.dev/docs/getting-started/) |
| Get-started image downloads | [get-started release](https://github.com/jatmn/Deneb/releases/tag/get-started) (`Deneb_get_started.img`) |
| Cura plugin downloads | [cura-plugin release](https://github.com/jatmn/Deneb/releases/tag/cura-plugin) (`DenebUM2CNetworkPrinting.curapackage`) |
| Updating an existing Deneb install | [Updating](https://deneb3d.dev/docs/updating/) |
| Documentation map | [docs/README.md](docs/README.md) |
| Current work, defects, and priorities | [Project Status](docs/PROJECT_STATUS.md) |
| De-Python, Web, OpenWrt, image, and Marlin plan | [Modernization Roadmap](docs/PLATFORM_MODERNIZATION_ROADMAP.md) |
| Debian/Linux and Windows/WSL cross-build setup | [Debian/Linux Build Environment](docs/WSL_BUILD_ENVIRONMENT.md) |
| Web/API and Cura internals | [Web UI](docs/WEB_UI.md) / [Cura](docs/CURA_INTEGRATION.md) |
| Third-party slicer command/profile rules | [Slicer Compatibility](docs/SLICER_COMPATIBILITY.md) |
| Touchscreen and backend | [UI](ui/README.md) / [IPC](docs/BACKEND_IPC_PROTOCOL.md) |
| Contribution and source provenance | [CONTRIBUTING.md](CONTRIBUTING.md) / [Provenance](docs/SOURCE_PROVENANCE.md) |

Dated investigations are under `docs/evidence/`; superseded plans are under
`docs/archive/`. Neither is a current work queue.

## Install

New printers still on stock UltiMaker firmware need a two-step USB migration:

1. Build and install `Deneb_get_started.img` to enable SSH and the Deneb `.deneb`
   update lane.
2. Build and install `Deneb_Update_<version>.deneb` for the native UI, print
   service, Web/API runtime, and related services.

Host setup and builder invocation are owned by
[Getting Started](docs/GETTING_STARTED.md). Use that file's Step 2 commands
verbatim; this README does not keep a second apt recipe. USB flashing and
later packages are at https://deneb3d.dev/docs/getting-started/ and
https://deneb3d.dev/docs/updating/. Windows/WSL hosts use the PowerShell
builders named there.

## Build

Target binaries require Debian (native or under WSL 2) and the documented MIPS
musl toolchain. Use one complete lane from the [Debian/Linux build guide](docs/WSL_BUILD_ENVIRONMENT.md): native Debian/Linux or a Windows checkout with Debian WSL 2.

### Native Debian/Linux

```sh
# First-install bootstrap package after Getting Started Step 2
bash tools/build-get-started.sh

# Experimental MIPS update package
bash tools/build-update-release.sh
```

### Windows with Debian WSL 2

```powershell
powershell -ExecutionPolicy Bypass -File tools/build-get-started.ps1
powershell -ExecutionPolicy Bypass -File tools/build-update-release.ps1
```

```powershell
# Touchscreen host-stub build
powershell -ExecutionPolicy Bypass -File tools/build-ui-host.ps1
```

A package is valid only when the release wrapper's audits finish successfully.

## Safety and Repository Boundary

Deneb controls motion, heating, networking, and updates. Treat changes as
hardware-affecting until target-proven, and never expose control endpoints to
untrusted networks.

This repository may contain original Deneb code, documentation, build/install
scripts, and compatibility layers. It must not contain proprietary firmware or
extracted filesystems, decompiled source, private keys, device secrets, or
modified firmware images.

## License

Deneb is an independent community project and is not endorsed by UltiMaker.
Original Deneb files are intended to use MPL-2.0 unless stated otherwise. See
[LICENSE](LICENSE), [COMPLIANCE.md](COMPLIANCE.md), [source provenance](docs/SOURCE_PROVENANCE.md), and
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
