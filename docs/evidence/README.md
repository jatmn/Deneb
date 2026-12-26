# Evidence index

Use [project status](../PROJECT_STATUS.md) for the current release gates.
Each record covers only its named build and test conditions. A host test
or a RAM boot cannot establish that an installed image works on hardware.

## Installation and updates

- [The installed image on an emulated printer: network, updates, prints and a long run](INSTALLED_IMAGE_EMULATION_2026-12-24.md)
- [Installed filesystem, sizes and host restore limits](INSTALLED_LAYOUT_2026-12-14.md)
- [USB install files sorted by content, no installer](INSTALL_FILE_CLASSIFICATION_2026-12-14.md)
- [Deneb signatures in the update scan, usign, host only](IMAGE_UPDATE_SIGNATURES_2026-12-14.md)
- [Touchscreen install from USB, disabled in every image](IMAGE_INSTALL_FLOW_2026-12-14.md)
- [Installable image and a package that would write it, nothing written](INSTALL_PATH_2026-12-22.md)
- [First boot reads the controller back and creates the receipt, host tests only](FIRST_BOOT_CONTROLLER_CHECK_2026-12-23.md)
- [First boot can write the controller, off in every image, simulation only](CONTROLLER_REPAIR_2026-12-23.md)
- [What the printer's bootloader does with a USB stick, read and emulated](BOOTLOADER_USB_RECOVERY_2026-12-23.md)
- [One-file stock console check without menu installation](FIRST_INSTALL_2026-12-13.md)
- [Image layout and rejected generic profiles](INSTALL_REHEARSAL_2026-12-11.md)
- [Signed update framing and component versions](IMAGE_UPDATE_FORMAT_2026-12-11.md)
- [Controller payload, inventory and update limits](IMAGE_PRODUCT_2026-12-12.md)
- [Reset confirmation and first-run checks](IMAGE_MAINTENANCE_2026-12-12.md)
- [Factory reset steps, disabled in the image](IMAGE_FACTORY_RESET_2026-12-14.md)
- [SSH and Web administration](IMAGE_ADMIN_SETTINGS_2026-12-12.md)
- [Image version identity and build-info record](VERSION_IDENTITY_2026-12-14.md)

## Stock recovery

- [Stock boot after USB recovery, missing preboot readback](STOCK_USB_RECOVERY_2026-12-13.md)
- [Stock payload and recovery prerequisites](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md)
- [Matching length, CRC and SHA-256 in RAM only](STOCK_RAM_MATCH_2026-12-13.md)
- [Rejected kernel length handoff](STOCK_RAM_HANDOFF_2026-12-13.md)
- [Repeated counts and rejected USB stop reply](STOCK_RAM_COUNTS_2026-12-13.md)
- [Damaged second-load reply](STOCK_RAM_SERIAL_2026-12-13.md)
- [Two stopped transfers](STOCK_RAM_TRANSFERS_2026-12-12.md)
- [Incomplete byte count](STOCK_RAM_READ_2026-12-12.md)
- [Original diagnostic and serial calibration](STOCK_RAM_VERIFIER_2026-12-12.md)

## Controller

- [Flash backup and simulated recovery](AVR_STOCK_PROGRAM_2026-12-13.md)
- [Failed short read and full-page comparison](AVR_RAM_PROBE_2026-12-13.md)
- [Application inspection and simulated serial protocol](AVR_APPLICATION_REHEARSAL_2026-12-11.md)
- [Stock programmer and board connections](CONTROLLER_PROGRAMMING_ROUTE_2026-12-10.md)
- [Command and response compatibility](MARLIN_COMMAND_PROTOCOL_AUDIT.md)
- [Start-up message about the 24 V power switch, from source and one stock log](CONTROLLER_POWER_SWITCH_CHECK_2026-12-22.md)

## Boot, display and storage

- [Setup, splash timing and panel checks](OPENWRT_STARTUP_2026-12-11.md)
- [One USB file reviewed and removed in RAM](USB_REVIEW_2026-12-14.md)
- [Languages, USB folders, slicer job review and Web pages in RAM](RAM_PREVIEW_ROUND1_2026-12-22.md)
- [Three fixes confirmed, Run checks and a boot with no network time in RAM](RAM_PREVIEW_FOLLOWUP_2026-12-22.md)
- [USB helper start-up time, the clock message and Run checks in Dutch in RAM](RAM_PREVIEW_THIRD_BOOT_2026-12-22.md)
- [Slicer previews, mismatch line and built-in materials in RAM](SLICER_PREVIEW_MATERIAL_RAM_2026-12-18.md)
- [USB mounts on the installed image](INSTALLED_USB_MEDIA_2026-12-14.md)
- [Three stopped transfers and one interactive boot](INTERACTIVE_RAM_2026-12-13.md)
- [Card selection, leases and simulated formatting](OPENWRT_SD_STORAGE_2026-12-11.md)
- [Reformat option on the touchscreen and the Web UI](SD_CARD_REFORMAT_2026-12-14.md)
- [Tap and reset measurements on `961ed38`](OPENWRT_25.12.6_DIAGNOSTICS_2026-12-12.md)
- [Status monitor and card inventory on `00b4aa1`](OPENWRT_25.12.6_MONITOR_2026-12-12.md)
- [Status-only package build](OPENWRT_25.12.6_PACKAGES_2026-12-11.md)
- [Backlight, buzzer and reset input](OPENWRT_25.12.6_CONTROLS_2026-12-11.md)
- [Touch routing and missed taps](OPENWRT_25.12.6_TOUCH_2026-12-11.md)
- [Panel driver and framebuffer](OPENWRT_25.12.6_DISPLAY_2026-12-11.md)
- [Printer device tree and flash comparison](OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md)
- [Upstream kernel probe](OPENWRT_6.12_TARGET_PROBE_2026-12-09.md)

## Printing and touchscreen

- [Full-file job checks and admission failures](JOB_ADMISSION_2026-12-14.md)
- [Pause lifts and parks the nozzle](PAUSE_PARK_2026-12-23.md)
- [Pause in place, Resume and Stop host fixtures](PAUSE_STOP_2026-12-11.md)
- [Lost and damaged packets to the controller, heater shutdown after a fault](LOST_PACKETS_2026-12-25.md)
- [A controller that has stopped itself](CONTROLLER_STOPPED_2026-12-25.md)
- [Position confirmation, stream errors and memory](IMAGE_WORKFLOWS_2026-12-12.md)
- [10,000 synthetic job cycles](JOB_CLEANUP_2026-12-11.md)
- [Manual heat and Stop](MANUAL_HEAT_2026-12-11.md)
- [Leveling cancellation and restart](LEVEL_CANCEL_2026-12-12.md)
- [Material temperature and operation checks](MATERIAL_FLOW_2026-12-12.md)
- [Material browser order, incomplete names and paging](MATERIAL_BROWSER_2026-12-14.md)
- [Built-in UltiMaker materials and their temperatures](BUILT_IN_MATERIALS_2026-12-24.md)
- [Diagnostic export limits and installed packaging](DIAGNOSTIC_SUMMARY_2026-12-12.md)
- [Material identity, local review and fault screens](TOUCH_PREPARATION_2026-12-12.md)
- [Material and nozzle mismatch decisions](PRINT_CONFLICT_2026-12-11.md)
- [USB print preview and mismatch page](PRINT_PREPARATION_2026-12-14.md)
- [Interrupted-print and update notices, no resume](RECOVERED_PRINT_UPDATE_NOTICE_2026-12-14.md)
- [Heaters, leftover moves and the queue after a service restart](SERVICE_RESTART_2026-12-24.md)
- [Host capture revisions](TOUCHSCREEN_CAPTURES_2026-12-13.md)
- [Remote activity, guarded jog and slicer output](PRODUCT_PARITY_2026-12-12.md)
- [Plain G-code profile checks](SLICER_PREFLIGHT_2026-12-11.md)
- [PrusaSlicer and OrcaSlicer profiles and admission command report](SLICER_PROFILES_2026-12-14.md)
- [Material and nozzle in PrusaSlicer and OrcaSlicer jobs](SLICER_MATERIAL_NOZZLE_2026-12-18.md)
- [PrusaSlicer and OrcaSlicer prints on an emulated printer](SLICER_PRINT_EMULATED_2026-12-25.md)
- [Startup and priming without generated retracts](GENERATED_G10_2026-12-11.md)

## Web, Cura and Digital Factory

- [Desktop Cura 5.14.1 with an emulated printer](CURA_DESKTOP_2026-12-25.md)
- [Cura 5.13 upload and cancellation checks](CURA_CLEANUP_2026-12-20.md)
- [Per-printer HTTPS and proxy tests](WEB_HTTPS_2026-12-11.md)
- [TLS range for the bundled client on the RAM preview](WEB_TLS_CLIENT_2026-12-14.md)
- [Installed HTTPS with the bundled MIPS client on loopback](WEB_TLS_LOOPBACK_2026-12-20.md)
- [Version, certificate and HTTPS on the wired RAM preview](WIRED_PREVIEW_IDENTITY_2026-12-17.md)
- [HTTPS route audit, certificate policy and cost procedure](WEB_HTTPS_ROUTES_2026-12-14.md)
- [Image route and HTTPS tests under parallel load](WEB_IMAGE_TEST_FLAKES_2026-12-15.md)
- [Client recovery and asynchronous settings](WEB_RECOVERY_2026-12-12.md)
- [Stalled peers and concurrent clients](WEB_API_LIFECYCLE_2026-12-11.md)
- [Wi-Fi, diagnostics and uploads](WEB_WIFI_2026-12-12.md)
- [Lost replies and upload retries](UPLOAD_RECEIPTS_2026-12-12.md)
- [Free print storage before a browser upload](WEB_UPLOAD_SPACE_2026-12-14.md)
- [Browser upload phases, cancel and job history results](WEB_UPLOAD_PROGRESS_HISTORY_2026-12-15.md)
- [Accessibility scan of the Web pages](WEB_ACCESSIBILITY_2026-12-25.md)
- [Manual release lookup](RELEASE_CHECK_2026-12-12.md)
- [Release lookup off switch and offline parser tests](RELEASE_CHECK_SWITCH_2026-12-14.md)
- [Local reconnect and TLS cycles](DF_CLIENT_SOAK_2026-12-12.md)
- [Connect v1 wire examples and response tests](CONNECT_CONTRACT_2026-12-11.md)
- [Network security model inventory, request probes and check](SECURITY_MODEL_2026-12-14.md)

## Earlier installations and source comparisons

- [Package results and the superseding Pause failure](PRINTSVC_TARGET_EVIDENCE_HISTORY.md)
- [Stock and native service comparison](PRINTSVC_STOCK_PARITY_REVIEW.md)
- [Bounded target tests and blocked cases](TARGET_AUTOMATION_2026-07-10.md)
- [49 workflow boundaries and host coverage](STATE_MACHINE_REPAIRS_2026-11-09.md)
- [Stock and Deneb resource measurements](BASELINE_MEASUREMENTS.md)
- [Stock platform inventory](FIRMWARE_AUDIT.md)
- [Storage layout and repair](SD_CARD_STORAGE_FINDINGS.md)
- [Connector ownership and measurements](DF_LIFECYCLE_CLASSIFICATION.md)
- [Shared runtime size and compatibility](MIPS_SHARED_ZMQ_EVALUATION_2026-12-04.md)
- [OpenWrt and Marlin research](UPSTREAM_PLATFORM_RESEARCH_2026-07-22.md)

Keep measurements, failures and limitations with the result. Include
chronology only when it explains the outcome. Put current priorities
in the dashboard and acceptance criteria in the [roadmap](../PLATFORM_MODERNIZATION_ROADMAP.md).
