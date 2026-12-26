# Deneb Project Status

Last reconciled 2026-12-25 against `983cbe85`.

**Developer builds only.** One printer boots Deneb from RAM. The installed
image runs on an [emulated printer](evidence/INSTALLED_IMAGE_EMULATION_2026-12-24.md)
with UltiMaker's controller firmware in a simulated controller. No one has
installed that image on a printer, started it from flash or recovered from
a failed installation.

**Next gate: recovery (step 2).** The stock system started after a USB
recovery on a legacy installation. The measured firmware prefix already
matched before that test. Establish what the restore changed and verify
that the restored system works. Keep subsequent writes blocked under
[Phase 0](PLATFORM_MODERNIZATION_ROADMAP.md#phase-0---truth-and-recovery-baseline).
No new hardware operation is authorized.

**Work merged since 2026-12-18 has run on a printer only in the RAM
preview**, in [three](evidence/RAM_PREVIEW_ROUND1_2026-12-22.md)
[supervised](evidence/RAM_PREVIEW_FOLLOWUP_2026-12-22.md)
[boots](evidence/RAM_PREVIEW_THIRD_BOOT_2026-12-22.md) on 2026-12-22. They
covered languages, USB folders, the job review, the read-only Web pages,
**Run checks**, Network, Diagnostics and Material, and confirmed the fixes
for the five defects they found. Everything later has **HOST** evidence
only: computer tests, browsers and emulation.
[Issue 366](https://github.com/jatmn/Deneb/issues/366) lists the printer
checks that are still open. Rounds 2 and 3 need the installed image.

## Direction

Follow the [planned sequence](#planned-sequence) for work order and the
[roadmap](PLATFORM_MODERNIZATION_ROADMAP.md#goals) for acceptance criteria
and owner decisions. Steps 1–6 cover the first release. Complete stock
parity and Deneb features afterward, then replace the controller firmware
last. The [installation guide](../website/content/docs/quick-start.md)
summarizes what owners can use.

## Current source and target boundary

- The [installed profile](../image/README.md#installed-service-filesystem)
  packages the full services. The [signed package rehearsal](evidence/INSTALLED_LAYOUT_2026-12-14.md)
  checks image contents, size and settings restore on a host. The board
  description keeps flash read-only. Both the test signatures and the
  verification-only archive are for development.
- The development inventory [records each package's license, recipe and
  archive digest](evidence/IMAGE_PRODUCT_2026-12-12.md#source-records-and-kernel-identity-on-2026-12-14)
  (**HOST**). Each image carries its [license texts, notices and source
  offer](evidence/IMAGE_PRODUCT_2026-12-12.md#licence-notices-and-corresponding-source-on-2026-12-14),
  which the Web About page opens, and CI keeps its corresponding source
  beside it (**HOST**). Signed releases and an image hash that is the same
  for every build of a commit remain open.
- The [RAM preview](evidence/USB_REVIEW_2026-12-14.md) tested setup, live
  temperatures and removal during USB review on one printer. It started
  no print. The six flash comparisons exclude the writable overlay.
- The [July application matrix](evidence/TARGET_AUTOMATION_2026-07-10.md)
  ran on the older `1a4a4afe-dirty` package. It covered idle, completion,
  abort, bounded heating and cluster uploads. The [print-service ledger](PRINTSVC_EVIDENCE_LEDGER.md)
  preserves those limits and the failed physical Pause test.
- One build input, `DENEB_RELEASE_VERSION`, names the [image version](evidence/VERSION_IDENTITY_2026-12-14.md).
  The programs, `/etc/deneb/version`, signed metadata, `build-info.json` and
  the inventory carry the same string. Test builds are named
  `0.0.0-test+COMMIT` and never order above a release (**HOST**).
  [Build and inventory checks](../image/inventory-selftest.sh) require a
  matching Git tag for an explicit version and verify agreement on the
  stock recovery file hashes (**HOST**). All builds remain for developers.
  [Two clean builds](evidence/VERSION_IDENTITY_2026-12-14.md#two-runner-build-comparison)
  of one revision had the same build records but different image digests.
  Every initramfs entry matched except the per-build APK key and two APK
  database files, and the kernel image outside the initramfs differed in
  six bytes (**HOST**). With [package dates taken from the pinned OpenWrt
  tree](evidence/VERSION_IDENTITY_2026-12-14.md#full-development-builds-with-the-patch),
  two full builds of one revision on one host matched in 99 of 100
  packages. Only `base-files` differed, by the per-build public key
  (**HOST**). With that key
  [left out of the image](evidence/VERSION_IDENTITY_2026-12-14.md#two-runners-without-the-build-key)
  (owner decision, 2026-12-22), two full builds of one revision on
  separate runners gave the same development image and build records
  (**HOST**). A local build and a workflow build of one revision used to
  differ; with [three causes fixed](evidence/IMAGE_HOST_INDEPENDENCE_2026-12-23.md),
  both give the same RAM-boot image and the same installable image
  (**HOST**, two x86-64 machines). The remaining profiles have not been
  compared. On a [wired RAM preview](evidence/WIRED_PREVIEW_IDENTITY_2026-12-17.md#version)
  one printer's version file and Web API reported that version
  (**TARGET**). The About page showed only parts of it.

## Status vocabulary

| Status | Meaning |
| --- | --- |
| **SOURCE** | Implementation or packaging exists; no runtime claim. |
| **HOST** | Host tests or static/package audits passed; no hardware claim. |
| **TARGET** | The named workflow passed on the printer on a recorded package/date. |
| **FAILED** | Target evidence demonstrated incorrect or unsafe behavior. |
| **BLOCKED** | Work cannot proceed safely until a stated prerequisite is resolved. |
| **PLANNED** | Accepted future work with no completion claim. |

## In progress

The first unmet exit condition determines the next hardware milestone.
Offline work can prepare later steps. Each printer test needs owner
authorization. Steps 2–5 also require the flash safeguards in Phase 0.
The [evidence index](evidence/README.md) holds individual trial records.

| Priority | Step | Work | Current position | Exit condition |
| ---: | ---: | --- | --- | --- |
| 1 | 1 | Build and boot | **TARGET · Done on one printer.** CI built OpenWrt 25.12.6. **FAILED** on earlier runs · [5 of 20 first contacts](evidence/OPENWRT_25.12.6_TOUCH_2026-12-11.md) missed the 15-pixel per-axis limit, and the first reset capture missed a press onset. On [`961ed38`](evidence/OPENWRT_25.12.6_DIAGNOSTICS_2026-12-12.md), all five taps met the limit, the display and live readings worked and both reset presses were measured. Three partial CRC-32 replies left that RAM copy unverified. The [December 14 USB review](evidence/USB_REVIEW_2026-12-14.md) verified the RAM copy of `04eb752` only. | Build from a clean checkout and boot from RAM with the display, touch and controller link working. |
| 2 | 2 | USB recovery and return to stock | **TARGET · Partial.** [Stock 1.5.3 started](evidence/STOCK_USB_RECOVERY_2026-12-13.md#target--what-changed). The first 324 blocks already matched. The last 179 bytes differed from the file after boot for an unknown reason. No full preboot readback was captured. Controller operation and printing remain unverified. The owner accepts this recovery as the proven path for later writes (decision, 2026-12-22); the evidence itself is unchanged. | Demonstrate a known restore, functional stock firmware and an owner procedure. Prove recovery after failed installation and return from the new image before release. |
| 3 | 3 | Controller programming and recovery | **TARGET · Partial.** The [256 KiB backup](evidence/AVR_STOCK_PROGRAM_2026-12-13.md#target--full-controller-flash-backup) matched the bytes specified by the stock files. **HOST** only for programming and recovery. The installed image now [reads the controller back at boot](evidence/FIRST_BOOT_CONTROLLER_CHECK_2026-12-23.md) and creates the receipt on a match (**HOST**); no printer has run it. The [write on a mismatch](evidence/CONTROLLER_REPAIR_2026-12-23.md) is built, switched off in every image and has run only in a simulation (**HOST**). | Verify reset and serial ownership, programming, readback, interruption and recovery on hardware without Python, subject to Phase 0. |
| 4 | 4 | One-file installation | **TARGET · Partial.** The [stock console test](evidence/FIRST_INSTALL_2026-12-13.md#target--stock-image-check) bypassed both menus and wrote no image. **HOST** verification covers the [full layout](evidence/INSTALLED_LAYOUT_2026-12-14.md). The touchscreen [sorts USB files by content](evidence/INSTALL_FILE_CLASSIFICATION_2026-12-14.md) and [checks Deneb signatures](evidence/IMAGE_UPDATE_SIGNATURES_2026-12-14.md) with the image's `usign` and a build-time trusted key (**HOST**). Without a release key, builds trust a test-only key and refuse every Deneb file. The [touchscreen install](evidence/IMAGE_INSTALL_FLOW_2026-12-14.md) copies a file to RAM, checks only the copy and confirms before calling `sysupgrade` (**SOURCE + HOST**). A [host recorder](../image/README.md#release-recovery-in-the-host-recorder) also covers reinstalling the same release and reverting to an older one (**HOST**); every image refuses both. No image compiles the write: every image shows installation as disabled until recovery is proven. An [installable image profile and a first-install package that would write it](evidence/INSTALL_PATH_2026-12-22.md) now build and pass **HOST** tests. The stock updater's write sequence was read from public source with the same file hashes as on the printer (**SOURCE**, hashes **TARGET** read-only). Nothing was written, and no printer has run the new package. | First install the release's image file by bootloader USB recovery, boot Deneb from it and confirm the wipe: that is the install route from old Deneb. Return to UltiMaker firmware the same way. Only then install from the stock menu, wipe old settings, preserve protected regions and boot Deneb from flash. Read the controller back on the first boot and write it only on a mismatch. Demonstrate failed-install recovery last ([order](evidence/INSTALL_PATH_2026-12-22.md#remaining-work)). Publish the file's SHA-256 with a release; a first install has no authentication step (owner decisions, 2026-12-22). |
| 5 | 5 | Updates, setup and publication | **TARGET · Partial.** Setup and [one USB review](evidence/USB_REVIEW_2026-12-14.md) worked in RAM. The [splash on `4ec40b8`](evidence/OPENWRT_STARTUP_2026-12-11.md#printer-results-before-the-redesign) **FAILED** the visual check. On [`990bce4`](evidence/OPENWRT_STARTUP_2026-12-11.md#panel-check) it moved with occasional pauses. [Preview loads 15–17](evidence/INTERACTIVE_RAM_2026-12-13.md#target--attempt-15-stopped-before-kernel-entry) **FAILED** before kernel entry. Attempt 18 reached setup with incomplete RAM CRC replies and an unconfirmed USB stop reply. [Local TLS worked with one client](evidence/INTERACTIVE_RAM_2026-12-13.md#target--attempt-18-reached-the-preview), but the bundled client handshake **FAILED**. A [preview-only fix](evidence/WEB_TLS_CLIENT_2026-12-14.md) has **HOST** tests only. The installed configuration stays TLS 1.3 only. The [bundled client fetched its dashboard](evidence/WEB_TLS_LOOPBACK_2026-12-20.md) under **HOST** emulation with certificate and hostname checks on. On an [emulated printer](evidence/INSTALLED_IMAGE_EMULATION_2026-12-24.md#update-reset-and-wrong-files) an update to another version kept the settings, the certificate and the saved jobs (**HOST**). [Settings restore](../image/README.md#settings-during-an-in-place-update), [USB file classification](evidence/INSTALL_FILE_CLASSIFICATION_2026-12-14.md), [administration](evidence/IMAGE_ADMIN_SETTINGS_2026-12-12.md), [maintenance](evidence/IMAGE_MAINTENANCE_2026-12-12.md), the [factory reset steps](evidence/IMAGE_FACTORY_RESET_2026-12-14.md) and the [microSD reformat option](evidence/SD_CARD_REFORMAT_2026-12-14.md) have **HOST** tests. No image links the reset steps, and without a safe controller-defaults command the prompt refuses before any change. An [experimental formatter](../image/README.md#reformatting-the-microsd-card) that uses `mke2fs` ran on a virtual card only (**HOST**). The image recipes leave it off, so both reformat screens say it is unavailable. | Verify persistence, updates, reset, splash, storage, SSH and Web controls on the installed image. Meet all four [publication conditions](#publication-conditions) before offering a release. |
| 6 | 6 | Pause, Resume and Stop | **FAILED** on the latest hands-on Pause test. Pause now [lifts and parks the nozzle](evidence/PAUSE_PARK_2026-12-23.md) and Resume returns it. Without a known position it [holds in place](evidence/PAUSE_STOP_2026-12-11.md). Both paths and the [fresh-report checks](evidence/IMAGE_WORKFLOWS_2026-12-12.md) have **HOST** tests, and parking ran on the emulated printer. A paused print can [change its material](evidence/PAUSE_MATERIAL_2026-12-24.md) on the touchscreen (**HOST**), also on the emulated printer. The [touchscreen](../website/content/docs/touchscreen.md#printing-from-usb-and-saved-jobs) and the [Web UI](../website/content/docs/web-ui.md#control) now report a refused or unconfirmed Pause or Resume and a pause that only Stop can end (**HOST**). | Prove bounded physical behavior and no new alerts on the image. |
| 7 | 6 | Native application workflows | **HOST** tests cover [job admission](evidence/JOB_ADMISSION_2026-12-14.md), [material](evidence/MATERIAL_FLOW_2026-12-12.md), [leveling](evidence/LEVEL_CANCEL_2026-12-12.md) and [diagnostics](evidence/DIAGNOSTIC_SUMMARY_2026-12-12.md). From the moment a job is admitted until **Print removed** is confirmed on the [touchscreen](../website/content/docs/touchscreen.md#notices-after-a-restart-or-update), Deneb blocks new prints, homing and leveling. A restart or in-place update keeps that block only while the plate has not been cleared. USB jobs can be [saved to the microSD card and started again](../website/content/docs/touchscreen.md#printing-from-usb-and-saved-jobs). Both have **HOST** tests only. On an [emulated printer](evidence/INSTALLED_IMAGE_EMULATION_2026-12-24.md#long-run) the installed image ran 56 jobs in a row, with pauses, stops and saved jobs (**HOST**). | Pass the full installed workflow and recovery matrix with no stock coordinator or Python. |
| 8 | 6 | Web and API lifecycle | **HOST** tests cover [four clients and restarts](evidence/WEB_RECOVERY_2026-12-12.md), [silent disconnects](../web/tests/test_api_sse.cjs) and [temperature availability](../web/tests/test_backend_rpc.c). Changing the Web password or access mode ends earlier sessions, and five failed sign-ins within 60 seconds pause new ones for 15 seconds ([who may do what](SECURITY_MODEL.md#who-may-do-what)). [Status](../website/content/docs/web-ui.md#status) clears readings when updates stop. These have **HOST** tests only, except that one browser saw Status clear and return when the network cable of a printer in the [RAM preview](evidence/RAM_PREVIEW_ROUND1_2026-12-22.md#target--network-cable) was pulled (**TARGET**). The installed image served 26,654 requests and 341 live streams in 4.55 hours on an [emulated printer](evidence/INSTALLED_IMAGE_EMULATION_2026-12-24.md#long-run) without a service restart or a leaked connection (**HOST**). | On the printer, sustain concurrent clients, uploads and polling, then recover without starvation, duplicate services or resource leaks. |
| 9 | 6 | Memory and resources | **HOST** private memory held steady from job 1,000 to 10,000 in a [synthetic soak](evidence/IMAGE_WORKFLOWS_2026-12-12.md). Earlier hardware runs showed growth. The installed image ran for 4.55 hours on an [emulated printer](evidence/INSTALLED_IMAGE_EMULATION_2026-12-24.md#long-run). What still grew after the warm-up was traced to message queues that fill once, and [memory checks](evidence/INSTALLED_IMAGE_EMULATION_2026-12-24.md#memory-checks) of all host tests report no leak (**HOST**). | Demonstrate a multi-hour plateau on a printer that runs the installed image, or fix the growth and repeat. |
| 10 | 7 | Stock parity and Deneb features | **SOURCE + HOST** [Comparison with UltiMaker firmware](STOCK_UI_COVERAGE.md): no function is missing any more. Some are dropped or wait by owner decision, and most of the others also ran in the installed image on an [emulated printer](evidence/INSTALLED_IMAGE_EMULATION_2026-12-24.md). [Desktop Cura 5.14.1](evidence/CURA_DESKTOP_2026-12-25.md) works with the emulated printer (**HOST**). The Web UI has full **HOST** evidence for five of its 11 [first-class requirements](WEB_UI.md#first-class-product-requirements) and partial evidence for the others, including [free-space handling](evidence/WEB_UPLOAD_SPACE_2026-12-14.md) and [upload cancel and translated history results](evidence/WEB_UPLOAD_PROGRESS_HISTORY_2026-12-15.md). The [brand, type and color browser](evidence/MATERIAL_BROWSER_2026-12-14.md) has **HOST** tests. The USB [print preview and mismatch page](evidence/PRINT_PREPARATION_2026-12-14.md) have **HOST** tests. In a [RAM boot](evidence/SLICER_PREVIEW_MATERIAL_RAM_2026-12-18.md) one printer showed PrusaSlicer and OrcaSlicer previews, the mismatch line and the built-in material list (**TARGET**); the mismatch page was not reachable there. The [Check for update button](../image/README.md#installed-service-filesystem) has **HOST** tests and is optional in installed developer builds with `--release-check`. PrusaSlicer and OrcaSlicer [development profiles and the admission command report](evidence/SLICER_PROFILES_2026-12-14.md) have **HOST** tests, and one job from each slicer printed on the [emulated printer](evidence/SLICER_PRINT_EMULATED_2026-12-25.md) (**HOST**). Their jobs state the nozzle and material as Cura jobs do, [read back on the host](evidence/SLICER_MATERIAL_NOZZLE_2026-12-18.md) (**HOST**), and one printer showed them on the job review for comment-only copies of four files in a [RAM boot](evidence/RAM_PREVIEW_ROUND1_2026-12-22.md#target--usb-folders-and-job-review) (**TARGET**). [Interrupted-print and update notices](evidence/RECOVERED_PRINT_UPDATE_NOTICE_2026-12-14.md) inform only, with no resume. The [touchscreen](../website/content/docs/touchscreen.md#common-tasks) and [Web UI](../website/content/docs/web-ui.md#dashboard-pages) guides describe the features merged since 2026-12-18: USB folders, saved jobs, G-code warnings, Wi-Fi setup on the touchscreen, sounds, frame-light control, the USB firmware scan and Digital Factory status among them. The same [RAM boot](evidence/RAM_PREVIEW_ROUND1_2026-12-22.md) showed the seven languages, USB folders and the firmware scan on one printer (**TARGET**); the rest have **HOST** tests only. | Repeat on the installed printer. Account for every stock function and prove Deneb features on hardware. |
| 11 | 8 | Modern Marlin | **SOURCE + HOST** [Connect protocol fixtures](evidence/CONNECT_CONTRACT_2026-12-11.md). The board port remains **PLANNED**. | Freeze the command and slicer contracts, prove a recoverable controller build and publish its source. |

## Publication conditions

[Phase 4 item 9](PLATFORM_MODERNIZATION_ROADMAP.md#phase-4---independent-firmware-product)
requires all four conditions. Publication remains **BLOCKED**.

- **Open.** Prove installation and both recovery routes on hardware.
- **Open.** Close the [safety and release blockers](#known-defects-and-safety-blocks) on the installed image.
- **Documented.** Keep the [network security page](../website/content/docs/network-security.md), the [trusted LAN, Cura and SSH guidance](../website/content/docs/quick-start.md#what-is-being-built) and [Open Access limits](../website/content/docs/web-ui.md) current. The [security model](SECURITY_MODEL.md) has a **HOST** inventory check. On an [emulated printer](evidence/INSTALLED_IMAGE_EMULATION_2026-12-24.md#network-and-access) the installed image had only the documented ports open, and all 108 routes answered as documented (**HOST**).
- **Partial.** Verify [HTTPS](evidence/WEB_HTTPS_2026-12-11.md) on the installed system and measure its resource cost. The [route audit](evidence/WEB_HTTPS_ROUTES_2026-12-14.md) has **HOST** tests and a planned measurement procedure. The touchscreen shows the [certificate fingerprint](evidence/WEB_HTTPS_ROUTES_2026-12-14.md#touchscreen-fingerprint) under **Settings → Network** (**HOST**). On a [wired RAM preview](evidence/WIRED_PREVIEW_IDENTITY_2026-12-17.md#certificate) it matched the certificate a LAN client received (**TARGET**). The installed image did the same on an [emulated printer](evidence/INSTALLED_IMAGE_EMULATION_2026-12-24.md#network-and-access) and accepted only TLS 1.3 (**HOST**). The cost on a printer is not measured.

## Known defects and safety blocks

| Severity | Defect | Current evidence / required response |
| --- | --- | --- |
| **Safety blocker** | Pause can change software state while motion continues | Failed 2026-06-28 hands-on run; source mitigations (`Pausing` state, one-in-flight streaming, `M400` drain before `M114`, repeated-Pause snapshot preservation) have **HOST** proof only. Do not promote until a current build passes physical proof. Both screens now report a refused or unconfirmed Pause or Resume and a pause that only Stop can end ([Web UI](../website/content/docs/web-ui.md#control)); that too is **HOST** only |
| **Safety blocker** | The installed Pause policy can exceed the automation envelope | The tested package commands `G0 Z205 F9000`. The source now [lifts at most 10 mm above the highest printed point](evidence/PAUSE_PARK_2026-12-23.md), never above Z205, and only from a homed position that the controller confirms. Otherwise it holds in place. Stop generates no travel. A supervised test must keep the part low enough for the lift. Verify planner drain, position, heater state and physical stop latency under separate authorization |
| **Safety blocker** | Damage on the serial line could skip a heater command, and nobody noticed a controller that had stopped itself | **SOURCE + HOST** The service [sends lost commands again and repeats a heater shutdown](evidence/LOST_PACKETS_2026-12-25.md) until the controller reports both targets at 0. After a fault the number of repeats is [limited](FAULT_POLICY.md#best-effort-shutdown); after its own start it is not. It [notices a controller that has stopped itself](evidence/CONTROLLER_STOPPED_2026-12-25.md) and no longer counts a print or a move as done then. Both also ran on the emulated printer. With a broken serial link the service cannot turn a heater off. The controller's own cut-off, after five minutes without a command, works only above 50 °C, so a plate with a target of 50 °C or less can stay on ([fault policy](FAULT_POLICY.md#best-effort-shutdown)). Repeat the shutdown on a printer |
| **Release blocker** | Material load/change does not prove a complete load/unload workflow | Source now observes backend operation completion/cancellation (`CANCEL_MANUAL`) instead of estimated duration; heat presentation, sequencing, and hands-on completion remain target gates. The panel now waits for the printer to confirm the temperature before it offers Load, Unload or 1 mm moves ([guide](../website/content/docs/touchscreen.md#materials-and-temperatures)) (**HOST**). The head now goes to the front center before the nozzle heats, and a finished load switches it off, checked on the [emulated printer](evidence/MATERIAL_FLOW_2026-12-12.md#head-position-and-hand-steps-on-the-emulated-printer) |
| **Release blocker** | Leveling Cancel did not rehome/reset the wizard | Source (`ui/src/screens/screen_level.c`) now sends `CANCEL_MANUAL`, observes its result, and resets the wizard; the next start homes through Step 1. On the [emulated printer](evidence/LEVEL_CANCEL_2026-12-12.md#wheel-positions-on-the-emulated-printer) every step reaches its wheel at 0.1 mm, and a restart after Cancel lowers the plate before the head moves. Leveling with the card and stopping during a move still require target proof. Leveling now also waits for **Print removed** after a print ([guide](../website/content/docs/touchscreen.md#notices-after-a-restart-or-update)) (**HOST**) |
| **Release blocker** | Four SSE clients can starve REST and retain descriptors/sockets | API descriptor/retry regressions and four-client `lighttpd` proxy upload/cancellation tests (`deneb-proxy-upload-tests`) pass on **HOST**; target verification on a current package remains open |
| **Release blocker** | API init ownership can create duplicate processes | Dedicated service ownership and socket lock have source/host coverage; target restart/fallback proof remains open |
| **Release blocker** | REST printer controls used to be open before Web setup | **SOURCE + HOST** [HTTPS tests](../web/tests/test_image_routes.cjs) show that setup is required for heating, motion, print uploads, pause and resume. Status, cancellation and Cura still work. [Partial uploads](../web/tests/test_storage_upload.c) are refused before acquiring the card. On the installed image all routes answered as documented before setup, with a Web password and in Open Access on an [emulated printer](evidence/INSTALLED_IMAGE_EMULATION_2026-12-24.md#network-and-access) (**HOST**). Repeat on a printer |
| **Incorrect state** | Manual heating used to appear as a print | [Host tests](evidence/MANUAL_HEAT_2026-12-11.md) distinguish standalone heating from job preparation while preserving Stop. Validate job admission, display, API state, history and cooldown under separate authorization |
| **Missing target function** | Diagnostics export is in the installed image but no printer has run it | **HOST** The installed image carries the [redacted summary](evidence/DIAGNOSTIC_SUMMARY_2026-12-12.md#installed-image) on **Maintenance → Diagnostics** and as the paired HTTPS download, and the installed filesystem check fails without either. It includes the last fault and recent log events. An [emulated printer](evidence/DIAGNOSTIC_SUMMARY_2026-12-12.md#last-fault-and-recent-events) saved it on both routes. The touchscreen [mounts the USB drive itself](evidence/INSTALLED_USB_MEDIA_2026-12-14.md), writable only for the export and read-only for printing, update scans and the Wi-Fi, Ethernet and material imports. An [emulated printer](evidence/INSTALLED_IMAGE_EMULATION_2026-12-24.md#prints-and-panel) covered Print from USB, the material import and a drive pulled out during a print (**HOST**). Target-test both routes, Print from USB, the imports and unplug during a print |
| **Incorrect identity** | Printer API used to discard board and build without a machine name | **HOST** Under simavr the carried 1.5.3 firmware answered `M115` with `PCB_ID:4` and `BUILD:"Apr  4 2022 13:13:25"`. The API and live stream report these as a partial identity with an empty machine name. A later reply with all three fields supplies a complete identity. Verify the actual reply and displayed fields on target |
| **Tooling target proof** | Runtime inventory used to count shells mentioning `python` | Host tests cover `/proc/<pid>/exe` executable identity, structured arguments, and incomplete scans. Confirm on the next target inventory run |
| **Source/behavior mismatch** | Connect removed the G10 handler | The service uses lowercase `M142 w` and [omits generated G10](evidence/GENERATED_G10_2026-12-11.md). **HOST** The full service [rejects raw G10/G11 before job motion or heating](evidence/JOB_ADMISSION_2026-12-14.md) and checks again while streaming. Target admission, physical prime and first-layer behavior remain unverified. The command rules now also refuse `M92` and the Connect collisions `M290`, `M401` and `M405`–`M407` ([job checks](SLICER_COMPATIBILITY.md#job-checks-in-the-full-print-service)) (**HOST**) |
| **Accepted as on stock** | The stock controller on the test printer reports at every start that its 24 V switch does not switch off | **SOURCE + TARGET** The [controller's start-up test](evidence/CONTROLLER_POWER_SWITCH_CHECK_2026-12-22.md) prints it and UltiMaker's firmware ignores the result on purpose. A controller stop relies on that switch to remove 24 V. Stuck switch or slow voltage fall is not known. Owner decision, 2026-12-22: Deneb ignores the message as UltiMaker's firmware does, and Deneb's own controller build is to drop the switch-off half of the test. The half that stops the controller on a low rail voltage is not covered and stays open for that build ([issue 682](https://github.com/jatmn/Deneb/issues/682)). Still owed: a read-only look for the line in Deneb's print service log on a RAM boot ([issue 678](https://github.com/jatmn/Deneb/issues/678)) |
| **UX blocker** | Update screen overflowed, appeared stuck, and lacked a dedicated updating state | Source now owns an update/reset lock, displays observed or unknown outcome, and received the Cygnus Observatory layout refresh; target layout, reboot, and rollback presentation remain unproven |

No unattended physical test may exceed the documented safety contract: home
before motion, stop on any limit/endstop alert, keep commanded X/Y/Z within the
approved test envelope, and obey heater caps.

## Planned sequence

The owner set this order on 2026-12-09. Steps 2, 3, 4, and 5 write flash and
each needs explicit authorization. Step 7 was added the same day on the owner's
instruction to pick up parity and feature work after the rollout. It is placed
ahead of the Marlin port, which stays last.

1. Build the image in CI: OpenWrt `v25.12.6` pin, configuration seed, printer
   device tree, patch set, and Deneb packages, built by GitHub Actions on
   Linux. Port the hardware the probe found missing (a display driver, the
   touch interrupt, backlight control, the reset button, client-only network
   configuration) until the image boots on the printer with display, touch,
   and the controller link working.
2. Prove bootloader USB recovery with the reset button, and the return to
   UltiMaker firmware, on hardware.
3. Prove Deneb's controller flasher (`deneb-motion-firmware-verify`) on
   hardware: flash, verify, interruption, and recovery.
4. Build the one-file install from the stock firmware-update screen. It is a
   full wipe. A printer on old Deneb installs by bootloader USB recovery
   instead.
5. Ship image updates with version checks, factory reset with a setup wizard,
   the Deneb-only splash, the SSH switches on the touchscreen and in the
   Web UI, the Web UI switch, the SD card prompts and reformat option, and
   the Web UI over HTTPS.
   Build the image's release process new:
   scheduled builds, publication, and channels. Until step 6 closes the
   safety and release blockers, it produces test builds for developers and
   offers nothing to users. Delete old Deneb's builder, installer,
   get-started bootstrap, stock-file patching, and stock menu prune.
6. Re-prove the application on the image: Pause/Stop, material, leveling
   Cancel, diagnostics, Web connection cleanup, and a long soak. lighttpd
   stays the HTTP front end; evaluate FastCGI/SCGI transport offload only if
   it improves connection cleanup, uploads, SSE, recovery, and total resource
   use.
7. Close the remaining gaps against UltiMaker firmware and finish Deneb's own
   features, on the image: repeat the comparison with UltiMaker firmware,
   close what is missing, and complete the feature list in
   [roadmap Phase 6](PLATFORM_MODERNIZATION_ROADMAP.md#phase-6---stock-parity-and-deneb-features).
   The part that needs no printer is done early, in December 2026, on the
   owner's instruction. Proof on a printer is held until steps 1 to 6 are
   done, except for a gap that is a safety or release blocker, which is closed
   in step 6.
8. Port Connect controller support and host protocol behavior onto maintained
   Marlin and publish its source. The carried stock controller firmware and
   bootloader recovery stay available as the way back.

## Retired or frozen

Do not start or extend these. See
[the roadmap's classification](PLATFORM_MODERNIZATION_ROADMAP.md#how-to-classify-work).

| Item | State |
| --- | --- |
| Windows/WSL 2 build lane and PowerShell tooling | Retired; removed |
| A Windows-native build | Retired; not pursued |
| A port of the printer services from C to Rust or another language | Not pursued; C stays |
| Replacing lighttpd or removing the local Web UI | Not pursued; the image keeps both |
| Access-point, captive-portal, or DHCP-server networking | Retired; the image is client only |
| Old Deneb: releases, fixes, and backward compatibility for the stock image with a `.deneb` update package on top | Retired; no further work |
| The rolling `get-started` release, its nightly pre-release, and nightly or stable `.deneb` package releases | Retired; nothing is built for release or published. The image gets a new release process |
| The `.deneb` update-package builder and installer, the get-started bootstrap, stock file patching, and the stock menu prune | Retired; kept only to load test code onto a printer and as the starting point for the one-file install, and deleted in planned sequence step 5, after the one-file install of step 4 works |
| Migrating settings or data from UltiMaker firmware or old Deneb | Not pursued; both install as a full wipe |
| Signing, rollback metadata, and release channels for the `.deneb` update-package lane | Superseded; signing and rollback metadata come with the image format and installer, release channels with the image's new release process |
| A printer with no Python on the stock base | Superseded; to be proven on the image |

Detailed phase gates are in
[PLATFORM_MODERNIZATION_ROADMAP.md](PLATFORM_MODERNIZATION_ROADMAP.md).
