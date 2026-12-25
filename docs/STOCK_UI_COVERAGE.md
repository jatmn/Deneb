# Stock UI Coverage

Operator screen catalog: https://deneb3d.dev/docs/touchscreen/

This compares the stock Cygnus touchscreen menus on an UltiMaker 2+ Connect
against the current native Deneb LVGL UI. The stock reference was checked
against the extracted recovery image at `rootfs/home/cygnus/menu`.

> **Scope and plan.** This comparison was made for old Deneb, the stock image
> with a `.deneb` update package on top, and it covers the touchscreen menus
> only. Functional parity with UltiMaker firmware is a project goal. The gaps
> below are closed after the image rollout, in
> [roadmap Phase 6, Part A](PLATFORM_MODERNIZATION_ROADMAP.md#part-a---parity-with-ultimaker-firmware),
> which starts by repeating this comparison against the image for every stock
> function an owner can reach. The update screen described here installs
> `.deneb` packages and is replaced by the image installer
> ([roadmap Phase 4](PLATFORM_MODERNIZATION_ROADMAP.md#phase-4---independent-firmware-product)).

## Interactive image comparison

The [host comparison](evidence/PRODUCT_PARITY_2026-12-12.md) covers
development builds. The [single-file RAM check](evidence/USB_REVIEW_2026-12-14.md)
covered setup, live readings and USB removal during review on one printer.
Repeat the full comparison on the installed image. The detailed catalog
below the table describes earlier packages.

| Owner function | Development state | What remains |
| --- | --- | --- |
| Welcome and first setup | Replaced by the setup wizard | Real first start and persistence |
| Status and fault pages | Missing temperatures show dashes. Real zero readings remain visible. A new fault or file refusal opens its page once from any page, except during setup, factory reset, a running installation or Wi-Fi entry | Check startup, faults and recovery on the installed panel |
| Recovered print and update success | Replaced by an informational [interrupted-print notice and a one-time update notice](evidence/RECOVERED_PRINT_UPDATE_NOTICE_2026-12-14.md) with durable records and host tests. No resume, motion or heating | Power loss and an in-place update on the installed printer. Resume after power loss is an open owner decision |
| USB job choice and preparation | Paged listing and material and nozzle review. [Job admission](evidence/JOB_ADMISSION_2026-12-14.md) has host tests | Installed USB handling, media changes and actual printing |
| Brand, type and color | Present for built-ins and imported profiles with all three names, in alphabetical order. [Grouping, order, paging and saving](evidence/MATERIAL_BROWSER_2026-12-14.md) have host tests | Validate on the actual card and screen |
| Leveling, material change and diagnostics | Guarded actions, USB summary export and a [host example of LAN requests](touchscreen-screens/lan-history.png) | Supervised application checks |
| Digital Factory | Present with local reconnect coverage | Live clients, pairing, remote prints and sustained load |
| Wi-Fi without USB | Replaced by client settings over Ethernet and HTTPS | Real association and fallback |
| Access point and captive portal | Dropped by owner decision | Keep client-only mode |
| Update notice | Replaced by manual stable-version lookup | Production release and target trust store |
| Installation, update and reset | [Host packaging rehearsal](evidence/INSTALLED_LAYOUT_2026-12-14.md) and reset confirmation | Both menu paths, persistence, reset and recovery on hardware |

## Remaining Deneb features

Validate the full screen catalog, Cura failure paths and multi-hour service
load. Complete local and USB file management. Verify card-backed history
and recovery after storage errors on the installed printer. A temporary LAN activity record cannot identify
individual operators. Third-party slicer profiles need real exports and
supervised prints. Feedback sounds are deferred. No buzzer pin is driven.

## Stock Top Level

Stock `MainMenuPage` exposes:

- Select from USB
- Materials
- Maintenance
- Settings
- Printer name/status header
- Digital Factory connection indicator
- Firmware update notification path, which Deneb intentionally does not use

Deneb now exposes:

- Status
- Print from USB
- Material
- Maintenance
- Manual Control
- Temperature
- Settings
- Drag interaction absent from the tap-only stock UI: vertical swipe scrolling
  for long content and horizontal sliders for temperature and lighting controls

## Coverage Matrix

| Stock area | Stock options | Deneb status |
| --- | --- | --- |
| Print | Select from USB, browse, preview, prepare, pause/resume/abort, conflict/error pages | Partial. USB browse, file selection, explicit start controls, pause/resume/abort controls, preheat Stop availability, and abort status cleanup exist. The [network mismatch page](evidence/PRINT_CONFLICT_2026-12-11.md) shows material and nozzle differences separately on the host. The USB review shows a G-code or UFP preview and opens the same [mismatch page](evidence/PRINT_PREPARATION_2026-12-14.md) on the host. On-image proof and richer error pages remain open. |
| Materials | Change material, load material, unload material, set material, move material; import material appears inside Set Material as "Add a new material" | Mostly present. Load/unload/change/move shortcuts exist; Set Material writes stock Generic material GUIDs; Import Material reads USB profiles with the catalog's own parser; on the installed image it uses its own [short read-only mount](evidence/INSTALLED_USB_MEDIA_2026-12-14.md). Set Material browses Generic and imported profiles by brand, type and color ([host evidence](evidence/MATERIAL_BROWSER_2026-12-14.md)). Import is only under Set Material, as in stock. |
| Maintenance | Set nozzle temperature, update firmware, move build plate, level build plate, diagnostics/save logs | Mostly present. Temperature, Deneb package update from USB, move build plate, guided leveling with the calibration card, diagnostics telemetry, Air Manager fan toggle, and stock-shaped log export exist. Deneb intentionally does not install stock UltiMaker firmware updates. |
| Settings | Set nozzle size, network configuration, Digital Factory, frame lighting, factory reset, about | Mostly present. Nozzle size, network info, USB WiFi/Ethernet config import (installed image: its own short read-only mount, host-tested only), Digital Factory status/disconnect/PIN pairing, frame lighting, factory reset, language, and about exist. |
| About | About, printer ID, certifications | Present. Deneb About shows version/project info, stock base version, printer ID, and stock certification text. |
| Startup/status | Welcome/update success, recovered print, faults, cloud state | Partial. Deneb has status and error display, an [interrupted-print notice and a one-time update notice](evidence/RECOVERED_PRINT_UPDATE_NOTICE_2026-12-14.md) (**SOURCE + HOST**). The stock welcome page is replaced by setup. Cloud-state pages are not yet matched, and neither notice is checked on the printer. |

## Historical gaps on the stock-based packages

These are scheduled in
[roadmap Phase 6, Part A](PLATFORM_MODERNIZATION_ROADMAP.md#part-a---parity-with-ultimaker-firmware).
They do not block the image. A gap that
[PROJECT_STATUS.md](PROJECT_STATUS.md#known-defects-and-safety-blocks) lists
as a safety or release blocker does.

1. WiFi setup without a USB stick

   Deneb replaces the stock AP/captive-portal wizard with USB `wifi.txt`
   import. This avoids the stock Tornado wificonnect service. The access
   point is dropped on purpose and does not come back: Deneb is client only.
   Deneb will add a WiFi page to the Web UI, reached over Ethernet (owner
   decision, 2026-12-10; roadmap Phase 6, Part A, item 3). It is not built
   yet. Operator USB import steps:
   https://deneb3d.dev/docs/wifi-setup/ and
   https://deneb3d.dev/docs/ethernet-setup/.

2. Print preparation parity

   Stock has richer UFP/print preparation handling, including thumbnails and
   material/nozzle conflict pages. Deneb requires selecting a USB file before
   starting it. For queued network jobs the full touchscreen compares installed
   and requested material and nozzle values before Continue Anyway or Cancel.
   Its Change Material opens the Material pages while the job waits.
   The USB review shows the preview from a G-code header or a UFP archive,
   or a No preview frame. For a G-code file whose material or nozzle differs,
   Start opens the same comparison page with Cancel and Continue Anyway
   ([evidence](evidence/PRINT_PREPARATION_2026-12-14.md)). On the installed
   build, Save G-code copies a USB G-code file or extracts a UFP model
   to the approved card and opens the saved job for review. Starting
   remains a separate action. The review of a saved job can also delete it.
   RAM provides a read-only preview for both
   formats. This is **SOURCE + HOST** evidence. The
   comparison still needs repetition on the image with real slicer files.

3. Material browser depth

   Stock browses materials by brand, type, and color. Deneb sets Generic
   materials and imports profiles from USB. The interactive build now
   browses the Generic and imported profiles the same way, in alphabetical
   order, and saves the choice through Set Material. The image is built
   from the same Set Material screen. Both are **HOST** evidence only
   ([record](evidence/MATERIAL_BROWSER_2026-12-14.md)); the image still
   needs a check with a real card.

4. Startup and status pages

   The stock fault and cloud-state pages are not matched. Setup replaces the
   welcome page. Deneb shows its own notices for an interrupted print and the
   first start of a new version (**SOURCE + HOST**). The interrupted-print
   notice never offers to resume.

## Implemented Native Replacements And Improvements

### Drag interaction

The stock touchscreen was limited to discrete taps. Scrollable Deneb screens
support controlled vertical swiping, while Temperature, active material
workflows, and Frame Lighting provide horizontal drag sliders. These gestures
manipulate content or a visible control; they do not replace explicit screen
navigation or safety-related actions.

1. Deneb update / install from USB

   Deneb's runtime update screen is Deneb-only. It scans common USB mount
   points for `.deneb` packages, extracts the selected package to `/tmp/update`,
   and runs its `update.sh`. It intentionally does not scan for or install
   UltiMaker `.img` stock firmware updates. No release check is added to this
   screen: it belongs to the retired update-package lane. The image does not
   check for a newer release by itself; it gets a "Check for update" button
   that looks only when pressed (owner decision, 2026-12-10;
   [roadmap Phase 6, Part A](PLATFORM_MODERNIZATION_ROADMAP.md#part-a---parity-with-ultimaker-firmware),
   item 3). The [installed developer build](../image/README.md#installed-service-filesystem)
   can opt in with `--release-check`. The manual stable version lookup
   has host tests and stays off by default.

2. Network configuration

   Deneb now displays printer/network address information and supports USB
   WiFi/Ethernet imports from `wifi.txt` and `eth.txt`. On the installed image the
   touchscreen mounts the drive read-only for each import and checks every
   setting before it changes anything
   ([host evidence](evidence/INSTALLED_USB_MEDIA_2026-12-14.md)). See
   https://deneb3d.dev/docs/wifi-setup/ and
   https://deneb3d.dev/docs/ethernet-setup/.

3. Build plate leveling

   The wizard visits the back, front right and front left wheel and the back
   again at 0.1 mm, as on stock, with Deneb-authored macros. The page names the
   wheel to turn at each stop
   ([emulated run](evidence/LEVEL_CANCEL_2026-12-12.md#wheel-positions-on-the-emulated-printer)).

4. Diagnostics / save logs

   The installed build shows Air Manager presence, build-volume temperature
   and a fan toggle. Its USB export saves a JSON summary with the last fault
   and recent print service events, without settings or LAN history. Scroll down to **LAN requests** or tap the
   **LAN request** badge on Status within 15 seconds to see the five latest
   attempts. The [host examples](TOUCHSCREEN_SCREEN_CATALOG.md) use sample
   data. A routed request can still be refused.

5. Material workflows

   Deneb now exposes all stock material menu entries. Load, unload, change, and
   move run as material actions of the print service. It homes and brings the
   head to the front center before it heats, and a finished load retracts and
   switches the nozzle off ([record](evidence/MATERIAL_FLOW_2026-12-12.md)).
   The page names the hand steps at the feeder. Set Material persists the same
   `ultimaker.option.material_guid` value as stock for Generic materials, and
   Import Material reads USB material profiles with the native catalog
   parser. The installed image reads them through its own short read-only
   mount and saves them on the touchscreen.

6. Digital Factory pairing

   Deneb uses the native `deneb-api digital-factory` command bridge for
   status/connect/disconnect and packages `deneb-dfsvc` as the long-running
   native connector service. The current native Digital Factory screen exposes a
   `Connect` action that starts the service and requests pairing. For an active
   connection or saved binding, `Disconnect` opens a warning. The upper button
   confirms and the original tap position cancels. A changed report or busy
   bridge disables confirmation. Pairing, reconnect, disconnect, rename,
   representative remote printing, and print actions have bounded target
   evidence for their named packages. Broader client and soak coverage remains
   open. See [PROJECT_STATUS.md](PROJECT_STATUS.md) for current blockers.

7. Print-state controls

   Deneb now gates Stop by real print lifecycle state: Stop is disabled on an
   idle boot/home screen, enabled during preheat as well as active printing,
   and cleared after abort completion. Status returns from mismatch/continue
   and abort paths instead of staying stuck on stale Idle or Printing labels.

## Resource Evidence

Touchscreen measurements are retained in
[BASELINE_MEASUREMENTS.md](evidence/BASELINE_MEASUREMENTS.md). They are dated
idle observations, not a fixed screen budget. New screens still require
whole-system memory, CPU, storage, and responsiveness comparison across the
workflows they affect.
