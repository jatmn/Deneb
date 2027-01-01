# Deneb Platform Modernization Roadmap

Last updated 2026-12-14

Use the [project dashboard](PROJECT_STATUS.md#planned-sequence) for work
order and status. This roadmap defines the goals, decisions and acceptance
criteria. [How to classify work](#how-to-classify-work) maps the eight steps
to the phases below. Keep test history in [evidence](evidence/README.md).

## Goals

Deneb is finished when all six of these are true. Goals 1 to 3 are the image
rollout and come first. Goals 4 and 5 are picked up when the rollout is done.
Goal 6 is last.

1. **Its own image.** One firmware image that the project builds from public
   upstream sources on a current OpenWrt release, with no UltiMaker
   application files.
2. **No Python.** Nothing on the printer runs or contains Python, and every
   image build checks that.
3. **A way back.** An owner can recover a failed install and can return the
   printer to UltiMaker firmware, and both are proven on hardware.
4. **Functional parity with UltiMaker firmware.** An owner can do on Deneb
   everything they could do on UltiMaker firmware, except what the project
   owner has decided to drop
   ([Phase 6, Part A](#part-a---parity-with-ultimaker-firmware)).
5. **Deneb's own features.** The features Deneb adds to the printer, both the
   ones already built and the ones planned, are finished and proven on the
   image ([Phase 6, Part B](#part-b---denebs-own-features)).
6. **Its own controller firmware.** The motion controller runs a Deneb build
   of maintained Marlin with published source (Phase 5).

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
    against what the new image carries, and updates what is older. An
    update from one Deneb image to a newer one keeps the user's data
    (owner decisions, 2026-12-10): settings, passwords, and everything on
    the SD card. A factory reset erases settings, passwords, and what Deneb
    keeps on the card: print files, print history, the material catalog,
    and logs. Other files on a card that is used as it is stay. The SD card
    reformat option erases the whole card. The two installs above carry no
    setting and no password over.
- **Install route.** A printer on UltiMaker firmware installs the image
  from one file on a USB stick, chosen in the stock firmware-update screen.
  A printer on old Deneb installs it by bootloader USB recovery with the
  reset button: old Deneb's update screen is not an install route (owner
  decision, 2026-12-22). The same recovery is the fallback for a failed
  install. It is proven on hardware before the install file is offered to
  anyone.
- **A first install has no authentication step (owner decision,
  2026-12-22).** UltiMaker firmware runs an install file unchecked, and
  Deneb does not control that firmware. The user copies the file to a USB
  stick and nothing more is asked of them. Each release publishes the
  SHA-256 of the install file for anyone who wants to compare it. On the
  printer the package checks the image's digest, which finds a damaged
  file and not a forged one. An installed Deneb checks the signature of
  every later update itself.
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
  flasher, Deneb's own. After a first install Deneb reads the controller
  back and writes the carried firmware only if the controller holds
  something else (owner decision, 2026-12-22). A controller that already
  matches is never written. A later update rewrites it only when the image
  carries a different build.
- **Parity and features follow the rollout.** The rollout ships what the
  application does today, with the safety and release blockers closed. The
  remaining gaps against UltiMaker firmware and the rest of Deneb's feature
  work are [Phase 6](#phase-6---stock-parity-and-deneb-features), step 7 of
  the planned sequence. They are not dropped, and they do not delay the
  image. Source and host work on them may come earlier; their proof on a
  printer waits for the rollout. A gap that
  [PROJECT_STATUS.md](PROJECT_STATUS.md#known-defects-and-safety-blocks)
  lists as a safety or release blocker is the exception: it is closed before
  the image is offered to users.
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
  The Web UI is on after an install. A touchscreen setting switches it off
  (owner decision, 2026-12-10; Phase 6, Part B).

### How to classify work

| Class | Examples | Rule |
| --- | --- | --- |
| Carries over to the image | Pause/Resume safety, material and leveling flows, diagnostics, printer identity, Web/API connection handling, the native AVR programmer, Marlin and slicer contracts | Active. It is proven on the image. Before the image runs the touchscreen UI, the old update package may be used to load code onto a printer for testing. |
| Exists only because of the stock image | Stock Cygnus file patching, the stock menu prune, the `prog.sh.stock` wrapper, stock rollback paths, the Python runtime inventory, the two-stage get-started migration, the `.deneb` update-package installer | Retired. No releases, fixes, or compatibility work. It is deleted in step 5 of the planned sequence, after the one-file install of step 4 works. |
| Needed for the image | Source-build recipe, device tree and drivers, client-only network configuration, image format and installer, factory reset and setup wizard, splash, recovery proofs | Phases 3 and 4. |
| Stock parity and Deneb features | Print thumbnails, stock conflict and error pages, the material browser, Web UI file management, remote-control authorization, third-party slicer profiles | Phase 6. Source, host tests and emulation may come earlier; proof on a printer starts when the rollout is done. A safety or release blocker is not in this class: it carries over to the image and is closed before release. |
| Retired | Windows and PowerShell build tooling, a Windows-native build, access-point or DHCP-server features, a port of the services to another language | Do not add or extend. |

Phase numbers are kept for reference from other documents. They are not the
work order. The order is in
[PROJECT_STATUS.md](PROJECT_STATUS.md#planned-sequence): the image first, then
recovery, the controller flasher, the install file, updates and factory reset,
the application gates on the image, stock parity and Deneb's features, and
Deneb's own Marlin build last.

| Step of the planned sequence | Where its gates are written |
| ---: | --- |
| 1. Build the image in CI | Phase 3 items 1 to 5, as far as [Step 1 in detail](#step-1-in-detail) says |
| 2. Prove recovery and the return to UltiMaker firmware | Phase 3 item 8 |
| 3. Prove the controller flasher | Phase 1 item 6 |
| 4. One-file install | Phase 4 item 1, Phase 3 items 6 and 7 |
| 5. Updates, release process, factory reset, setup wizard, splash | Phase 4 items 2 to 12, Phase 3 item 9 |
| 6. Application gates on the image | Phase 1 items 1 to 3 and 5, Phase 2 increments A to C, and the soak row of [PROJECT_STATUS.md](PROJECT_STATUS.md#in-progress) |
| 7. Stock parity and Deneb's features | Phase 6 |
| 8. Deneb's own Marlin build | Phase 5 |

A phase's exit gate says when that phase is finished. It does not hold back a
later step: the planned sequence alone decides what starts when. Phase 3, for
example, is finished only when the full target matrix passes in step 6, and
the install and update work of Phase 4 starts well before that.

Phase 0 is not a step of its own. Its items 1 and 2 were done for one printer
by [the 2026-12-09 target probe](evidence/OPENWRT_6.12_TARGET_PROBE_2026-12-09.md);
the dumps stay with the tester. Item 3 and the recovery runbook of its exit
gate are step 2. Item 5 is step 6.

Item 4 says what protects the one printer; there is no spare. Step 1 does
not write flash at all: a RAM boot writes nothing, the device tree marks the
`firmware` partition read-only, and the installed firmware starts again at
the next normal boot. The probe ran this way: the installed firmware ran
again after each test, and the flash content it compared was unchanged. The
owner authorizes each test on the printer. The conditions of item 4 apply
from step 2, the first step that writes flash.

## Open Owner Decisions

Hardware authorization is separate. Record unresolved owner choices here
and pause only the work that depends on them. Once decided, move the
decision to its requirement.

Pending as of 2026-12-15, all left open by the [factory reset steps](evidence/IMAGE_FACTORY_RESET_2026-12-14.md):

- **Controller defaults on reset.** Item 3 requires restoring the motion
  controller's stored settings, but the repository has no established
  safe command for it. This roadmap entry, not the reset record, proposes
  a candidate: the upstream Marlin pair `M502` (reset settings to the
  firmware's compiled defaults) then `M500` (save them to EEPROM). That
  description comes from upstream Marlin's documented G-code behaviour.
  Nothing in the repository verifies it against the carried controller
  firmware, including whether either command can move or heat. `M500`
  would write the controller's EEPROM. Until the owner approves a
  command, the reset prompt never offers Confirm.
- **Lock after a failed step.** The disabled reset path now blocks new
  print and upload leases for the rest of the boot. **HOST** tests kill
  the touchscreen between switching SSH off and erasing files and check
  that reopening the prompt cannot start another reset. A failure in the
  first step can still leave SSH on or off. Confirm this policy before
  enabling reset and verify exclusion across a procd respawn on hardware.
- **Enabling reset in images.** No image links the reset steps. Enable
  them only after recovery is proven on hardware (step 2) and both the
  controller command and the lock policy above are decided.

Also pending, left open by the
[microSD reformat record](evidence/SD_CARD_REFORMAT_2026-12-14.md):

- **Formatter for the microSD reformat option** (2026-12-14). The option
  on both screens and its owner in `sd_card.c` exist. An
  [experimental formatter](../image/README.md#reformatting-the-microsd-card)
  uses OpenWrt's `mke2fs` and runs in the worker that received the
  request, the touchscreen or `deneb-api`. It ran on a
  virtual card only, and the image recipes leave it off. The owner has
  not chosen it. Choose the tool: `mke2fs`, with its flash cost measured,
  BusyBox `mkfs` applets, or Deneb's own C code. With it, choose which
  process formats: the Web route asks the touchscreen to format, or
  `deneb-api` may unmount and mount the card itself, as the experimental
  formatter does. Until both are decided, standard builds define no
  backend, and both screens say formatting is not available
  ([record](evidence/SD_CARD_REFORMAT_2026-12-14.md#open-owner-decision)).

Also pending, from Phase 6 Part A item 2
([print preparation record](evidence/PRINT_PREPARATION_2026-12-14.md)):

- **Should a material or nozzle mismatch block a print?** (2026-12-14.)
  The USB and network mismatch pages warn and offer Cancel or Continue
  Anyway. UltiMaker firmware also lets the owner go on
  ([comparison](STOCK_UI_COVERAGE.md#printing)). Until the owner decides,
  Deneb keeps warn and confirm. Blocking would remove Continue Anyway from
  both pages.

Also pending, from Phase 6 Part A item 3 (Check for update).

- **Public release checks.** Public builds still need a decision on
  enabling the manual check by default and whether to require a separately
  signed reply. The installed developer option is defined in
  [Phase 6, Part A](#part-a---parity-with-ultimaker-firmware).

Also pending, left open by the
[touchscreen install flow](evidence/IMAGE_INSTALL_FLOW_2026-12-14.md):

- **Reinstalling or downgrading Deneb from the touchscreen.** The
  [host recorder](../image/README.md#install-from-usb-on-the-touchscreen)
  tests a same-release reinstall that keeps settings and a downgrade
  that discards settings and passwords. Both require confirmation.
  The downgrade warns about missing security fixes. Decide whether to
  offer either in images. The default installer still refuses both.
- **Enabling the touchscreen install (open, 2026-12-14).** The write is
  compiled only with `DENEB_IMAGE_INSTALL`, which no image defines, and the
  image policy check enforces that. Enabling it needs recovery after a
  failed install proven on hardware (step 2) and the install itself proven
  on hardware (step 4), then the owner's approval to define it in images.

Also pending, from the third-party slicer work:

- **Commands outside the reviewed slicer set** (Phase 6, Part B,
  third-party slicers). Admission refuses the Connect collisions `M290`,
  `M401` and `M405`–`M407` before homing or heating. For other commands
  it accepts outside the reviewed set, it logs the first one and its
  line and counts the rest. Decide whether the touchscreen and Web UI
  show this warning before a print starts, and whether to refuse homing
  or settings such as `M204` that stay in effect after the job
  ([slicer compatibility](SLICER_COMPATIBILITY.md#job-checks-in-the-full-print-service)).

Also pending, from the [interrupted-print notice](evidence/RECOVERED_PRINT_UPDATE_NOTICE_2026-12-14.md):

- **Resume after power loss (pending, 2026-12-14).** Deneb records the
  running job on the card and, after a restart, only reports the print as
  interrupted. It never resumes, moves or heats
  ([evidence](evidence/RECOVERED_PRINT_UPDATE_NOTICE_2026-12-14.md)).
  Resuming would have to re-home with a part on the plate, reheat, and
  find the G-code line that matches the last layer the controller
  finished. The saved progress can trail the real progress by up to 5 %
  or 5 minutes, and the stock controller reports no position for a lost
  move. The owner decides whether Deneb should offer resume at all. Until
  then no resume path is built.

Engineering choices include driver selection, linking, storage layout and
the handoff to both installer menus. Measure and record the choices in
[evidence](evidence/README.md) where the acceptance criteria require it.

## Starting Point

The stock image is an OpenWrt 18.06 snapshot. The selected initial replacement
baseline is pinned OpenWrt `v25.12.6` (matching Deneb's then-current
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
- Serial console access, and a tested recovery route before a flash write.
  The first flash write on the one printer is the exception: it is the test
  of that route, under the conditions of Phase 0 item 4 (owner decision,
  2026-12-10).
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
4. There is one printer and no spare printer or controller (owner,
   2026-12-10). This item used to say: "Establish a spare-controller or
   spare-printer test target. Do not make the first base-image or Marlin
   experiment on the only recoverable machine." The owner's decision
   replaces that rule, because no second device exists. Every step runs on
   the one printer, so a step that writes flash starts only when all of
   these hold:
   - item 3 has passed on this printer without writing flash: with the
     reset button held at power-up, the bootloader's recovery menu appears
     on the serial console, and the bootloader reads the whole recovery
     file from the USB stick into RAM, where its checksum matches;
   - the file that restores the printer is at hand and its hash is checked:
     UltiMaker's firmware file for the printer's flash, and the carried
     stock firmware for the controller;
   - the dumps of item 2 are held off the printer, with their hashes;
   - a serial console is connected and reaches the bootloader;
   - the write leaves both bootloaders alone: the printer's stock bootloader
     is never written, and the controller flasher never writes the
     controller's bootloader region. Phase 1 item 6 lists "bootloader
     restore" among its hardware checks and does not say how it is done.
     Read here as a write to the controller's bootloader region, it is not
     run under these conditions: it waits for the recovery risk review
     that item asks for before software ISP, and for a separate
     authorization by the owner;
   - the owner has authorized that step.

   **Before any later write**, require a proven recovery path, a
   restorable image and explicit owner approval. The owner granted an exception
   only for the first recovery write (2026-12-10, [AGENTS.md](../AGENTS.md)).
   It does not authorize a repeat. The [legacy
   recovery](evidence/STOCK_USB_RECOVERY_2026-12-13.md#target--what-changed)
   showed stock startup. Its unchanged firmware prefix and post-boot
   overlay sample cannot establish a complete rewrite. Record the
   evidence for restoring a known image and for stock operation separately.
   The owner decided on 2026-12-22 that this recovery is the proven
   recovery path for the printer's flash. The decision does not change
   what the test measured, and the two records above are still owed. They
   come from the next two writes, both by the bootloader and each with
   its own approval: the Deneb image, then UltiMaker's file over it
   ([Phase 3 item 8](#phase-3---reproducible-current-openwrt-image)). A
   write to the printer's flash by any other route waits until both have
   passed. That includes the install from the stock screen and a
   deliberately interrupted install. The
   [install path record](evidence/INSTALL_PATH_2026-12-22.md#remaining-work)
   gives the order and says how each write is shown.

   **Before release**, also demonstrate recovery from a failed installation
   and return from the installed Deneb image to stock. Those tests require
   the installation path. They cannot be credited from the legacy test.
   [Phase 3 item 8](#phase-3---reproducible-current-openwrt-image) and
   [Phase 4 item 9](#phase-4---independent-firmware-product) stay open
   until both routes have hardware evidence.

   If a write fails and bootloader recovery cannot restore the printer, the
   failed flash is repaired or the part is replaced; the owner accepts that
   (2026-12-10). For the controller, in-system programming is the last
   resort if its bootloader is ever lost. UltiMaker's own programmer writes
   the controller's bootloader over four pins of the Omega2+ module when
   the bootloader does not answer, and the owner's photos show a connector
   labelled ISP and a ribbon cable that this route appears to use
   ([controller programming route](evidence/CONTROLLER_PROGRAMMING_ROUTE_2026-12-10.md)).
   A return to UltiMaker firmware is therefore expected to repair a
   controller without a bootloader. None of this is tested. Not
   established: which ribbon wire carries which signal, the controller's
   supply voltage, and what sits between the module's pins and the
   controller; the owner does not expect to measure them. No step relies on
   this route before it has run successfully on the printer, and nothing
   external is connected to the ISP connector before its wiring and voltage
   are known. Deneb uses only the reset line today; a route of its own is
   the software-ISP part of Phase 1 item 6.
5. Re-run the latest no-coordinator matrix and close or reopen every dated
   checklist item.

Exit gate: a written, exercised recovery runbook and a machine-readable hardware
inventory committed without vendor binaries or device secrets.

## Phase 1 - Application Gates That Carry Over To The Image

Scope: close the workflow and controller-recovery gates recorded in
[PROJECT_STATUS.md](PROJECT_STATUS.md). Items 1 to 3, 5, and 6 are application
behavior that the image inherits, and they must be closed on the image. Item 4
moved to Phase 6. Item 7 exists only for the stock image and is retired.

1. Prove the bounded one-command print stream stops/pauses physical motion in an
   acceptable interval; revise the protocol if the controller planner still
   defeats the bound.
2. Complete material load/unload/change state and physical motion.
3. Fix leveling Cancel to return to a known physical and UI state.
4. Moved to [Phase 6, Part A](#part-a---parity-with-ultimaker-firmware): the
   stock-compatible brand/type/color depth of material selection, and the
   richer thumbnail, material, and nozzle preparation flows. They are parity
   work, not release blockers.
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

Increment D: first-class UX. This increment is done in
[Phase 6, Part B](#part-b---denebs-own-features), after the rollout.

- Implement the first-class product requirements in
  [WEB_UI.md](WEB_UI.md#first-class-product-requirements) with browser-level
  tests and hardware-backed workflow tests.
- Keep vanilla Web assets; do not introduce Node, Python, a database, or a
  client framework into the target image.

`deneb-mdns` remains a separate service by default. Merge it only if measurement
shows a meaningful saving and the reduced failure isolation is acceptable.

Exit gate for increments A to C: no known safety-state lies, stable connection
cleanup, and a measured resource regression budget of zero unless explicitly
approved. Documented behavior coverage of the first-class requirements is the
exit gate of increment D, in Phase 6.

## Phase 3 - Reproducible Current OpenWrt Image

1. Pin OpenWrt `v25.12.6` initially (aligned with the then-current cross-toolchain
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
   - no Python of any kind: no interpreter, library, module, bytecode, or
     script, and no package that depends on one. Every image build checks
     the finished root filesystem and fails if it finds any
     (see [Step 1 in detail](#step-1-in-detail));
   - no pip, setuptools, compiler, package feed daemon, LuCI, database, or
     unused server packages;
   - an SSH server, as a standard part of the image (owner decision,
     2026-12-10). It is the Dropbear server of the OpenWrt base. It is off
     until someone switches it on, and the `root` login never has an empty
     password. Phase 4 item 10 holds the whole rule;
   - only required USB/MMC/filesystem/network/crypto support;
   - client-only networking: Ethernet and Wi-Fi station as DHCP clients, with
     no DHCP/DNS server, no access-point mode, and no AP-capable Wi-Fi daemon.
     For Wi-Fi (owner decision, 2026-12-10), keep `wpa-supplicant-mbedtls` and
     patch its OpenWrt build options under `image/patches/` to remove
     `CONFIG_AP` and `CONFIG_MESH`, so WPA3 station support stays while AP and
     mesh daemon code are excluded; `image/check-image-policy.sh` fails the
     build if the finished `wpa_supplicant` binary contains AP or mesh support.
     (If a future OpenWrt bump breaks that patch or loses WPA3 station mode,
     fall back to `wpa-supplicant-basic` and record the loss of WPA3 in the PR
     and on the public site.)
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
   - flash reset: upstream marks this 32 MB flash `broken-flash-reset`, so
     after a watchdog reset the bootloader may not read flash until a power
     cycle. Fix it, or prove on hardware that a watchdog reset restarts the
     printer without a power cycle;
   - SD/MMC and persistent data/log partition mounting. The owner reports
     that UltiMaker support treats the card as replaceable, so the image
     never needs a card that was prepared on another computer. The rules
     below are owner decisions of 2026-12-10:
     - a blank card is set up by the image itself. Nothing can be lost. A
       card counts as blank only when the image finds no partition table
       and no filesystem on it and the start of the card reads as empty. A
       card with content the image does not recognise is not blank.
       Nothing on it is erased before the user confirms, and if the image
       cannot use it, the notice below applies;
     - a card that holds anything else is never erased without the user's
       confirmation. The image stores the identity that the kernel reports
       for the card and compares it at startup. It stores the identity each
       time a card is accepted: when it sets up or formats a card, and when
       the user chooses to use a card as it is. While no identity is stored,
       for example at the first start after an install or when the first
       card is inserted later, the card that is found is the first card: it
       is used as it is without an alert, and its identity is stored. An
       accepted card therefore causes no second alert. The stored identity
       is kept across an update, like the settings. When the card is not
       the one it had before, the touchscreen alerts the user, who chooses to
       format the card or to use it as it is. Formatting is the reformat
       option of Phase 6, Part B, with its warning and confirmation. Until
       the alert exists, the image leaves such a card as it is;
     - "use it as it is" means the image tries to use the card. Print
       files and logs go into folders on the first partition it can write
       to. If it cannot write to the card's filesystem, the touchscreen
       tells the user that this card must be formatted before it can be
       used, or that a different card is needed;
     - storage is required. Without a usable card the printer does not
       print and accepts no upload, and the touchscreen tells the user to
       switch the printer off and install a microSD card;
     - the smallest card is 4 GB, and 8 GB or more is recommended. The
       prompt says both. A smaller card is not usable;
     - the image does not erase a card that already has its partitions.

     The prompts and the reformat option are built in step 5 (Phase 4
     item 11). The site states that a card is required, and the card
     sizes, before an image is offered.

     UltiMaker firmware does not ask. When either of its two ext4
     partitions, one for print files and one for logs, is missing, it
     writes a new partition table and formats both
     ([SD card findings](evidence/SD_CARD_STORAGE_FINDINGS.md)).

     Why storage is required: the system is on the module's internal
     flash, and the card holds print files, print history, the material
     catalog, and logs (same findings; `common/print/print_job_file.h`,
     `print_history.h`, `material_catalog.h`). On the UltiMaker firmware
     base, without a mounted card, the fixed paths under `/home/3D` are on
     the internal flash, which is 32 MB in total and also holds the
     system, and the log directory is in `/tmp`, which is memory. The
     image therefore checks for the card and never writes print files to
     the internal flash. Deneb has not been run without a card, and the
     card identity is not tested on the image's kernel; the kernel of the
     UltiMaker firmware base reports one for the owner's card (same
     findings).

     When the image sets up a card, it uses the whole card, whatever its
     size. UltiMaker firmware always makes two 4 GiB partitions and leaves
     the rest unused; on the owner's 16 GB card that is about 6.4 GiB. The
     image does not follow UltiMaker's rules for the card; its layout is
     Deneb's own: a log partition of 1 GiB and a print-file partition that
     takes all the rest. That fits the smallest card, since a card sold as
     4 GB holds at most about 3.7 GiB. UltiMaker's layout needs slightly
     more than 8 GiB (same findings). A card that already has UltiMaker's
     two partitions is not changed to the new layout by itself, because no
     card that holds something is erased without the user's confirmation.
     It keeps its partitions and its unused space until the user reformats
     it. The largest card that works is not established: Onion documents
     the SD interface behind the microSD slot of the Omega2+ module as SDXC
     with a maximum of 2 TB
     ([Onion, checked 2026-12-10](https://documentation.onioniot.com/omega2-docs/hardware-interfaces/sdio)),
     and only a 16 GB card has run in this printer;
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

### Step 1 in detail

The [image recipe](../image/README.md) owns build profiles and paths.
The [step 1 exit condition](PROJECT_STATUS.md#in-progress) covers a CI
build from clean inputs and a RAM boot with display, touch and controller
status. Keep flash read-only throughout. The six acceptance checks follow.

1. **Recipe and CI.** The pin, the configuration seed, the build script, and
   the workflow. The seed already leaves out what Phase 3 item 2 forbids and sets
   client-only networking. It includes the SSH server, not started at boot,
   and sets the default `root` password of Phase 4 item 10. The OpenWrt
   build system needs a Python
   interpreter on the build machine, and the owner allows that
   (2026-12-10); the recipe adds no Python file of its own. The build script
   ends with a check of the finished root filesystem and of the list of
   installed packages. The check fails the build if it finds any of these:
   - an installed package whose name or whose dependencies name Python;
   - an executable named `python*`, or a file that is a Python interpreter
     under another name;
   - a `libpython*` library, or a program linked against one;
   - a Python library directory, such as `/usr/lib/python*`;
   - a `.py`, `.pyc`, or `.pyo` file;
   - a script whose first line names Python.

   A Python script with no file extension and no first line that names
   Python cannot be told apart from other text. It cannot run, because the
   checks above keep every interpreter out of the image.

   Done when the workflow builds an image from a clean checkout, the build
   can be repeated from the pin alone, that check passes on the image, a
   self-test shows the check failing once for each form in the list above,
   the image does not start the SSH server at boot and its `root` entry has
   a password that is not empty,
   the new paths are known to `tools/select-ci-validation.sh` and to the
   Validation section of `AGENTS.md`, and what the build fetches is recorded
   in [SOURCE_PROVENANCE.md](SOURCE_PROVENANCE.md). No printer is needed.
2. **Printer device tree.** Written from the probe's
   ["Device tree used"](evidence/OPENWRT_6.12_TARGET_PROBE_2026-12-09.md#device-tree-used)
   and its hardware facts. The test device trees of the probe were not
   committed; this piece writes the tree new and commits it. Until step 4,
   every tree marks the `firmware` partition read-only, as the probe's did,
   and has no reset key. Done when CI produces the RAM-boot file of Phase 3 item 5
   (one raw kernel file with the device tree appended) and it boots on the
   printer to a serial console, with the flash partitions hashing the same
   before and after.
3. **Display.** A kernel driver for the ILI9341 panel in SPI mode 0 with
   inversion on, giving `deneb-ui` the framebuffer it opens (`/dev/fb0`,
   320x240, RGB565; see `ui/src/drivers/fb_driver.c`). Done when a frame
   shows on the panel with correct geometry and colours.
4. **Touch.** Touch events reach the input device `deneb-ui` reads
   (`/dev/input/event0`; see `ui/src/drivers/touch_driver.c`). This needs the
   GPIO 16 interrupt routing fixed or replaced. Done when touches are
   reported at the right positions.
5. **Backlight and reset button.** Backlight on GPIO 19 as a GPIO. The reset
   button on GPIO 38 belongs to Deneb and has no OpenWrt action. The
   connectivity board has a buzzer on GPIO 18, which a test on the printer
   sounded. UltiMaker firmware appears to keep it quiet
   ([evidence](evidence/CONTROLLER_PROGRAMMING_ROUTE_2026-12-10.md#the-buzzer)).
   Done when the running image switches the backlight on and off through
   GPIO 19 with no sound from the buzzer, reads the reset button on GPIO 38
   as pressed and as released, and a press of any length causes no reboot
   and no other action.
6. **Deneb packages.** Every Deneb component is a package of the source
   build, with init scripts that do not depend on stock paths, lighttpd from
   the OpenWrt packages feed, and the carried controller firmware file. Done
   when the RAM-booted image shows the Deneb touchscreen UI and
   `deneb-printsvc` reads the controller's status over `/dev/ttyS1` at
   250000 baud. That is what "the controller link working" means here: status
   is read, and no motion and no heating is commanded.

Rules for all of step 1:

- No flash writes. The RAM boot of Phase 3 item 5 is the only way an image is
  run.
  Loading from USB is slow (about 24 kB/s), so keep the RAM-boot file small.
- No image accepts a network login with an empty password, and no image
  starts the SSH server at boot. A stock OpenWrt configuration would do
  both: it accepts a root login with no password from the network the
  printer joins. The switches of Phase 4 item 10 do not exist in step 1, so
  a developer who needs SSH for a test starts the server from the serial
  console.
- A test on the printer needs the owner's authorization: it reboots the
  printer and needs the reset button held and a serial console at the
  bootloader, which has the baud-rate quirk the probe describes. Someone
  without access to a printer hands over the workflow artifact and the exact
  steps. A piece that needs the printer is not done until its result is
  recorded in `docs/evidence/`.
- No heating and no motion.
- Console logs, flash dumps, and anything else with unit identifiers stay out
  of Git.
- The public site's progress table changes when the step starts and when it
  finishes ([website/README.md](../website/README.md)).

Not needed to finish step 1, and finished before step 4 writes the image to
flash: the flash-reset behaviour, SD/MMC and the persistent data and log
partitions, and keeping the factory data and the U-Boot environment (all in
Phase 3 item 3), and the frame-light and fan GPIOs. The sysupgrade image of
Phase 3 item 6 is step 4.

## Phase 4 - Independent Firmware Product

1. Build and prove the install route (decided 2026-12-09, changed
   2026-12-22). One install file on a USB stick, in the package format the
   stock firmware-update screen accepts, wipes the printer and writes the
   Deneb image. Old Deneb's update screen is not an install route: a
   printer on old Deneb installs by bootloader USB recovery. Prove that
   recovery with the reset button first, on hardware, as the fallback for
   a failed install, as the install route from old Deneb and as the way
   back to UltiMaker firmware. For the old Deneb route that proof is a
   complete install: the image file a release publishes, the same bytes
   the install file carries, written by the bootloader under the name it
   expects (item 2), then Deneb booting from flash with the old settings
   gone. The way back is UltiMaker's file written over that image. Both
   trials pass before the install from the stock screen starts. Recovery
   from a deliberately interrupted install is shown last, after the
   stock-screen install has worked once
   ([order](evidence/INSTALL_PATH_2026-12-22.md#remaining-work)).
   The install file is a new file. It is
   built from the get-started package, the one package known to install from
   the stock screen, and that package stays in the repository until this
   install works. The two-stage get-started migration itself is retired.
   Every step here writes flash and needs the owner's explicit
   authorization.
   A first install has no authentication step, because the stock screen
   runs the package unchecked
   ([why](evidence/INSTALL_PATH_2026-12-22.md#authentication--what-a-stock-printer-can-and-cannot-check)).
   Publish the SHA-256 of the install file with each release. The package
   checks the image's digest on the printer as unpacked, as staged and
   after the stock system's own check.
   After the first boot Deneb reads the controller back and creates the
   [receipt](../printsvc/README.md#installed-controller-receipt) the print
   service needs. It writes the carried firmware only on a mismatch. That
   write needs the controller flasher proven on hardware (step 3 of the
   [planned sequence](PROJECT_STATUS.md#planned-sequence)). An install on
   a controller that matches needs only the readback. The readback is
   built into the installed image's boot
   (**HOST**; [record](evidence/FIRST_BOOT_CONTROLLER_CHECK_2026-12-23.md)),
   and no printer has run it. The write is built behind an option that is
   off in every image (**HOST**; [record](evidence/CONTROLLER_REPAIR_2026-12-23.md)).
   It may be switched on only after the hardware proof that record lists.
   Until then a controller that differs gets no receipt, and the print
   service refuses commands.
   The [host rehearsal](evidence/INSTALLED_LAYOUT_2026-12-14.md) and the
   [stock console check](evidence/FIRST_INSTALL_2026-12-13.md) leave
   the stock menu path open. The [install path record](evidence/INSTALL_PATH_2026-12-22.md)
   adds an installable image and a package that would write it
   (**HOST**; nothing was written).
2. Replace stock-patching `.deneb` installation with Deneb-owned signed image
   and package/update metadata. A `.deneb` firmware image is the raw sysupgrade
   image with version and signature metadata appended, intended so that the
   same file renamed to `omega2.bin` can be used with bootloader USB recovery
   (to be proven under Phase 3 item 8). The
   installer identifies files by content. Besides Deneb images it recognizes
   UltiMaker stock images and raw Omega/OpenWrt images; it does not accept
   old `.deneb` update packages. Before it writes or runs anything, the
   installer verifies the signature of a Deneb file, and checks that any image
   is built for this printer's board and flash layout; it refuses a file that
   fails either check. On the printer the signature is checked with
   OpenWrt's `usign`, which the image already carries for package
   signatures (owner decision, 2026-12-18: accepted for now). It adds no
   dependency, and the signature format is unchanged; see the
   [measurements](evidence/IMAGE_UPDATE_SIGNATURES_2026-12-14.md). Default
   builds trust a test-only key that nothing can sign for. An image without a Deneb signature is handled as the
   owner decided (2026-12-10). An UltiMaker firmware image is accepted as a
   return to UltiMaker firmware: the installer names what it is, warns in
   red text, and installs it only after the user confirms. A raw OpenWrt
   image is refused. It is not Deneb, and it brings back upstream defaults
   that the Deneb image removes, such as router networking with a DHCP
   server and a reset key that erases settings. Bootloader USB recovery
   stays the route for someone who wants such an image anyway. An update to
   a newer Deneb image compares versions and replaces only what is older,
   including the controller firmware.
   Offer firmware installation from USB in the touchscreen advanced settings.
3. Make factory reset return the printer to a freshly installed Deneb: erase
   mutable Linux state and what Deneb keeps on the SD card (print files,
   print history, the material catalog, and logs; other files on the card
   stay; owner decision, 2026-12-10), restore the motion controller's stored
   settings to
   defaults, switch SSH off and restore its default password (item 10), and
   start a first-run setup wizard. Trigger it from the
   touchscreen and from a deliberate reset-button hold while Deneb is running;
   holding the button at power-up keeps its bootloader recovery role.
   With either trigger, nothing is erased before the user confirms on the
   touchscreen. The confirmation says in red text what is erased, and names
   the print files, print history, material catalog, and logs on the SD
   card. This follows the card rule of Phase 3 item 3: nothing on a card is
   erased without the user's confirmation.
   The author added the exclusion of active prints and uploads for both
   reset triggers. This is an engineering requirement, separate from
   the owner's reset decision. Verify that neither can start between confirmation and
   restart, as for SD card reformatting (Phase 6 Part B).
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
   **HOST** [version checks](evidence/VERSION_IDENTITY_2026-12-14.md#ci-artifact-check)
   confirmed the same test version in one CI image's programs,
   `/etc/deneb/version`, build records and SPDX inventory.
   [Two clean builds](evidence/VERSION_IDENTITY_2026-12-14.md#two-runner-build-comparison)
   of one revision had identical build records but different image digests.
   Every initramfs entry matched except the per-build APK key and two APK
   database files, and the kernel image outside the initramfs differed in
   six bytes (**HOST**). The per-build key stays out of the image (owner
   decision, 2026-12-22). Two full builds of one revision on separate
   runners then
   [gave the same development image](evidence/VERSION_IDENTITY_2026-12-14.md#two-runners-without-the-build-key)
   (**HOST**). On a [wired RAM preview](evidence/WIRED_PREVIEW_IDENTITY_2026-12-17.md#version)
   one printer's version file and Web API reported the version
   (**TARGET**). Its About page showed only parts of it in a scrolling
   row. The whole string on the About page and the same checks on an
   installed image remain open.
   The [build and inventory](../image/README.md#image-version) require
   `DENEB_RELEASE_VERSION=MAJOR.MINOR.PATCH` to match a local
   `vMAJOR.MINOR.PATCH` tag at the build commit. Without the input,
   even a tagged commit produces `0.0.0-test+COMMIT` and signed update
   metadata uses `0.0.0`, older than any release. The inventory records
   the stock recovery file hashes. Rollback remains blocked and the
   release process still needs a signing key.
9. Build the image's release process new: scheduled builds, release
   publication, and release channels. Nothing from the old `get-started`
   release workflow or the `.deneb` package channels is reused. There are
   two channels (owner decision, 2026-12-10). Stable holds tagged releases
   and is what the site offers. Test builds holds the scheduled builds; they
   are labelled for developers, and the install page does not link to them.
   Until the conditions below hold, only test builds exist. Publication
   follows the rules already set in Direction and Phase 3 item 8. An image is
   offered to users only when all of these are true:
   - the install route and both recovery routes are proven on hardware;
   - the safety and release blockers in
     [PROJECT_STATUS.md](PROJECT_STATUS.md#known-defects-and-safety-blocks)
     are closed on the image (step 6). Until then the release process
     produces test builds for developers, not releases;
   - the public site states the network trust model: Deneb's network control
     is for a trusted local network, the Cura routes accept uploads and
     job control without authentication
     ([WEB_UI.md](WEB_UI.md#api-compatibility)), and in Open Access anyone on that
     network can change Wi-Fi settings, enable SSH and log in with the
     default password until the owner changes it (item 10);
   - the Web UI is served over HTTPS (item 12).

   Authentication for network control is not a condition for the first
   release (owner decision, 2026-12-10). It stays a feature of Phase 6,
   Part B. Stock Cura must be able to save material profiles without a
   Deneb session, including when the Web UI has a password (owner decision,
   2026-12-14). These uploads may use only an already approved microSD card.

   Require a Web password or an explicit choice of Open Access before
   accepting REST printer controls or print uploads. Keep status, setup
   and cancellation available before that choice. This leaves the Cura
   routes open ([access rules](SECURITY_MODEL.md#who-may-do-what)).
10. Give the image SSH as a standard feature (owner decision, 2026-12-10):
    - SSH is off after an install and after a factory reset;
    - the owner of the printer switches it on and off from the touchscreen
      and from the Web UI, and the setting survives a reboot;
    - the `root` login has the default password `deneb` (confirmed by the
      owner; it is the one old Deneb used). It is never empty;
    - the password can be changed from the Web UI and from inside an SSH
      session with `passwd`, and the changed password survives a reboot.
      The Web UI offers the change only over HTTPS (item 12);
    - the setting and a changed password survive an update from one Deneb
      image to a newer one (owner decision, 2026-12-10). A factory reset
      clears them, and so does an install from UltiMaker firmware or from
      old Deneb;
    - the touchscreen and the Web UI show whether SSH is on.

    The [interactive controls](evidence/IMAGE_ADMIN_SETTINGS_2026-12-12.md)
    have host coverage. Verify both switches, password changes and
    persistence on the installed printer. Web setup requires a one-use
    pairing code. With Open Access, anyone on the LAN can enable SSH and
    log in with the public default password until it is changed. The owner
    accepts this exposure on a trusted LAN. Both switches must warn the
    user. Keep this exposure in the
    [quick start](../website/content/docs/quick-start.md#what-is-being-built).
11. Build the settings and prompts the owner decided on 2026-12-10, before
    an image is offered to users:
    - the touchscreen setting that switches the Web UI on and off;
    - the option to reformat the SD card, on the touchscreen and in the
      Web UI;
    - the SD card prompts of Phase 3 item 3: the alert for a changed card,
      the notice for a card that cannot be written, and the block when no
      usable card is installed.

    Phase 6, Part B holds the rule for the first two.
12. Serve the Web UI over HTTPS before an image is offered to users, with
    a certificate the printer makes itself and with the cost measured
    (owner decision, 2026-12-10). The [image Web service](evidence/WEB_HTTPS_2026-12-11.md)
    uses lighttpd with Mbed TLS. The [route audit](evidence/WEB_HTTPS_ROUTES_2026-12-14.md)
    has host tests for every route class and the measurement procedure.
    Verify the following on the installed image.
    - Serve every Web UI page and browser action over HTTPS, including
      SSH settings, both password changes and SD card formatting.
    - Redirect HTTP browser pages to HTTPS and refuse Web actions and
      passwords over plain HTTP. Preserve the Cura exception below.
    - The printer makes its own self-signed certificate. The site explains
      the first browser warning.
    - Keep the [Cura compatibility routes](WEB_UI.md#api-compatibility)
      working over HTTP on a trusted LAN, including stock material uploads.
    - Record flash, memory and CPU measurements from the printer in
      `docs/evidence/`.

    HTTPS encrypts what is sent. It does not decide who may use the Web UI;
    that stays the access rule of item 10.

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
   controller-private, unsupported, or unsafe/conflicting. Profiles and the
   preflight check for the stock controller firmware are delivered first, in
   [Phase 6, Part B](#part-b---denebs-own-features); this item extends them
   to Deneb's own build.
6. Inventory every E2-specific hardware behavior from the UltiMaker branch:
   pins, ADC/ADS101X, PWM, steppers/current, power FET sequencing, board ID,
   watchdog, thermals, endstops, fan/light behavior, bootloader and flash size.
   The start-up test of the 24 V switch has two halves. The switch-off
   half reports on the test printer at every start that the switch does
   not switch off, and UltiMaker's firmware ignores that result. Deneb
   ignores the message as well, and Deneb's own build is to drop that half
   (owner decision, 2026-12-22,
   [record](evidence/CONTROLLER_POWER_SWITCH_CHECK_2026-12-22.md)). The
   other half stops the controller when the rail does not reach about
   24 V. It is a working safeguard and the decision does not cover it:
   whether it stays is decided here, under
   [issue 682](https://github.com/jatmn/Deneb/issues/682).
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

## Phase 6 - Stock Parity And Deneb Features

This phase is step 7 of the planned sequence. Its proof on a printer starts
when steps 1 to 6 are done: the image installs, updates, and recovers on
hardware, and the application gates pass on it. Source, host tests and
emulation may come earlier. It does not wait for Phase 5. It turns a Deneb that works
into a Deneb that is complete: nothing an owner had on UltiMaker firmware is
missing without a decision, and everything Deneb adds is finished.

Three rules hold for the whole phase:

- Nothing here delays the image. The one exception is a gap that
  [PROJECT_STATUS.md](PROJECT_STATUS.md#known-defects-and-safety-blocks) lists
  as a safety or release blocker. It is closed in step 6, before the image is
  offered to users.
- The current state of every line below is kept in
  [PROJECT_STATUS.md](PROJECT_STATUS.md), and the screen-by-screen comparison
  is kept in [STOCK_UI_COVERAGE.md](STOCK_UI_COVERAGE.md). This phase says
  what must be true at the end.
- Each item is proven on the image, and the public site is updated in the
  change that finishes it.

### Part A - Parity with UltiMaker firmware

1. Compare every function an owner can reach in UltiMaker firmware with the
   image: touchscreen menus, start-up and status pages, fault and recovery
   pages, USB printing, Digital Factory, and firmware update. The
   [comparison](STOCK_UI_COVERAGE.md) marks each one present, replaced,
   missing, or dropped by owner decision. The missing ones are the work list
   for this part. It was made from both sources and on an
   [emulated printer](evidence/INSTALLED_IMAGE_EMULATION_2026-12-24.md)
   (**HOST**). Repeat it on a printer that runs the installed image.
2. Close the gaps known today:
   - Print preparation: the thumbnail preview, and the stock pages for a
     material or nozzle that does not match the print file. The USB review
     shows a G-code or UFP preview and opens a separate mismatch page with
     Cancel and Continue Anyway
     ([**HOST**](evidence/PRINT_PREPARATION_2026-12-14.md)). Its proof on
     the installed image with real slicer files remains.
   - Materials: the stock brand, type, and color browser. Set Material
     browses the built-in and imported profiles by brand, then type, then
     color, in alphabetical order, and saves the choice
     ([**HOST**](evidence/MATERIAL_BROWSER_2026-12-14.md)). The generic and
     UltiMaker materials for this printer are
     [built in](evidence/BUILT_IN_MATERIALS_2026-12-24.md). Proof on the image
     with a real card and panel remains.
   - Start-up and status: the setup wizard, the update and interrupted-print
     notices, and the fault and cloud-state pages are built (**HOST**).
     Proof on the installed image remains.
   - Digital Factory: client and soak coverage beyond the proven pairing,
     reconnect, disconnect, rename, and representative remote-print paths.
   - Every defect in
     [PROJECT_STATUS.md](PROJECT_STATUS.md#known-defects-and-safety-blocks)
     that is still open when step 6 is done.
3. Replace the two stock functions below as the owner decided (2026-12-10):
   - Wi-Fi setup without a USB stick. UltiMaker firmware used an access point
     and a setup page; Deneb is client only and reads a `wifi.txt` file from
     USB. The access point does not come back. Deneb adds a Wi-Fi page to
     the Web UI, reached over Ethernet, and keeps the USB file. The page
     follows the access rule of the Web UI (owner decision, 2026-12-10): it
     is open while the Web UI has no password, and protected once the user
     sets one. On a fresh install any host on the local network can
     therefore change the printer's Wi-Fi settings, which can take the
     printer off its network or onto another one. The owner accepts this
     for a trusted local network, and the trust-model statement on the site
     (Phase 4 item 9) names it. Like the rest of the Web UI, the page is
     served over HTTPS (Phase 4 item 12), so the Wi-Fi password is not sent
     unencrypted. See the on-screen keyboard row in Part B for
     touchscreen Wi-Fi setup in client mode.
   - Telling the owner that a newer firmware exists. UltiMaker firmware
     checked for updates by itself and showed a notice. Old Deneb does not
     use that notice and does not install UltiMaker updates, and a Deneb
     image is installed from USB. The printer does not check by itself. A
     "Check for update" button on the touchscreen and in the Web UI looks
     for a newer Deneb release only when it is pressed, shows what it
     found, and never installs anything. Anything more is on the wishlist
     of Part B.

     The option is off by default. Only
     [installed developer builds](../image/README.md#installed-service-filesystem)
     can enable it with `--release-check`. Each press requests
     `https://deneb3d.dev/firmware/stable.txt` and verifies the hostname
     and TLS certificate. The one-line reply has no separate signature.
     It is for display only. A test build can show the stable version
     but cannot compare it with its own commit.

Dropped on purpose, and not parity gaps:

| Stock function | Decision |
| --- | --- |
| Access-point and captive-portal Wi-Fi setup, with its DHCP and DNS services | Dropped. Deneb is client only (Direction, owner decision of 2026-12-09) |

Add a row to this table only with the owner's decision.

### Part B - Deneb's own features

Use the [touchscreen catalog](TOUCHSCREEN_SCREEN_CATALOG.md) from the
stock-based Deneb app as a second checklist alongside stock parity. Restore
each menu, setting and action in the image or record its replacement or the
owner's decision to retire it. A disabled preview row shows where a control
belongs. It does not count as a working feature.

The [dashboard](PROJECT_STATUS.md) distinguishes host checks, RAM trials
and installed acceptance. A development feature still needs its own
installed test.

| Feature | Today | What finishes it |
| --- | --- | --- |
| Touchscreen: swipe scrolling and drag sliders, the Status, Manual Control, and Temperature screens, language selection, and the Cygnus Observatory theme | Built | The full screen catalog passes on the image in idle, printing, paused, error, material, update, network, recovery, and populated-USB states |
| Printing from Cura over the local network: discovery, upload, monitor, pause, resume, cancel, and the Cura plugin | Built. Cura 5.13 normal paths proven on old Deneb. [Cura 5.14.1](evidence/CURA_DESKTOP_2026-12-25.md) passes with the installed image on an emulated printer, failed and aborted uploads included (**HOST**) | Failed-upload cleanup and other failure paths pass, on the Cura versions the site names as supported |
| Web UI and REST API: status, job, temperatures, upload, pause, resume, cancel, heating, guarded motion | Built as a minimum product. Upload progress and cancel, free-space handling, job history, file management, diagnostics, restart, the security model and accessible presentation have **SOURCE + HOST** proof. Update and rollback pages and the checks on a printer remain ([state of each requirement](WEB_UI.md#first-class-product-requirements)) | The [first-class requirements](WEB_UI.md#first-class-product-requirements) are met: upload progress and cancel, free-space handling, job history, local and USB file management, diagnostics, update, reboot and degraded-state pages, accessible presentation (Phase 2 increment D) |
| Remote-control security: who may control the printer over the network, an audit record, and a touchscreen sign that remote control is active | The [security model](SECURITY_MODEL.md) is written, and a **HOST** [check](evidence/SECURITY_MODEL_2026-12-14.md) keeps its listener and route inventory matched to the sources. The [site page](../website/content/docs/network-security.md) states it (Phase 4 item 9). The [LAN badge](evidence/PRODUCT_PARITY_2026-12-12.md) reports attempts without identifying anyone. Cura accepts uploads and job control without authentication. Authentication is not a release condition (owner decision, 2026-12-10) | A written trusted-LAN security model, implemented and tested |
| Extruder jog in the Web UI | [HOST checks](evidence/PRODUCT_PARITY_2026-12-12.md) cover temperature gating and confirmation | Prove the guard and bounded movement on the installed printer |
| Network setup from USB files, Wi-Fi and Ethernet | Built (**HOST**) | Proven on the image's client-only network configuration |
| On-screen keyboard for Wi-Fi setup | Built (**HOST**): the [touchscreen](../website/content/docs/touchscreen.md#settings-sound-and-network) finds networks, takes a masked password and can forget a network. No printer has joined a network with it | Join a Wi-Fi network from the installed touchscreen in client mode, verify cancellation leaves settings unchanged and confirm the passphrase stays hidden. |
| Material profile import from USB | Built | Proven on the image |
| Diagnostics: Air Manager state and fan control, build-volume temperature, redacted log export | Built. The export worked on the [emulated printer](evidence/DIAGNOSTIC_SUMMARY_2026-12-12.md#last-fault-and-recent-events) (**HOST**), and one printer showed the Air Manager and chamber temperature in a [RAM boot](evidence/RAM_PREVIEW_FOLLOWUP_2026-12-22.md) (**TARGET**) | Closed in step 6; listed here so the feature list is complete |
| Third-party slicers: PrusaSlicer, OrcaSlicer, and others | Built for developers (**HOST**), not released. The [profiles](../slicer-profiles/README.md) for PrusaSlicer and OrcaSlicer pass the offline check in [host runs](evidence/SLICER_PROFILES_2026-12-14.md). Admission refuses `G10`, `G11`, `M302`, the five Connect collisions and malformed lines. It logs other accepted commands outside the reviewed set. Their jobs state the nozzle and material in the header lines of a Cura job (owner decision, 2026-12-18), read back in [host runs](evidence/SLICER_MATERIAL_NOZZLE_2026-12-18.md). One job from each slicer printed on an [emulated printer](evidence/SLICER_PRINT_EMULATED_2026-12-25.md) (**HOST**). No printer has used the profiles and none is released ([slicer compatibility](SLICER_COMPATIBILITY.md)) | Published, tested profiles with reviewed start and end G-code, a preflight check of each job, a clear report of any command Deneb does not support, and a review that shows a job's material and nozzle as it does for a Cura job |
| Firmware install from USB in the touchscreen | Built up to the write: the touchscreen finds, checks and names the file, and says why it does not install yet (**HOST**; Phase 4 item 2) | Delivered by step 5; listed here so the feature list is complete |
| Sounds from the buzzer: a short tone that confirms a tap, a swipe, or a slider move on the touchscreen. A setting on the touchscreen and in the Web UI switches the feedback sounds on and off | Built (**HOST**), with the switch on both screens. Off after an install (owner decision, 2026-12-10). The buzzer is on GPIO 18, and the tones the owner preferred are recorded ([evidence](evidence/CONTROLLER_PROGRAMMING_ROUTE_2026-12-10.md#the-buzzer)). | Feedback tones on touch input at the recorded pitches, and the setting on both screens, off after an install and kept across a reboot |
| A short, joyful science-fiction startup melody on GPIO 18 | Built (**HOST**), from the owner's wishlist (2026-12-10). Off by default. Requires both Touch sounds and a separate startup opt-in | The installed panel plays once on a healthy start, stays silent on a UI restart or failure and releases the buzzer. Verify the melody and normal touch feedback on the printer |
| A touchscreen setting that switches the Web UI on and off | [HOST checks](evidence/IMAGE_ADMIN_SETTINGS_2026-12-12.md) cover page visibility. The owner requires Web pages on after installation. Switching them off leaves network control through the API available (step 5). | The setting on the touchscreen, kept across a reboot. With the Web UI off, a browser on the network gets no Web UI page, the REST API and printing from Cura work as before, and the touchscreen shows the state. The SSH switch on the touchscreen (Phase 4 item 10) still works |
| Reformat the SD card from the touchscreen and from the Web UI, for a card that was formatted differently or to clear what is on it | [HOST checks](evidence/SD_CARD_REFORMAT_2026-12-14.md) cover the option on both screens: the red warning, confirmation, refusal during a print, upload or pending Stop, the lock held throughout and acceptance afterwards. An [experimental backend](../image/README.md#reformatting-the-microsd-card) ran on a virtual card only. Standard builds leave it disabled, so both screens say formatting is unavailable (open owner decision on the formatter). Step 5 requires the full-card layout of Phase 3 item 3, including for a changed card. The owner accepts that Open Access would let anyone on the LAN request formatting. The owner requires confirmation, a red warning and refusal during a print. The author added the upload exclusion and the block on new jobs and uploads during formatting. | The option on both screens. It says in red text that everything on the card is erased, print files and logs included, and erases nothing until the user confirms. It is refused while a print is active or an upload is in progress, and no print and no upload starts while the card is being formatted. Afterwards the card has the image's layout and Deneb stores print files and logs on it again without a reboot by hand |

A new feature is added to this table before work on it starts. A feature that
is not in the table is not planned.

Wishlist (owner, 2026-12-10). The owner wants these later. They have no
priority and no order, their details are settled when someone picks one up,
and they are not part of the exit gate. An item gets a row in the table
before work on it starts:

- more than the "Check for update" button of Part A item 3.

Exit gate: the repeated comparison shows every stock function as present,
replaced, or dropped by owner decision; every feature in Part B has
**TARGET** proof on the image or was removed from the table by owner
decision; every item in sections 5, 6, 8, and 9 of the
[checklist](../UM2C_MODDING_CHECKLIST.md) is checked or marked retired; and
the public site describes each feature as it is.
