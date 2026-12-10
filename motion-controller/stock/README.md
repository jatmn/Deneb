# Stock motion-controller firmware

`cygnus-marlin.hex` is the firmware of the printer's AVR Mega 2560 motion
controller, exactly as UltiMaker ships it. Deneb did not build or change it.

| Property | Value |
| --- | --- |
| Taken from | `/home/atmel_programmer/cygnus-marlin.hex` inside UltiMaker's firmware image [`UM2C_00100503.img`](https://software.ultimaker.com/releases/firmware/214588/stable/UM2C_00100503/UM2C_00100503.img) |
| SHA-256 | `84c3fbf5247e1637520052cd298830b3f9b8fbeb3e8cc229707e5870b8fef4e5` |
| Build stamp | `Apr  4 2022 13:13:25` |
| License | GPL-3.0-or-later (Marlin); text in [`LICENSES/GPL-3.0-or-later.txt`](../../LICENSES/GPL-3.0-or-later.txt) |

## Source code

UltiMaker built this file, and Deneb does not have its source. Direct requests
for the corresponding source to UltiMaker. Their public Marlin repository is
[`Ultimaker/UltimakerMarlin`](https://github.com/Ultimaker/UltimakerMarlin),
branch `Ultimaker2+Connect`, and it names `support@ultimaker.com` as the
contact. That branch is older than this build and does not contain all of it;
see [Source Provenance](../../docs/SOURCE_PROVENANCE.md#stock-motion-controller-firmware).

Deneb plans to build its own Marlin controller firmware and publish that
source ([roadmap Phase 5](../../docs/PLATFORM_MODERNIZATION_ROADMAP.md)). Until
then it carries this stock file so that a printer can always be returned to
the controller firmware it shipped with.

Do not edit or regenerate the file. The publication-boundary check rejects any
other content at this path.
