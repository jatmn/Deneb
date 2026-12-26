# UltiMaker firmware compared with Deneb

This lists every function an owner can reach in UltiMaker 2+ Connect
firmware 1.5.3 and what the Deneb image does instead. It is
[roadmap Phase 6, Part A, item 1](PLATFORM_MODERNIZATION_ROADMAP.md#part-a---parity-with-ultimaker-firmware).

The first comparison was made on 2026-12-23, by reading both sources
(**SOURCE**). Gaps found then are closed or linked below. The rows marked
**emulated** also ran in the installed image on an
[emulated printer](evidence/INSTALLED_IMAGE_EMULATION_2026-12-24.md)
(**HOST**). No row has been repeated on a printer that runs the installed
image. The [guide](https://deneb3d.dev/docs/touchscreen/) shows the screens.

| Word | Meaning |
| --- | --- |
| Present | Same function, same use |
| Replaced | Another design for the same use |
| Extended | Present, and does more than UltiMaker firmware |
| Missing | Deneb does not have it. No row has this state now |
| Dropped | Not wanted, by owner decision |
| Owner | Built or planned, waiting for an owner decision or a hardware proof |

## Start-up, status and idle

| Function | UltiMaker firmware | Deneb | State |
| --- | --- | --- | --- |
| First start | Two welcome pages | Setup wizard for language, card, network and access | Replaced, emulated |
| Motion at start | Homes all axes at every start | Asks the controller for its state. Moves home when they need to | Replaced, emulated |
| Controller firmware | Checked and written at every start | Read back at start. Writing on a mismatch is [built but off](https://github.com/jatmn/Deneb/issues/739) | Owner |
| Status | Name, cloud state and a ready text | Home and Status with live temperatures and connection state | Extended, emulated |
| Missing microSD card | Fault page | Storage state and what to do. Saved jobs are unavailable | Replaced, emulated |
| Dimming | Backlight falls to 5 % | The picture is shaded in three steps when idle and cold. The backlight stays on | Replaced, emulated |
| After an update | One page | [One notice](evidence/RECOVERED_PRINT_UPDATE_NOTICE_2026-12-14.md) with both versions | Present, emulated |
| Newer firmware | Hourly check and a popup | A button that looks only when pressed, in builds with `--release-check` | Dropped as an automatic check |
| Interrupted print | Asks to clear the plate | [Turns the heaters off](evidence/SERVICE_RESTART_2026-12-24.md), names the print and how far it got, and asks to clear the plate | Extended, emulated. Resume after power loss: Owner |
| Languages and sounds | None | Seven languages, optional touch sounds and start melody | Extended, languages emulated |
| Print history | None on the screen | On the touchscreen and in the Web UI | Extended, emulated |

## Printing

| Function | UltiMaker firmware | Deneb | State |
| --- | --- | --- | --- |
| Browse USB | Folders, `.ufp` and `.gcode` | Same | Present, emulated |
| Preview | Picture, material and time | Also the nozzle, and pictures from G-code. A `.ufp` is saved to the card first | Replaced, emulated |
| USB drive during a print | Can be removed once the print moves start | A `.gcode` file is read from the drive until the end. The review says so and offers **Save G-code** | Replaced, emulated |
| Other material or nozzle | Two pages, stop or go on | One page with both, **Cancel** or **Continue Anyway** | Replaced, emulated |
| Too large for the printer | Checked for `.ufp` | Checked for `.ufp` and `.gcode`, with the reason | Extended, emulated |
| Commands outside the reviewed set | Not checked | A [fixed list](SLICER_COMPATIBILITY.md#job-checks-in-the-full-print-service), such as `G10` and `M92`, is [refused](evidence/JOB_ADMISSION_2026-12-14.md) before heating or moving. Any other one prints with a warning, unless **G-code warnings** is set to **Reject job** | Extended, emulated |
| Preparation | Home, plate, nozzle, prime | Same order. The prime leaves out the [`G10` moves](evidence/GENERATED_G10_2026-12-11.md) that this controller does not know | Present, emulated |
| Heating time limit | Plate 30 minutes, nozzle 3 minutes | Same limits | Present, emulated |
| Progress | Picture, material, total and remaining time | Same, with live temperatures | Extended, emulated |
| Pause and Resume | Retracts, lifts, parks at the front left, cools the nozzle, purges and returns | [Retracts, lifts, parks and cools the nozzle](evidence/PAUSE_PARK_2026-12-23.md). Resume gives back what was pulled back, without a purge. Holds in place when the position is not certain | Present, emulated |
| Material change during a pause | In the pause menu | [**Material** on Status](evidence/PAUSE_MATERIAL_2026-12-24.md). Resume waits until someone has confirmed what is loaded | Present, emulated |
| Stop | Asks, then retracts, homes and cools | Asks, then cools. The head stays where it is, because Stop must not depend on a known position | Replaced, emulated |
| Finish | Cools, retracts, homes and lowers the plate | Same | Present, emulated |
| Print removal | A question after cooling down | Blocks new prints and motion until **Print removed**, also after a restart | Extended, emulated |
| Saved jobs | None | List, review, start and delete on both screens | Extended, emulated |

## Material

| Function | UltiMaker firmware | Deneb | State |
| --- | --- | --- | --- |
| Head position for loading | Moves to the front | [Lowers the plate, homes and moves to the front](evidence/MATERIAL_FLOW_2026-12-12.md#head-position-and-hand-steps-on-the-emulated-printer) before it heats | Present, emulated |
| Load, unload and change steps | Tells the owner to open the feeder and push the filament by hand | Same steps before the feeder moves. **Done** ends a load, and a print [asks](evidence/MATERIAL_FLOW_2026-12-12.md#a-selected-material-before-a-print) until someone has confirmed what is loaded | Extended, emulated |
| Move material | Forward and back at temperature | 1 mm steps once the temperature is confirmed, also in the Web UI | Present, emulated |
| Material list | 10 Generic and 64 UltiMaker materials with their temperatures | [10 Generic and 73 UltiMaker materials](evidence/BUILT_IN_MATERIALS_2026-12-24.md) and imported profiles with their temperatures, by [brand, type and color](evidence/MATERIAL_BROWSER_2026-12-14.md) | Extended, emulated |
| Import | `.ufp` materials from USB | `.ufp`, `.umm`, `.xml`, `.fdm_material` and `.material` from USB, and materials from Cura | Replaced, emulated |

## Maintenance

| Function | UltiMaker firmware | Deneb | State |
| --- | --- | --- | --- |
| Heat by hand | Nozzle only. Off when the page closes | Nozzle and plate. Stays on after leaving the page and goes off after [30 minutes without use](../website/content/docs/touchscreen.md#materials-and-temperatures) | Replaced, emulated |
| Move the plate | Homes, then moves below the nozzle | X, Y and Z in 1, 10 and 50 mm steps. Homes first when the position is not known, the plate before the head, and stops at the ends of each axis | Replaced, emulated |
| Leveling | Three wheels, 0.1 mm | [Same points and height](evidence/LEVEL_CANCEL_2026-12-12.md#wheel-positions-on-the-emulated-printer), and the page names the wheel to turn | Extended, emulated |
| Nozzle size | Four sizes | Same, after a question | Present, emulated |
| Diagnostics | Air Manager, chamber temperature and fan switch | Same | Present |
| Logs to USB | Seven days of logs and settings | A [short file](evidence/DIAGNOSTIC_SUMMARY_2026-12-12.md) with the state, the last fault and recent events, without names, addresses or settings. Also in the Web UI | Replaced, emulated |

## Settings, network, faults and remote use

| Function | UltiMaker firmware | Deneb | State |
| --- | --- | --- | --- |
| Frame light | On by default, on or off | On by default, with brightness | Extended, emulated |
| Wi-Fi setup | Access point and captive portal | On the touchscreen, from USB and in the Web UI | Dropped and replaced |
| Ethernet | Automatic | Automatic, or fixed from USB | Extended, emulated |
| About | Printer ID and certification | Same, with licenses and source offer | Extended, emulated |
| Faults | ER number, and a button if it can recover | ER number, the controller's words and advice, on both screens | Extended, emulated |
| Fault during a print | Print ends, heaters off | Same, and the readings stay live. The shutdown needs a [working serial link](FAULT_POLICY.md#best-effort-shutdown) | Present, emulated |
| Digital Factory | Pair, reconnect, disconnect, remote print and actions | Same | Present. The image has not used a real account |
| Remote firmware update | From Digital Factory | None. Updates come from USB | Dropped |
| Firmware from USB | Installs UltiMaker firmware | Checks and names the file. Installing is off until recovery is proven on a printer | Owner |
| Factory reset | Yes | Page with the reason why it is off | Owner |
| Reformat the card | Yes | Page with the reason why it is off | Owner |
| Cura over the local network, REST API and Web UI | None | Yes | Extended, emulated |

## Differences that stay

- The Z motor stays on while the plate heats, so its position stays valid.
  UltiMaker firmware releases it and homes Z again.
- A `.gcode` file without size data is accepted. UltiMaker firmware
  refuses such a `.ufp`.
- Neither firmware compares a print file's temperatures with a limit of
  its own. The controller stops at 365 °C (nozzle) and 200 °C (plate).

## Resource evidence

[Baseline measurements](evidence/BASELINE_MEASUREMENTS.md) hold the dated
idle figures. New screens still need a whole-system comparison of memory,
CPU, storage and response.
