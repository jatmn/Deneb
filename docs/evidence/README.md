# Evidence Index

This directory contains dated proof and investigations. It is intentionally
separate from current status and planning.

| Evidence | Purpose |
| --- | --- |
| [INSTALLED_LAYOUT_2026-12-14.md](INSTALLED_LAYOUT_2026-12-14.md) | Full installed profile, package sizes, signature checks and host restore limits |
| [USB_REVIEW_2026-12-14.md](USB_REVIEW_2026-12-14.md) | Step 5 interactive RAM preview on one printer. Removing the stick closed the review and cleared the file listing. All six measured flash ranges matched after reboot |
| [FIRST_INSTALL_2026-12-13.md](FIRST_INSTALL_2026-12-13.md) | Step 4 single-file packaging, stock updater verification on one printer and controller recovery review |
| [AVR_STOCK_PROGRAM_2026-12-13.md](AVR_STOCK_PROGRAM_2026-12-13.md) | Step 3 read-only controller flash backup, measured stock padding and simulated application refresh, interruption and recovery |
| [AVR_RAM_PROBE_2026-12-13.md](AVR_RAM_PROBE_2026-12-13.md) | Step 3 partial. A short read failed. A temporary full-page verifier matched the ATmega2560 signature and all 71,816 listed bytes on one printer. Live status resumed |
| [STOCK_USB_RECOVERY_2026-12-13.md](STOCK_USB_RECOVERY_2026-12-13.md) | Step 2 partial. After automatic USB recovery on one legacy Deneb install, Linux reported UltiMaker 1.5.3 and stock services started. The final 179 bytes differed from the file after startup |
| [STOCK_RAM_MATCH_2026-12-13.md](STOCK_RAM_MATCH_2026-12-13.md) | Step 2 RAM read passed on one printer. The stock application length, CRC-32 and SHA-256 matched in one boot. This RAM test did not exercise flash recovery |
| [STOCK_RAM_HANDOFF_2026-12-13.md](STOCK_RAM_HANDOFF_2026-12-13.md) | Step 2 diagnostic booted after one authorized reconnect. The kernel rejected the length handoff. The separate count and checksum checks have host evidence only |
| [STOCK_RAM_COUNTS_2026-12-13.md](STOCK_RAM_COUNTS_2026-12-13.md) | Step 2 on one printer. Repeated counts and the Deneb CRC matched. The host rejected the USB stop reply before the stock memory check |
| [STOCK_RAM_SERIAL_2026-12-13.md](STOCK_RAM_SERIAL_2026-12-13.md) | Step 2 stopped before the first RAM checksum request. Host replay covers the damaged second-load reply |
| [INTERACTIVE_RAM_2026-12-13.md](INTERACTIVE_RAM_2026-12-13.md) | Step 5 RAM preview, three stopped transfers, touchscreen setup, live status and local HTTPS on one printer |
| [TOUCHSCREEN_CAPTURES_2026-12-13.md](TOUCHSCREEN_CAPTURES_2026-12-13.md) | Source revisions of the 21 host captures and the Home logo comparison |
| [PRODUCT_PARITY_2026-12-12.md](PRODUCT_PARITY_2026-12-12.md) | Step 7 remote activity, guarded jog and candidate slicer output |
| [TOUCH_PREPARATION_2026-12-12.md](TOUCH_PREPARATION_2026-12-12.md) | Step 7 materials, job review, fault and cloud state |
| [MATERIAL_IDENTITY_2026-12-12.md](MATERIAL_IDENTITY_2026-12-12.md) | Step 7 material profile sources and catalog identity |
| [UPLOAD_RECEIPTS_2026-12-12.md](UPLOAD_RECEIPTS_2026-12-12.md) | Step 7 lost upload replies and retry behavior |
| [WEB_WIFI_2026-12-12.md](WEB_WIFI_2026-12-12.md) | Step 7 client Wi-Fi, diagnostics and uploads |
| [DF_CLIENT_SOAK_2026-12-12.md](DF_CLIENT_SOAK_2026-12-12.md) | Step 7 local reconnect and TLS cycles |
| [RELEASE_CHECK_2026-12-12.md](RELEASE_CHECK_2026-12-12.md) | Step 7 manual release lookup |
| [DIAGNOSTIC_SUMMARY_2026-12-12.md](DIAGNOSTIC_SUMMARY_2026-12-12.md) | Step 6 Bounded diagnostic summary for USB |
| [WEB_RECOVERY_2026-12-12.md](WEB_RECOVERY_2026-12-12.md) | Step 6 Web edge, client recovery and asynchronous settings |
| [LEVEL_CANCEL_2026-12-12.md](LEVEL_CANCEL_2026-12-12.md) | Step 6 Leveling cancellation and restart |
| [MATERIAL_FLOW_2026-12-12.md](MATERIAL_FLOW_2026-12-12.md) | Step 6 Material temperature and operation checks |
| [IMAGE_WORKFLOWS_2026-12-12.md](IMAGE_WORKFLOWS_2026-12-12.md) | Step 6 Resume position confirmation, stream errors, mixed job memory and service sampling |
| [IMAGE_ADMIN_SETTINGS_2026-12-12.md](IMAGE_ADMIN_SETTINGS_2026-12-12.md) | Step 5 interactive SSH, Web visibility and HTTPS administration tests |
| [OPENWRT_SD_MANAGER_2026-12-12.md](OPENWRT_SD_MANAGER_2026-12-12.md) | Step 5 microSD mount selection and synthetic format checks |
| [IMAGE_PRODUCT_2026-12-12.md](IMAGE_PRODUCT_2026-12-12.md) | Step 5 signed controller content, development inventory and update limits |
| [CONNECT_CONTRACT_2026-12-11.md](CONNECT_CONTRACT_2026-12-11.md) | Step 8 Connect v1 command inventory, wire examples and response tests |
| [PRINT_CONFLICT_2026-12-11.md](PRINT_CONFLICT_2026-12-11.md) | Step 7 queued-job material and nozzle comparison and stale choice tests |
| [GENERATED_G10_2026-12-11.md](GENERATED_G10_2026-12-11.md) | Step 6 startup and prime sequences without unsupported generated retracts |
| [JOB_CLEANUP_2026-12-11.md](JOB_CLEANUP_2026-12-11.md) | Step 6 host memory samples over 10,000 synthetic job cycles |
| [MANUAL_HEAT_2026-12-11.md](MANUAL_HEAT_2026-12-11.md) | Step 6 standalone heat, Stop and job classification |
| [PAUSE_STOP_2026-12-11.md](PAUSE_STOP_2026-12-11.md) | Step 6 stationary Pause, Resume and Stop, acknowledgement and heater tests |
| [WEB_API_LIFECYCLE_2026-12-11.md](WEB_API_LIFECYCLE_2026-12-11.md) | Step 6 split requests, stalled peers and four-client restart |
| [OPENWRT_25.12.6_DIAGNOSTICS_2026-12-12.md](OPENWRT_25.12.6_DIAGNOSTICS_2026-12-12.md) | Guided RAM checks on one printer at `961ed38`, five first contacts, both reset durations, controller reports and partial CRC readings |
| [OPENWRT_25.12.6_MONITOR_2026-12-12.md](OPENWRT_25.12.6_MONITOR_2026-12-12.md) | RAM boot of `00b4aa1` on one printer, partial CRC32 readings, touchscreen, live temperatures and card inventory |
| [IMAGE_MAINTENANCE_2026-12-12.md](IMAGE_MAINTENANCE_2026-12-12.md) | Step 5 host reset confirmation and exclusion, first-run setup and read-only USB discovery |
| [WEB_HTTPS_2026-12-11.md](WEB_HTTPS_2026-12-11.md) | Step 5 per-printer HTTPS, host proxy tests and remaining device checks |
| [IMAGE_UPDATE_FORMAT_2026-12-11.md](IMAGE_UPDATE_FORMAT_2026-12-11.md) | Step 5 offline signed update framing and component version checks |
| [INSTALL_REHEARSAL_2026-12-11.md](INSTALL_REHEARSAL_2026-12-11.md) | Step 4 image framing, generic profile rejection and one-file transport |
| [AVR_APPLICATION_REHEARSAL_2026-12-11.md](AVR_APPLICATION_REHEARSAL_2026-12-11.md) | Step 3 native inspection and STK500v2 simulation using the carried firmware |
| [STOCK_RAM_TRANSFERS_2026-12-12.md](STOCK_RAM_TRANSFERS_2026-12-12.md) | Step 2 on one printer. Both attempts stopped before Deneb ran. Only the diagnostic CRC was confirmed in RAM |
| [STOCK_RAM_VERIFIER_2026-12-12.md](STOCK_RAM_VERIFIER_2026-12-12.md) | Original Step 2 diagnostic build, early length, CRC-32 and SHA-256 checks, and the proposed handoff from the bootloader |
| [STOCK_RAM_READ_2026-12-12.md](STOCK_RAM_READ_2026-12-12.md) | Step 2 RAM verification failed on one printer because the serial reply lacked a complete byte count. No CRC was requested and recovery remains untested |
| [STOCK_RECOVERY_PREFLIGHT_2026-12-11.md](STOCK_RECOVERY_PREFLIGHT_2026-12-11.md) | Step 2 stock download, raw payload checks and supervised recovery gates |
| [OPENWRT_25.12.6_PACKAGES_2026-12-11.md](OPENWRT_25.12.6_PACKAGES_2026-12-11.md) | Step 1 piece 6 status-only RAM packages and supervised checks |
| [OPENWRT_25.12.6_CONTROLS_2026-12-11.md](OPENWRT_25.12.6_CONTROLS_2026-12-11.md) | Step 1 piece 5 backlight control, buzzer isolation and passive reset button |
| [OPENWRT_25.12.6_TOUCH_2026-12-11.md](OPENWRT_25.12.6_TOUCH_2026-12-11.md) | Step 1 piece 4 FT5422 interrupt routing, raw axes and measured tap positions |
| [OPENWRT_25.12.6_DISPLAY_2026-12-11.md](OPENWRT_25.12.6_DISPLAY_2026-12-11.md) | Step 1 piece 3 ILI9341 driver choice, framebuffer contract, RAM-boot checks and panel test |
| [OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md](OPENWRT_25.12.6_PRINTER_DT_RAMBOOT_2026-12-11.md) | Step 1 piece 2 target proof: CI-built Deneb OpenWrt 25.12.6 / Linux 6.12.112 RAM-boot artifact with committed printer device tree boots on the UltiMaker 2+ Connect to a serial console with identical before/after hashes across all compared flash partitions (all except the installed firmware's writable overlay) |
| [CONTROLLER_PROGRAMMING_ROUTE_2026-12-10.md](CONTROLLER_PROGRAMMING_ROUTE_2026-12-10.md) | How UltiMaker's firmware programs the motion controller's bootloader from the Omega2+ module, read from the stock image, and the boards and connectors that carry it, from the owner's photos; also a test on the printer that sounds the buzzer through GPIO 18 |
| [OPENWRT_6.12_TARGET_PROBE_2026-12-09.md](OPENWRT_6.12_TARGET_PROBE_2026-12-09.md) | Non-destructive RAM boot of the upstream OpenWrt 25.12.6 / Linux 6.12 kernel on one printer: bootloader behaviour, what works, and what an owned image must fix |
| [MIPS_SHARED_ZMQ_EVALUATION_2026-12-04.md](MIPS_SHARED_ZMQ_EVALUATION_2026-12-04.md) | Current-toolchain MIPS shared ZeroMQ/C++ runtime size, ABI, compatibility, and license evaluation (scoped to Phase 3 OpenWrt image) |
| [STATE_MACHINE_REPAIRS_2026-11-09.md](STATE_MACHINE_REPAIRS_2026-11-09.md) | State-transition source repairs, host regression boundaries and dispositions for all 49 audited workflows |
| [TARGET_AUTOMATION_2026-07-10.md](TARGET_AUTOMATION_2026-07-10.md) | Latest bounded target automation, safety limits, passes, blocked tests, and discovered defects |
| [OPENWRT_STARTUP_2026-12-11.md](OPENWRT_STARTUP_2026-12-11.md) | Step 5 startup timing, supervised full-screen splash and animation check after the stationary bar, host tests of first-run setup |
| [BASELINE_MEASUREMENTS.md](BASELINE_MEASUREMENTS.md) | Historical stock and Deneb resource measurements |
| [FIRMWARE_AUDIT.md](FIRMWARE_AUDIT.md) | Stock firmware/platform inventory and dated device snapshots |
| [DF_LIFECYCLE_CLASSIFICATION.md](DF_LIFECYCLE_CLASSIFICATION.md) | Digital Factory lifecycle measurements and ownership investigation |
| [OPENWRT_SD_STORAGE_2026-12-11.md](OPENWRT_SD_STORAGE_2026-12-11.md) | Step 5 microSD checks, first-card receipt and job, upload and maintenance exclusion on the host |
| [SD_CARD_STORAGE_FINDINGS.md](SD_CARD_STORAGE_FINDINGS.md) | Storage layout, filesystem finding, repair, and verification |
| [PRINTSVC_LEGACY_PARITY_AUDIT.md](PRINTSVC_LEGACY_PARITY_AUDIT.md) | Legacy native-print-service parity investigation |
| [PRINTSVC_STOCK_PARITY_REVIEW.md](PRINTSVC_STOCK_PARITY_REVIEW.md) | Stock/native behavior comparison |
| [SLICER_PREFLIGHT_2026-12-11.md](SLICER_PREFLIGHT_2026-12-11.md) | Step 7 offline command checks for plain slicer output and remaining profile gates |
| [MARLIN_COMMAND_PROTOCOL_AUDIT.md](MARLIN_COMMAND_PROTOCOL_AUDIT.md) | Connect command, response, serial-protocol, modern-Marlin conflict, and slicer-profile audit |
| [UPSTREAM_PLATFORM_RESEARCH_2026-07-22.md](UPSTREAM_PLATFORM_RESEARCH_2026-07-22.md) | Dated OpenWrt and Marlin version, hardware-support, and community research used by the modernization roadmap |
| [PRINTSVC_TARGET_EVIDENCE_HISTORY.md](PRINTSVC_TARGET_EVIDENCE_HISTORY.md) | Package-specific native print-service results, superseded successes, and active-soak investigation history |

Evidence files may retain chronological detail when it is necessary to
understand a conclusion. They must not describe themselves as the current
project plan. Promote only concise conclusions and remaining blockers into
`../PROJECT_STATUS.md`.
