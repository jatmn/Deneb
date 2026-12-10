# Deneb Platform Modernization Roadmap

Last updated: 2026-12-09

This is the active sequencing and acceptance-gate document. Current completion,
blockers, and defects belong in [PROJECT_STATUS.md](PROJECT_STATUS.md); dated
execution logs belong in [evidence/](evidence/README.md). Do not append
trial-by-trial completion history here.
This plan covers four related outcomes: remove Python completely, modernize the
Linux distribution and dependencies, produce a Deneb-owned firmware image, and
modernize the AVR Marlin controller firmware. It deliberately avoids in-place
major-version package upgrades on the production printer.

## Direction

The project owner set this direction on 2026-12-09. Where an older document,
checklist item, or plan disagrees, this section wins.

- **One Deneb-built image.** Deneb becomes a single firmware image that the
  project builds from public upstream sources on a current OpenWrt release. It
  contains no UltiMaker application files and no Python. The one
  UltiMaker-built file it carries is the stock motion-controller firmware
  (see the last rule). Python removal is
  finished by shipping that image, not by modifying the stock image further.
- **Old Deneb is retired.** The stock image with a `.deneb` update package on
  top gets no more releases, fixes, or backward compatibility. Its tooling
  stays in the repository for two uses only: the builder loads code onto a
  printer for testing, and the get-started package is the starting point for
  the one-file install, because it is the one package known to install from
  the stock firmware-update screen. The builder, the installer, the
  get-started bootstrap, the stock-file patching, and the stock menu prune
  are deleted together in step 5 of the
  [planned sequence](PROJECT_STATUS.md#planned-sequence), after the one-file
  install of step 4 works.
- **Three install paths, no migration.**
  - UltiMaker firmware to Deneb: a full wipe.
  - Old Deneb to Deneb: the same full wipe. Nothing is carried over.
  - Deneb to a newer Deneb: the installer checks what is on the printer
    against what the new image carries, then updates what is older, or wipes,
    as needed. The rule that decides when an update wipes user data is not
    written yet; the owner approves it before the updater is built.
- **Install route.** A printer on UltiMaker firmware or old Deneb installs the
  image from one file on a USB stick, chosen in the firmware-update screen it
  already has. Bootloader USB recovery with the reset button is the fallback.
  It is proven on hardware before the install file is offered to anyone.
- **The old release process is removed, not adapted.** Nothing builds or
  publishes old Deneb: the rolling `get-started` release and its nightly
  pre-release are stopped, and no `.deneb` package is released on any
  channel. The image gets its own build and release process, built new as
  part of the image work (Phase 4 item 9). Until that exists, Deneb publishes
  no printer firmware.
- **Linux builds in CI.** GitHub Actions builds the release image on Linux. The
  repository carries the OpenWrt pin, configuration, device tree, patches, and
  Deneb packages, never the OS source. There is no Windows or PowerShell build
  path.
- **Client-only networking.** Ethernet and Wi-Fi station as DHCP clients. No
  access point, no DHCP or DNS server.
- **Recovery is never traded away.** The stock bootloader is not replaced.
  Holding the reset button at power-up with a USB stick stays the recovery
  route, and returning to UltiMaker firmware must be proven. UltiMaker's
  printer firmware image is linked, never redistributed.
- **Stock controller firmware first.** The motion controller keeps UltiMaker's
  Marlin build, which the image brings unmodified. It is the only UltiMaker-built
  file Deneb redistributes. It is a GPL-3.0-or-later Marlin build, and it may
  be carried only together with its origin, license text, notice and
  source-request routing, recorded in
  [Source Provenance](SOURCE_PROVENANCE.md). Deneb's own Marlin build, with
  published source, comes last (Phase 5).
- **Deneb flashes the controller itself.** The image has one controller
  flasher, Deneb's own. Installing the image writes the carried controller
  firmware to the board. A later update rewrites it only when the image
  carries a different build.
- **C stays the implementation language.** The printer services are not ported
  to Rust or any other language. The C touchscreen already uses about a tenth
  of the stock Python menu's memory
  ([baseline measurements](evidence/BASELINE_MEASUREMENTS.md)), so a port would
  not make the printer lighter or faster. It would discard the hardware
  evidence behind the current services and delay the image. Rust's
  `mipsel-unknown-linux-musl` target is also Tier 3 (checked 2026-12-09): the
  Rust project neither builds nor tests it. Reconsider only for a single
  network-facing service after the image ships, and only by changing this rule
  first.
- **The Web interface stays.** The local Web UI and its API are an intentional
  Deneb feature, and the image ships them. lighttpd stays the HTTP front end
  (Phase 2). In the image it is built from the OpenWrt packages feed recipe,
  as part of the same source build, instead of Deneb's own static build.

### How to classify work

| Class | Examples | Rule |
| --- | --- | --- |
| Carries over to the image | Pause/Resume safety, material and leveling flows, diagnostics, printer identity, Web/API connection handling, the native AVR programmer, Marlin and slicer contracts | Active. It is proven on the image. Before the image runs the touchscreen UI, the old update package may be used to load code onto a printer for testing. |
| Exists only because of the stock image | Stock Cygnus file patching, the stock menu prune, the `prog.sh.stock` wrapper, stock rollback paths, the Python runtime inventory, the two-stage get-started migration, the `.deneb` update-package installer | Retired. No releases, fixes, or compatibility work. It is deleted in step 5 of the planned sequence, after the one-file install of step 4 works. |
| Needed for the image | Source-build recipe, device tree and drivers, client-only network configuration, image format and installer, factory reset and setup wizard, splash, recovery proofs | Phases 3 and 4. |
| Retired | Windows and PowerShell build tooling, a Windows-native build, access-point or DHCP-server features, a port of the services to another language | Do not add or extend. |

Phase numbers are kept for reference from other documents. They are not the
work order. The order is in
[PROJECT_STATUS.md](PROJECT_STATUS.md#planned-sequence): the image first, then
recovery, the controller flasher, the install file, updates and factory reset,
the application gates on the image, and Deneb's own Marlin build last.

## Starting Point

The stock image is an OpenWrt 18.06 snapshot. The selected initial replacement
baseline is pinned OpenWrt `v25.12.6` (matching Deneb's currently pinned
`ramips/mt76x8` cross-toolchain in `tools/native-dependency-pins.sh`), which
supports the Onion Omega2+ base hardware but is not a printer-specific image.
Initial baseline research (`v25.12.5`), support findings, and source links are
preserved in
[the dated upstream research](evidence/UPSTREAM_PLATFORM_RESEARCH_2026-07-22.md)
and [the stock firmware audit](evidence/FIRMWARE_AUDIT.md).

Do not use `opkg upgrade` to bridge the stock image to the selected baseline.
The kernel, libc/toolchain, package, network, and device-tree boundaries require
a complete replacement image with an independently tested recovery path.

## Release Gates Used By Every Phase

- Reproducible inputs, pinned upstream commits/tags, checksums, and recorded
  toolchain/container version.
- No secrets or vendor images in Git; user-supplied stock artifacts stay local.
- A known-good full flash backup, factory partition backup, U-Boot environment,
  stock controller hex, and documented recovery procedure.
- Serial console access and a tested recovery route before the first flash.
- Functional matrix: boot, display/touch, Ethernet/Wi-Fi, USB, SD storage,
  printer UART/reset, idle, heat, home, print, pause/resume/abort, completion,
  update, rollback, diagnostics, Cura, and Digital Factory where enabled.
- Resource matrix: boot time, RSS/private memory, CPU, sockets, file descriptors,
  threads, log growth, tmpfs/overlay use, and flash/image size.
- One variable class per increment. Kernel/base, Deneb application, and Marlin
  changes are never first introduced in the same hardware test.

## Phase 0 - Truth And Recovery Baseline

1. Capture and periodically refresh `/proc/mtd`, U-Boot environment, kernel
   command line, loaded modules, device tree, GPIO mappings, UARTs,
   framebuffer/input identity, and the full package/process inventory.
2. Save full read-only dumps of U-Boot, environment, factory/calibration,
   firmware, and controller application/bootloader where legally and
   technically permitted.
3. Verify recovery through serial/U-Boot without overwriting production state.
4. Establish a spare-controller or spare-printer test target. Do not make the
   first base-image or Marlin experiment on the only recoverable machine.
5. Re-run the latest no-coordinator matrix and close or reopen every dated
   checklist item.

Exit gate: a written, exercised recovery runbook and a machine-readable hardware
inventory committed without vendor binaries or device secrets.

## Phase 1 - Application Gates That Carry Over To The Image

Scope: close the workflow and controller-recovery gates recorded in
[PROJECT_STATUS.md](PROJECT_STATUS.md). Items 1 to 6 are application behavior
that the image inherits, and they must be closed on the image. Item 7 exists
only for the stock image and is retired.

1. Prove the bounded one-command print stream stops/pauses physical motion in an
   acceptable interval; revise the protocol if the controller planner still
   defeats the bound.
2. Complete material load/unload/change state and physical motion.
3. Fix leveling Cancel to return to a known physical and UI state.
4. Expand material selection to the required stock-compatible brand/type/color
   depth and complete richer thumbnail, material, and nozzle preparation flows.
5. Prove diagnostics, update, reboot-after-complete, reboot-after-abort, USB,
   Cura, Web, and Digital Factory paths with the coordinator disabled.
6. Replace the Python AVR programmer:
   - extend `deneb-motion-firmware-verify` into a target-capable native
     STK500v2 programmer (**SOURCE + HOST** implemented for TTY/`termios2`,
     shared `flock` serial ownership with `deneb-printsvc`, inherited reset
     GPIO pulsing, STK500v2 session handshake, opt-in `--write-flash`, and full
     post-write readback verification);
   - validate the `/dev/ttyS1` UART/STK500v2 and `/dev/gpio/avr_reset`
     ownership, flash write/erase, and verification route on hardware;
   - implement or deliberately omit software-ISP recovery only after a recovery
     risk review;
   - verify MCU identification, flash, verify, failure interruption, bootloader
     restore, and application restore on hardware;
   - the image has no Python and no stock programmer, so it depends on the
     native programmer alone. Old Deneb installs keep the stock
     `/home/atmel_programmer/prog.sh.stock` wrapper they have; no work is done
     on it.
7. Retired: the stock-image bootstrap.
   `packages/ssh-bootstrap/update.sh` patches the stock Cygnus files with
   POSIX `sh` and BusyBox-compatible `awk` instead of embedded Python
   (**SOURCE + HOST** implemented). Its first-install, re-run, and rollback
   checks on stock firmware are no longer pursued. It is deleted with the rest
   of old Deneb.

Exit gate: the target workflow matrix passes with the stock coordinator
disabled, and the native programmer has target proof for controller flash,
verify, and recovery. The only Python file remaining in Git is the bounded
desktop Cura plugin (`cura/`, external Cura API boundary). A printer with no
Python on its flash at all is an image gate (Phase 3 and Phase 4), not a goal
for the stock image.

## Phase 2 - Web/API Hardening And Productization

Architecture decision: retain lighttpd as Deneb's supported HTTP front end.
The stock firmware did not provide this Web UI; lighttpd was deliberately added
with it and is not legacy stock bloat. The boundary is strict: lighttpd owns
HTTP transport and edge concerns; `deneb-api` owns all printer and application
behavior. No printer state, safety policy, Cura semantics, or command execution
moves into lighttpd.

Increment A: instrument the current stack.

- Measure lighttpd, `deneb-api`, and `deneb-mdns` independently at idle, with
  one and multiple SSE clients, Cura polling, multipart upload, and print
  actions.
- Record RSS/private memory, CPU, descriptors, connection states, and recovery
  behavior rather than using VSZ alone.

Increment B: make lighttpd a deliberate edge service.

- Keep static-file GET/HEAD, index handling, and API reverse proxying in
  lighttpd instead of adding general-purpose HTTP serving to `deneb-api`.
- Add cache validators and immutable caching for versioned assets; keep API and
  live status responses no-store.
- Evaluate security headers, request/body limits, per-route timeouts, slow-client
  protection, bounded access logging, and a static maintenance/recovery page.
- Preserve streaming uploads and SSE without buffering entire request or
  response bodies.
- Evaluate TLS termination in lighttpd only if the selected TLS library,
  certificate lifecycle, CPU/RAM cost, and recovery behavior fit the target.
- Keep printer authorization, session decisions, validation, and control-state
  logic in `deneb-api`; do not move safety policy into Web-server configuration.

Increment C: harden the lighttpd/API boundary.

- Fix the observed four-SSE-client REST starvation and post-disconnect
  descriptor/socket retention.
- Establish one authoritative `deneb-api` service owner so restarting the Web
  stack cannot create duplicate API processes.
- Test malformed requests, interrupted uploads, slow readers/writers, reconnects,
  API restarts, maintenance mode, and browser/Cura concurrency.
- Require connection and descriptor counts to return to baseline without a
  reboot.
- After the current boundary is correct, prototype `mod_fastcgi` or `mod_scgi`
  with a reduced API transport adapter. Compare total binary size, module cost,
  RSS, CPU, upload/SSE behavior, disconnect cleanup, and recovery against the
  existing raw-HTTP Unix-socket proxy before choosing a migration.

Increment D: first-class UX.

- Implement the product gaps in `PROJECT_STATUS.md` with browser-level tests and
  hardware-backed workflow tests.
- Keep vanilla Web assets; do not introduce Node, Python, a database, or a
  client framework into the target image.

`deneb-mdns` remains a separate service by default. Merge it only if measurement
shows a meaningful saving and the reduced failure isolation is acceptable.

Exit gate: documented behavior coverage, no known safety-state lies, stable
connection cleanup, and a measured resource regression budget of zero unless
explicitly approved.

## Phase 3 - Reproducible Current OpenWrt Image

1. Pin OpenWrt `v25.12.6` initially (aligned with the current cross-toolchain
   pin in `tools/native-dependency-pins.sh`). Do not develop against moving
   `main`.
2. Add a Deneb source-build recipe and package feed. The repository carries
   only the pin, a configuration seed, the printer device tree, a small patch
   set, default configuration files, and the Deneb packages; GitHub Actions
   fetches OpenWrt at the pinned tag and builds one image on Linux, and the
   same recipe runs on any Linux host. Prebuilt upstream package binaries are
   not sufficient because the `ramips/mt76x8` feed ships no display modules. The
   image contains:
   - Omega2+ ramips/mt76x8 base;
   - Deneb UI, print service, API/web, optional Digital Factory, and tools;
   - the Deneb Web UI, served by lighttpd built in this source build from the
     OpenWrt packages feed recipe, with only the modules the Deneb
     configuration uses;
   - no Python, pip, setuptools, compiler, package feed daemon, LuCI, database,
     or unused server packages;
   - only required USB/MMC/filesystem/network/crypto support;
   - client-only networking: Ethernet and Wi-Fi station as DHCP clients, with
     no DHCP/DNS server, no access-point mode, and no AP-capable Wi-Fi daemon.
3. Port the printer hardware description, starting from
   [the 2026-12-09 target probe](evidence/OPENWRT_6.12_TARGET_PROBE_2026-12-09.md):
   - ILI9341 display driver in SPI mode 0 with display inversion on, and SPI
     pin ownership;
   - FT5422 touch input, including a fix or replacement for the mainline GPIO
     interrupt routing that does not reach GPIO 16;
   - `/dev/ttyS1` controller link at 250000 baud;
   - AVR reset/software-ISP GPIO mapping;
   - backlight on GPIO 19 (the upstream ramips PWM driver does not probe on
     Linux 6.12; keep the pin as GPIO until a working PWM driver owns it) and
     any frame-light/fan GPIO;
   - reset button on GPIO 38 owned by Deneb, with no OpenWrt default action;
   - GPIO numbers as exposed by the new kernel;
   - SD/MMC and persistent data/log partition mounting;
   - factory MAC/calibration and U-Boot environment preservation.
4. Build every Deneb component as a package of that source build. Prefer dynamic
   linking for libc and genuinely shared large libraries only after measuring
   total flash/RSS; keep leaf utilities static when it improves recovery.
   Sharing `libzmq.so.5` (with statically embedded C++ and GCC runtimes) is
   scoped to this phase rather than the legacy OpenWrt 18.06 `.deneb` lane; see
   [the 2026-12-04 MIPS shared ZeroMQ evaluation](evidence/MIPS_SHARED_ZMQ_EVALUATION_2026-12-04.md)
   for the host size/ABI/license record and the remaining target flash, RSS,
   four-client IPC, and rollback gates.
5. Boot non-destructively first. The proven method is a raw kernel image with
   its device tree appended, loaded from USB at the bootloader command line and
   started with `go`; bootloader TFTP is not usable. Validate hardware without
   heating or motion, then progress through the functional matrix.
6. Add a Deneb sysupgrade image and metadata only after the generic OpenWrt
   sysupgrade layout is proven compatible with the actual printer MTD map.
7. Migrate nothing on the first install. Installing the image over UltiMaker
   firmware or old Deneb is a full wipe: no settings, jobs, or files from the
   18.06 overlay are kept or imported. Data handling between Deneb images
   belongs to Phase 4.
8. Prove both recovery routes on hardware before the image is offered to
   users: reset button held at power-up into the unmodified stock bootloader
   with a raw image on USB, and return to UltiMaker stock firmware. The stock
   bootloader is never replaced.
9. Show only the Deneb splash with a boot-progress indication from the first
   frame the display driver can draw.

Exit gate: reproducible Python-free image, safe update/rollback, full target
matrix, and resource results no worse than the legacy Deneb base.

## Phase 4 - Independent Firmware Product

1. Build and prove the install route (decided 2026-12-09). One install file on
   a USB stick, in the package format the stock firmware-update screen
   accepts, wipes the printer and writes the Deneb image. The same file
   installs from old Deneb. Prove bootloader USB recovery with the reset
   button first, on hardware, as the fallback for a failed install and as the
   way back to UltiMaker firmware. The install file is a new file. It is
   built from the get-started package, the one package known to install from
   that screen, and that package stays in the repository until this install
   works. The two-stage get-started migration itself is retired. Every step
   here writes flash and needs the owner's explicit authorization.
2. Replace stock-patching `.deneb` installation with Deneb-owned signed image
   and package/update metadata. A `.deneb` firmware image is the raw sysupgrade
   image with version and signature metadata appended, intended so that the
   same file renamed to `omega2.bin` can be used with bootloader USB recovery
   (to be proven under Phase 3 item 8). The
   installer identifies files by content and also accepts UltiMaker stock
   images and raw Omega/OpenWrt images. It does not accept old `.deneb` update
   packages. An update to a newer Deneb image compares versions and replaces
   only what is older, including the controller firmware.
   Offer firmware installation from USB in the touchscreen advanced settings.
3. Make factory reset return the printer to a freshly installed Deneb: erase
   mutable Linux state, restore the motion controller's stored settings to
   defaults, and start a first-run setup wizard. Trigger it from the
   touchscreen and from a deliberate reset-button hold while Deneb is running;
   holding the button at power-up keeps its bootloader recovery role.
4. Implement A/B or recovery-partition strategy if the flash layout permits;
   otherwise require a tested U-Boot recovery image and atomic-enough update
   procedure.
5. Move mutable printer settings, print files, logs, and history to explicit
   data volumes with versioned migrations.
6. Remove all UltiMaker application files, Python runtime, dormant web assets,
   and proprietary Python packages from the generated rootfs. The unmodified
   stock motion-controller firmware is the one UltiMaker-built file the image
   brings.
7. Retain only interfaces/protocol compatibility needed for Cura, the controller,
   and optional Digital Factory, with clean-room provenance documented.
8. Add SBOM, license/source-offer artifacts, deterministic version identity,
   signed releases, rollback metadata, and factory/official restore instructions.
9. Build the image's release process new: scheduled builds, release
   publication, and release channels. Nothing from the old `get-started`
   release workflow or the `.deneb` package channels is reused. The owner
   decides the channels and what a scheduled build is offered as. Publication
   follows the rule already set in Direction and Phase 3 item 8: the image is
   not offered to users before the install route and both recovery routes are
   proven on hardware.

Exit gate: a clean checkout plus public upstream inputs can build the same Deneb
image without UltiMaker's printer firmware image or an extracted rootfs. The
carried stock motion-controller firmware is the only UltiMaker-built input.

## Phase 5 - Marlin Modernization

The command, response, transport, and slicer boundary is inventoried in
[the Marlin protocol audit](evidence/MARLIN_COMMAND_PROTOCOL_AUDIT.md).
Upstream versions, Connect hardware findings, and community context are
preserved in
[dated upstream research](evidence/UPSTREAM_PLATFORM_RESEARCH_2026-07-22.md).
This phase starts only after native AVR recovery exists and the Linux-side
workflow matrix is stable enough to distinguish controller regressions.

### Compatibility-layer boundary

Minimize the Marlin fork. Add a versioned preflight/translation layer to
`deneb-printsvc` for slicer validation, deterministic rewrites, legacy versus
modern serial transport, wait orchestration, and response normalization.
Prefer modern Marlin's native commands and `ADVANCED_OK` planner/buffer reports.

Do not move hardware authority to Linux. Thermal regulation, endstop and motion
limits, power budgeting, TMC2130 access, flow sensing, watchdogs, emergency
stops, and controller-attached fans/lights remain MCU responsibilities.
Provisioning-only private commands should become compile-time configuration or
bounded controller settings where practical. Any unavoidable Marlin additions
must live in one small Deneb compatibility module rather than changes scattered
through the planner, parser, and safety core.

### Recommended engineering approach

Do not begin by copying `Configuration.h` into Marlin 2.1. Treat this as a board
and protocol port:

1. Preserve and verify the stock `cygnus-marlin.hex` and bootloader recovery.
2. Build `acb22046c69a` reproducibly with a modern pinned AVR toolchain, compare
   the generated behavior/size, and run it in the existing simulator before any
   flash.
3. Freeze the Connect compatibility contract before writing the modern
   dispatch layer. Cover every command ID, case-sensitive parameter, response,
   stop reason, and removed host-owned command. Resolve number collisions
   explicitly; a compiling same-number handler is not compatibility proof.
4. Create a protocol conformance suite from Deneb `printsvc` traces: startup,
   M105/M114/M115, sequence/CRC framing, resend/reject, flow control, error
   strings, homing reports, temperature/topcap fields, power faults, and all
   custom G/M codes Deneb uses.
5. Publish versioned profiles and start/end templates for each supported slicer.
   Add representative generated-G-code fixtures and a preflight validator that
   classifies commands as pass-through, rewritten, Deneb-only,
   controller-private, unsupported, or unsafe/conflicting.
6. Inventory every E2-specific hardware behavior from the UltiMaker branch:
   pins, ADC/ADS101X, PWM, steppers/current, power FET sequencing, board ID,
   watchdog, thermals, endstops, fan/light behavior, bootloader and flash size.
7. Choose between:
   - forward-porting security/reliability fixes into the UltiMaker E2 branch
     first; or
   - adding an E2 board and compatibility protocol layer to Marlin 2.1.
   The first is the lower-risk first increment; the second is the strategic end
   state.
8. Prove a no-motion serial-only build, then cold sensors/endstops, fans/lights,
   one-axis low-speed motion, homing, controlled heat, and finally prints.
9. Require thermal runaway, sensor disconnect, stuck heater, endstop, watchdog,
   power-fail, serial corruption, pause, abort, and recovery tests before normal
   use.
10. Keep Marlin GPLv3 source/build artifacts in a clearly licensed component and
    publish corresponding source with distributed binaries. Deneb's build then
    becomes the default controller firmware, and the stock file stays only as
    the way back to stock.

Exit gate: protocol-compatible modern controller firmware passes the full
fault/print matrix and can be restored through the native AVR recovery tool.
