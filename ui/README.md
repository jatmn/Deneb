# Deneb Touchscreen UI

Replacement touchscreen UI for the UltiMaker 2+ Connect.
Replaces the stock Python/Cygnus menu with a lightweight native LVGL C implementation.

## Target Hardware

- MT7688 MIPS 24KEc (OpenWrt / Onion Omega2+)
- ILI9341 320x240 SPI TFT (RGB565, /dev/fb0)
- FocalTech FT5422 touch controller on I2C (evdev /dev/input/event0)
- 124 MB RAM

## Touch Interaction

The stock touchscreen firmware accepted discrete taps only. Deneb adds direct
drag interaction in both axes:

- Vertical swipe-to-scroll for menus, file lists, and content extending beyond
  the 320x240 viewport.
- Horizontal drag sliders for nozzle and bed temperature, material-workflow
  temperature, and frame-light brightness.

The target evdev driver samples touch input every 8 ms, begins a scroll after
6 pixels of movement, and uses a small bounded throw suited to the small
panel. Scrollable views show an automatic scrollbar with elastic overscroll and
momentum disabled.

These gestures manipulate content and controls. They do not provide global
left/right screen navigation; changing screens still uses visible buttons and
the Back control.

## Resource Evidence

The [baseline measurements](../docs/evidence/BASELINE_MEASUREMENTS.md)
cover specific builds and workflows. Remeasure the complete system across
each affected workflow before using a component measurement as a budget.

## Architecture

```
ui/
  CMakeLists.txt                        Build system
  cmake/
    mipsel-musl-toolchain.cmake         Cross toolchain (OpenWrt musl)
  config/
    lv_conf.h                           LVGL v9 config (RGB565, libc allocator)
  init/
    deneb-ui.init                       Retired test-package init script
  installer/
    update.sh                           Retired test-package installer
  locales/
    en.json, nl.json, de.json, fr.json  Translations
    zh-Hans.json, en-pirate.json, en-1337.json
  lib/
    lvgl/                               LVGL v9.6 maintenance commit pinned by Git
  src/
    main.c                              Entry point, main loop
    app_fonts.c / app_fonts.h           Montserrat + generated i18n fallbacks
    locale.c / locale.h                 JSON i18n loader
    screen_mgr.c / screen_mgr.h         Navigation stack
    backend_comm.c / backend_comm.h     ZMQ IPC client
    usb_media.c / usb_media.h           Image USB identity and the only USB mounts
    net_utils.c / net_utils.h           Shared USB network config helpers
    wifi_setup.c / wifi_setup.h         wifi.txt import and UCI apply logic
    eth_setup.c / eth_setup.h           eth.txt import and UCI apply logic
    tls_fingerprint.c / tls_fingerprint.h  Web UI certificate fingerprint (read-only)
    ui_theme.h                          Cygnus Observatory palette and style helpers
    drivers/
      fb_driver.c / fb_driver.h         /dev/fb0 mmap (Linux target)
      touch_driver.c / touch_driver.h   evdev touchscreen (Linux target)
      fb_driver_stub.c                  Host build stub
      touch_driver_stub.c               Host build stub
    screens/
      screen_home.c                     Main menu
      screen_status.c                   Live status from native deneb-printsvc
      screen_print.c                    USB file browser + print control
      screen_print_conflict.c           Material/nozzle mismatch confirmation
      screen_material.c                 Material workflows
      screen_maintenance.c              Maintenance menu
      screen_jog.c                      X/Y/Z jogging + bed control
      screen_temp.c                     Temperature control + cooldown
      screen_error.c                    ER code display
      screen_settings.c                 Settings menu
      screen_language.c                 Language selector
      screen_setup.c                    First-run setup
      screen_admin.c                    Access and storage
      screen_sd_format.c                microSD reformat confirmation
      screen_web_pair.c                 One-use code for Web setup
      screen_image_update.c             Read-only image discovery
      screen_image_reset.c              Image reset confirmation
      screen_update.c                   Retired test-package updater
      screen_network.c                  Network status/setup actions, certificate fingerprint
      screen_digital_factory.c          Digital Factory controls
      screen_level.c                    Build plate leveling macros
      screen_diagnostics.c              Diagnostics/log export
      screen_frame_lighting.c           Frame lighting controls
      screen_nozzle_size.c              Nozzle size setting
      screen_factory_reset.c            Retired test-package reset
      screen_set_material.c             Material selection/import
      screen_about.c                    Version, license, credits
    fonts/
      deneb_font_i18n_*.c               Generated exact-subset locale fonts
  build-package.sh                      Test-package builder used by the release wrapper
  wifi.txt.example                      Example WiFi USB import file
  eth.txt.example                       Example Ethernet USB import file
  README.md                             This file
```

## Build Prerequisites

Run commands from the repository root. Initialize the pinned LVGL submodule
with `git submodule update --init ui/lib/lvgl` before building.

### Deneb image

The [OpenWrt UI package](../image/packages/deneb-ui/Makefile) selects the
touchscreen build options and installs the image's init script and locales.
Follow the [Linux image build instructions](../image/README.md#building-locally-on-linux).

- The default RAM monitor (`bash image/build.sh`) always opens **Status**.
- The [interactive RAM preview](../image/README.md#interactive-ram-preview)
  opens **Setup** on every boot. Once setup is complete, restarting just
  the UI opens **Status** until the printer reboots.
- The installed profile opens **Status** if it finds a valid saved setup
  marker. Otherwise it opens **Setup**.

Build the interactive preview with `bash image/build.sh --interactive-ram`
from the repository root with a fresh work directory and no target cache.
Both RAM builds disable printer commands.

### Host build (for code testing, no display)

Host builds are Linux builds with stub drivers. Visual Studio/MSVC is not a
supported toolchain for Deneb C targets. Builds with the pinned LVGL sources
use the host `patch` utility, which Debian's `build-essential` provides.

```bash
cmake -S ui -B build/ci-ui -DBACKEND_COMM_STUB=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build/ci-ui --parallel
ctest --test-dir build/ci-ui --output-on-failure --no-tests=error
```

### Test-package build (MIPS musl)

The retired two-file install's `.deneb` package is for developer tests only.
Stock firmware requires the bootstrap before it can accept this package.
Follow the [Debian/Linux prerequisites and verification steps](../docs/BUILD_ENVIRONMENT.md),
including the static Mbed TLS setup. The commands below assume those host
dependencies are present.

```bash
# First run only: install the pinned toolchain and mbedTLS
bash tools/setup-linux-build.sh "$PWD"

# First run only: fetch/build release dependencies
bash tools/build-update-release.sh --rebuild-zmq --rebuild-lighttpd

# Later builds
bash tools/build-update-release.sh
```

Require a successful wrapper audit and verify the package and USB copy
against the post-audit checksum. Flashing requires owner authorization.

### Installation

The [retired test installer](installer/update.sh) backs up the stock init
scripts, disables the stock menu and `compile_all`, and prunes the Python
touchscreen files while keeping shared settings. It installs Deneb's UI,
locales, print service, Digital Factory connector and Web stack. The
printserver shim hands off to the native service and the coordinator
shim prevents stock startup. The installer disables the access point,
captive portal and AP-side network services, hides the old Web assets
and switches setup to USB import. It reboots after a successful audit.

## Interactive RAM preview

**Keep USB storage disconnected until the bootloader command prompt is
confirmed.** The bootloader can enter USB firmware recovery on timeout, even with a read-only stick.
In the [RAM preview](../image/README.md#menus-and-storage-in-one-ram-session),
**Print from USB** temporarily mounts the first partition (`/dev/sda1`) of
one trusted FAT drive read-only for each scan or review. Remove the stick
directly when done.
Removing or replacing it clears the selection. Printing, heating and motion
are disabled.

**Maintenance → Update Firmware → Scan USB** identifies root files by
content, not by name. It counts Deneb images, UltiMaker firmware, raw
OpenWrt images, old `.deneb` packages and oversized images, lists the
refused kinds and shows UltiMaker firmware, confirmed by its SHA-256, with
a red warning. It verifies no signature, because the image has no
verifier yet, and it installs nothing.

## Network Setup

The RAM preview shows network status and disables imports. For builds with
USB import enabled, see the [WiFi](https://deneb3d.dev/docs/wifi-setup/) and
[Ethernet](https://deneb3d.dev/docs/ethernet-setup/) guides and the templates
[`wifi.txt.example`](wifi.txt.example) and [`eth.txt.example`](eth.txt.example).

## Backend IPC

The UI uses the [ZeroMQ contract](../docs/BACKEND_IPC_PROTOCOL.md) with
native `deneb-printsvc`.

- Status: SUB on tcp://127.0.0.1:5555, topic "10001"
- Commands: REQ on tcp://127.0.0.1:5556 (disabled by `DENEB_STATUS_ONLY`)

Command format: `COMMAND<json_payload`
- `GCODE<["M140 S60"]` - Send a JSON array of G-code lines
- `MACRO<{"macro":"home_and_center_head.gcode"}` - Run macro
- `REVIEWED_JOB` starts a [reviewed local file](../docs/BACKEND_IPC_PROTOCOL.md#commands). Queued jobs still use `JOB`.
- `PAUSE<{}` / `RESUME<{}` / `ABORT<{}` - Print control
- `CANCEL_MANUAL<{"operation":"<id>"}` - Cancel an active manual/macro operation

## Digital Factory Bridge

The touchscreen calls `/usr/bin/deneb-api digital-factory` locally for
connect and disconnect requests. Native `deneb-dfsvc` owns the cloud
connection and publishes the status and PIN. The RAM preview disables pairing.

The [image package](../image/packages/deneb-dfsvc/Makefile) installs
`/etc/init.d/deneb-dfsvc`, disabled by default. On **Connect**, the API
creates the pairing request, enables the service and starts it. **Retry
connection** requests another connection without first clearing the stored
binding. Both actions share the lock with [Disconnect](src/screens/screen_digital_factory.c),
which opens a warning. Choose **Disconnect** above **Cancel** to confirm.
Tapping the same spot again cancels. After a successful disconnect, the
touchscreen clears the cluster setting, stops the service and disables it.
See [project status](../docs/PROJECT_STATUS.md) for target coverage.

## Screen Navigation

This map shows the interactive screens in source. The RAM preview locks
unavailable actions. The image's reset screen cannot erase data.

```
Home (Deneb)
  +-- Status        (live temps, progress, position)
  +-- Print from USB (file browser, select/review/start, pause/resume/cancel)
  +-- Material      (change/load/unload/set/move/import entry points)
  +-- Temperature   (nozzle/bed set, cooldown)
  +-- Manual Control (X/Y/Z jog, bed up/down, home)
  +-- Maintenance
        +-- Temperature
        +-- Update Firmware (read-only image scan)
        +-- Move Build Plate
        +-- Level Build Plate
        +-- Diagnostics
  +-- Settings
        +-- Language (EN/NL/DE/FR/ZH-Hans/Pirate/1337)
        +-- Set Nozzle Size
        +-- Network
              +-- Hostname
              +-- WiFi status
              +-- Ethernet status
              +-- WiFi on/off switch
              +-- Load WiFi Settings from USB
              +-- Load Ethernet Settings from USB
              +-- Reset Ethernet to DHCP
        +-- Access and storage
              +-- Web UI pairing code
              +-- Reformat microSD
        +-- Digital Factory
        +-- Frame Lighting
        +-- Factory Reset
        +-- About Deneb
        +-- Check for update (installed developer builds with --release-check)
```

See the [interactive image comparison](../docs/STOCK_UI_COVERAGE.md#interactive-image-comparison)
for stock menu coverage and remaining gaps.

For visual reference, see https://deneb3d.dev/docs/touchscreen/. Host-capture
regeneration is in
[`docs/TOUCHSCREEN_SCREEN_CATALOG.md`](../docs/TOUCHSCREEN_SCREEN_CATALOG.md).

## Locale Support

JSON locale files in /etc/deneb/locales/ on the device.
Supported: en, nl, de, fr, zh-Hans, en-pirate, en-1337.
Set via Settings > Language or: `uci set deneb.system.language=de && uci commit deneb`

Montserrat uses a two-bit Deneb fallback for translated text. The host
`deneb-font-tests` check renders the letters in every catalog and the built-in
English text at all three sizes. Normal builds use the checked-in bitmaps.

The fallback is a CJK face. It draws the typographic apostrophe (U+2019) and
the one-character ellipsis (U+2026) as wide as an ideograph, which leaves a
gap inside a word. Write `'` and `...` in the catalogs. The same check
rejects any other fallback glyph of that width below the CJK range. Both
glyphs stay in the fallback through
[`font_staged_labels.json`](tests/font_staged_labels.json), so a file name
that carries them is still drawn.

To refresh the subsets, download the Noto Sans CJK SC Regular OTF and the
bundled LVGL converter archive from the [source inventory](../docs/SOURCE_PROVENANCE.md).
With the pinned LVGL submodule, Bun 1.5.0 and jq available, run this from the
repository root. Omit `--write` to check for byte-identical output.

```sh
bash tools/render-touch-fonts.sh NotoSansCJKsc-Regular.otf lv_font_conv-1.5.3.tgz --write
```

## License

MPL-2.0 (original Deneb code). LVGL is MIT licensed. libzmq is MPL-2.0.
