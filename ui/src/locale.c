/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Locale/i18n implementation.
 * Loads JSON locale files from /etc/deneb/locales/<lang>.json
 * Keeps embedded English defaults and a compact overlay for one locale.
 */

#include "locale.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef LOCALE_DIR
#define LOCALE_DIR      "/etc/deneb/locales"
#endif
#define MAX_FILE_SIZE   49152   /* value_offsets are 16 bits wide */
#define MAX_ENTRIES     448
#define MAX_KEY_LEN     48
#define MAX_VAL_LEN     128
#define MAX_LANG_LEN    16

/* Embedded English defaults - matches en.json */
static const struct { const char *key; const char *val; } en_defaults[] = {
    {"menu.status", "Home"},
    {"menu.print", "Print from USB"},
    {"menu.material", "Material"},
    {"menu.maintenance", "Maintenance"},
    {"menu.jog", "Manual Control"},
    {"menu.temp", "Temperature"},
    {"menu.settings", "Settings"},
    {"home.no_link", "No live link"},
    {"preview.locked", "Disabled in RAM preview"},
    {"preview.read_only", "RAM preview - Read only"},
    {"preview.card_info_fmt", "%s, %s partition(s)"},
    {"preview.no_usb", "Insert a trusted FAT USB drive"},
    {"preview.fault", "Error - last reported temperatures"},
    {"settings.admin", "Access and storage"},
    {"release.check", "Check for update"},
    {"release.info", "Contact deneb3d.dev once. No firmware is installed."},
    {"release.busy", "Checking deneb3d.dev..."},
    {"release.none", "No stable release published."},
    {"release.newer", "Newer release available"},
    {"release.current", "No newer release. Latest stable"},
    {"release.dev", "Cannot compare this build. Latest stable"},
    {"release.failed", "Could not check for updates. Try again."},
    {"admin.ssh", "Use a trusted network. Change the public root password (deneb) before enabling SSH."},
    {"admin.web", "Hiding Web pages leaves the REST API and Cura available."},
    {"admin.on", "On - tap to turn off"},
    {"admin.off", "Off - tap to turn on"},
    {"admin.refresh", "Refresh"},
    {"admin.pair", "Web UI pairing code"},
    {"pair.hint", "Enter this code in the Web UI. It works once."},
    {"pair.valid_fmt", "Valid for %s"},
    {"pair.ended", "Code used or expired"},
    {"pair.failed", "Could not create a code. Try again."},
    {"pair.new", "New code"},
    {"admin.card_ready", "microSD ready on partition"},
    {"admin.card_idle", "microSD not in use"},
    {"admin.card_missing", "No microSD card detected"},
    {"usb.waiting", "USB timed out. Tap the refresh icon."},
    {"usb.review_timeout", "USB timed out. Tap Review print."},
    {"usb.review_pending", "Waiting for USB to retry review..."},
    {"admin.preview", "Preview (data / logs)"},
    {"admin.no_preview", "Card preview unavailable"},
    {"admin.unknown", "Outcome unknown. Check settings before retrying."},
    {"admin.clock_unset", "The clock is not set. Connect a network that provides the time, then try again."},
    {"app.name", "Deneb"},
    {"reset.scope", "Erase settings, passwords and Deneb SD card print files, print history, material catalog and logs? Other files stay."},
    {"reset.confirm", "Erase and reset"},
    {"reset.after", "SSH turns off. The controller resets to defaults. Setup starts after restart."},
    {"reset.disabled", "Reset is disabled until recovery is proven."},
    {"reset.unavailable", "Check the card, release reset and finish any print or upload. Open reset again."},
    {"reset.incomplete", "Reset incomplete. Prints and uploads blocked. Service required."},
    {"reset.blocked", "Maintenance incomplete. Prints and uploads blocked. Service required."},
    {"reset.expired", "Confirmation expired. Open reset again."},
    {"reset.restarting", "Restarting into setup..."},
    {"update.hint", "Insert a USB drive and scan for updates."},
    {"update.scanning", "Scanning USB..."},
    {"update.count", "USB install files"},
    {"update.refused", "Refused: "},
    {"update.deneb", "Deneb image (signature not checked)"},
    {"update.wrong_board", "wrong printer or flash layout"},
    {"update.openwrt", "OpenWrt without Deneb signature"},
    {"update.legacy", "old Deneb package"},
    {"update.stock_warning", "UltiMaker firmware found. It would replace Deneb. Not available on this test image."},
    {"update.incomplete", "USB scan incomplete"},
    {"update.disabled", "Installation is disabled until recovery and signature checks are proven."},
    {"update.rescan", "Scan USB"},
    {"setup.title", "Deneb setup"},
    {"setup.welcome", "Welcome to Deneb"},
    {"setup.intro", "Choose your language, then check your microSD card and how to connect your printer safely."},
    {"setup.card", "Print storage"},
    {"setup.card_ready", "Your microSD card is ready. Keep it installed for print jobs and uploads."},
    {"setup.network", "Use a trusted network"},
    {"setup.trust", "Anyone on the local network can send jobs. Open Web access lets them enable SSH. Change the default root password (deneb)."},
    {"setup.unsaved", "Setup could not be saved"},
    {"setup.session", "Try again or continue for now. Setup may appear again when you restart."},
    {"setup.next", "Next"},
    {"setup.back", "Back"},
    {"setup.finish", "Finish"},
    {"setup.skip", "Continue once"},
    {"setup.retry", "Try again"},
    {"status.remote", "LAN request"},
    {"lan.title", "LAN requests"},
    {"lan.tip", "Routed means sent for processing. No sender or result is recorded."},
    {"lan.empty", "No LAN records available."},
    {"lan.age_fmt", "%s ago"},
    {"lan.job", "Job"},
    {"lan.routed", "Routed"},
    {"lan.denied", "Denied"},
    {"status.idle", "Idle"},
    {"status.printing", "Printing"},
    {"status.paused", "Paused"},
    {"status.pausing", "Pausing"},
    {"status.heating", "Heating"},
    {"status.cooling", "Cooling"},
    {"status.error", "Error"},
    {"status.job_warning", "G-code warning"},
    {"status.job_advice", "Job accepted. Go back for print controls. Check the slicer settings before printing this file again."},
    {"refusal.title", "File refused"},
    {"refusal.ack", "Acknowledge"},
    {"refusal.hint", "Check the file. Acknowledging clears this message without starting a print."},
    {"refusal.wait", "Waiting for status"},
    {"refusal.unconfirmed", "Unconfirmed. Check Status."},
    {"refusal.failed", "Acknowledgement failed. Check Status."},
    {"status.complete", "Complete"},
    {"status.preparing", "Preparing"},
    {"status.nozzle", "Nozzle"},
    {"status.bed", "Bed"},
    {"status.total", "Total"},
    {"status.left", "Left"},
    {"status.no_file", "No file loaded"},
    {"print.no_files", "No printable files found"},
    {"print.local_incomplete", "Local file scan incomplete"},
    {"print.saved", "Saved jobs"},
    {"print.import", "Save G-code"},
    {"print.import_hint", "Save the model to the card, then review it before starting."},
    {"print.keep_usb", "Leave USB in until done, or tap Save G-code."},
    {"print.importing", "Saving to card. Back cancels."},
    {"print.import_failed", "Cannot save. Check the file and card."},
    {"print.exists", "Name in use. Rename the file on USB."},
    {"print.space", "Not enough space on the card."},
    {"print.bad_size", "Size unclear or outside 223 x 220 x 205 mm."},
    {"print.page", "Page"},
    {"print.delete", "Delete"},
    {"print.delete_confirm", "Permanently delete this job from the microSD card?"},
    {"print.deleting", "Deleting..."},
    {"print.deleted_fmt", "Deleted: %s"},
    {"print.delete_busy", "Not deleted. The printer is busy or a file is being uploaded. Try again later."},
    {"print.delete_unknown", "Deletion unconfirmed. The job may be back after a restart. Check the card."},
    {"print.delete_failed", "Not deleted. Check the card."},
    {"print.unreadable", "Cannot read this file."},
    {"storage.install", "Switch off and install a microSD card.\n4 GB minimum, 8 GB recommended."},
    {"storage.changed", "Card changed. No data erased. Switch off and reinstall the accepted microSD card."},
    {"storage.empty", "Blank card verified. This test image cannot prepare it. Switch off and fit another card.\n4 GB minimum, 8 GB recommended."},
    {"storage.replace", "Card changed. Use this card and keep its files?"},
    {"storage.reformat", "Card changed. Back up its files before formatting or use a different card."},
    {"storage.use", "Use as is"},
    {"storage.failed", "Card not accepted. Check the card and try again."},
    {"storage.volume", "Cannot write to this card. Use another microSD card or back up your files before reformatting.\n4 GB minimum, 8 GB recommended."},
    {"storage.unavailable", "Storage unavailable. Check the card and wait for maintenance to finish."},
    {"storage.preparing", "Checking the first microSD card. A blank card will be prepared. Keep power on and leave the card in. Reopen Print to check."},
    {"print.start", "Start Print"},
    {"print.stop", "Stop"},
    {"print.pause", "Pause"},
    {"print.resume", "Resume"},
    {"print.failed", "failed"},
    {"print.resume_blocked", "No nozzle target. Use Stop."},
    {"print.load_first", "Load material first."},
    {"stop.title", "Stop this print?"},
    {"stop.message", "A stopped print cannot be continued. Nothing changes until you decide."},
    {"stop.back", "No, go back"},
    {"print.unconfirmed", "unconfirmed"},
    {"print.cancel", "Cancel"},
    {"print.selected_fmt", "Selected\n%s\n\nReview material/nozzle before starting."},
    {"print.ready", "Ready to start selected file"},
    {"print.select_first", "Select a file first"},
    {"print.starting_fmt", "Starting: %s"},
    {"print.send_failed", "Error: send failed"},
    {"print.pausing", "Pausing..."},
    {"print.resuming", "Resuming..."},
    {"print.resumed", "Resumed"},
    {"print.stopping", "Stopping..."},
    {"print.queue_uncleared", "Stop sent. Queue not cleared."},
    {"print.cancelled", "Cancelled"},
    {"print.select_usb_file", "Select a USB print file"},
    {"print_conflict.title", "Print mismatch"},
    {"print_conflict.loaded", "Installed"},
    {"print_conflict.required", "File requires"},
    {"print_conflict.continue", "Continue Anyway"},
    {"print_conflict.cancel", "Cancel"},
    {"print_conflict.close", "Close"},
    {"print_conflict.expired", "Job changed. Close to refresh."},
    {"print_conflict.unconfirmed", "Unconfirmed. Check job status."},
    {"print_conflict.cleanup_failed", "Sent. Check job status."},
    {"print_conflict.invalid", "Invalid job details. Cancel only."},
    {"print_conflict.check_loaded", "Continue only if the required material is loaded."},
    {"print_conflict.action_failed", "Unable to update print. Try again."},
    {"material.load", "Load Material"},
    {"material.load_short", "Load"},
    {"material.unload", "Unload Material"},
    {"material.unload_short", "Unload"},
    {"material.change", "Change Material"},
    {"material.load_change", "Load / Change Material"},
    {"material.set", "Set Material"},
    {"material.feed", "Feed 1 mm"},
    {"material.retract", "Retract 1 mm"},
    {"material.step_ready", "Ready. Each tap moves 1 mm."},
    {"material.move", "Move Material"},
    {"material.finish_move", "Finish Material Move"},
    {"material.stop", "Stop"},
    {"material.brand", "Choose brand"},
    {"material.limit", "Choose brand (limited list)"},
    {"material.memory", "Low memory. Only built-in materials are shown."},
    {"print.changed", "File or settings changed. Refresh and review."},
    {"print.requirements", "Material / nozzle (mm)"},
    {"print.archive", "Preview only. Export G-code for USB."},
    {"print.review", "Review print"},
    {"material.import", "Import Material"},
    {"material.insert_material", "New material? Choose it under Set Material first, then open Load / Change Material."},
    {"material.heat_unconfirmed", "Temperature change unconfirmed. Check target before continuing."},
    {"material.cancelling", "Stopping material movement and cooling..."},
    {"material.replace", "Open the feeder lever and pull the filament out by hand. Then tap Load, or tap Stop to cool."},
    {"material.load_lever", "1. Open the feeder lever."},
    {"material.load_push", "2. Push the filament in until it reaches the nozzle."},
    {"material.load_close", "3. Close the lever, then tap Load."},
    {"material.unload_feeder", "1. Tap Unload. The feeder pulls the filament back."},
    {"material.unload_lever", "2. When it stops, open the feeder lever."},
    {"material.unload_pull", "3. Pull the rest out by hand."},
    {"material.parking", "Moving the head to the front. Keep your hands clear."},
    {"material.not_parked", "The head did not park, so the material cannot be changed. Use Resume or Stop."},
    {"material.load_running", "Loading. Tap Done when clean filament comes out."},
    {"material.done", "Done"},
    {"material.old_hotter", "This also melts the old material in the nozzle. Tap Set to heat."},
    {"material.temp_unknown", "Print temperature unknown. Set the temperature for the hotter material, old or new."},
    {"material.choose_first", "New material? Choose it under Set Material first. Otherwise tap Set to heat."},
    {"material.loaded", "Load finished, nozzle off."},
    {"material.loaded_check", "Load ended, nozzle off. Tap Done if clean filament came out. If not, heat and load again."},
    {"material.loaded_name", "Nozzle off. Tap Done if this came out clean. Other material? Choose it under Set Material."},
    {"material.in_nozzle", "Already in the nozzle"},
    {"material.busy", "Printer busy or status unavailable"},
    {"material.cooling", "Cooling nozzle to 0C."},
    {"material.heating", "Heating nozzle to target temperature..."},
    {"material.set_target", "Set target temperature to start heating."},
    {"material.ready_to_move", "Nozzle ready. Load or unload material."},
    {"material.target_too_low", "Set target to at least 170C before moving material."},
    {"material.loading", "Loading material (210C)..."},
    {"material.unloading", "Unloading material (210C)..."},
    {"material.change_started", "Change material: unload started"},
    {"material.moving", "Moving material..."},
    {"material.move_unconfirmed", "Material move could not be confirmed."},
    {"material.stop_unconfirmed", "Material stop could not be confirmed."},
    {"material.current_fmt", "Current material: %s"},
    {"material.current_unknown", "Unknown"},
    {"material.move_finished", "Material move finished"},
    {"material.set_fmt", "Material set: %s"},
    {"material.importing", "Importing material profiles..."},
    {"material.import_incomplete_fmt", "Import incomplete. %s saved."},
    {"material.import_stopped_fmt", "Import stopped. %s confirmed, one save uncertain. Do not retry."},
    {"material.changed", "Profile changed or removed. Choose again."},
    {"settings.language", "Language"},
    {"settings.about", "About Deneb"},
    {"settings.network", "Network"},
    {"settings.maintenance", "Maintenance"},
    {"settings.nozzle_size", "Set Nozzle Size"},
    {"settings.nozzle_size_hint", "Select the installed nozzle size."},
    {"settings.digital_factory", "Digital Factory"},
    {"settings.frame_lighting", "Frame Lighting"},
    {"settings.touch_sound", "Touch sounds"},
    {"touch_sound.hint", "Play a short tone for taps, swipes and slider moves."},
    {"settings.startup_sound", "Startup melody"},
    {"startup_sound.hint", "Play a short melody at startup when Touch sounds are on."},
    {"settings.job_warnings", "G-code warnings"},
    {"job_warnings.hint", "For new jobs with unreviewed G-code. Jobs already being checked or printed keep their setting."},
    {"job_warnings.warn", "Warn"},
    {"job_warnings.reject", "Reject job"},
    {"settings.factory_reset", "Factory Reset"},
    {"settings.save_failed", "Save failed"},
    {"settings.save_unconfirmed", "Save unconfirmed"},
    {"language.en", "English"},
    {"language.nl", "Nederlands"},
    {"language.de", "Deutsch"},
    {"language.fr", "Français"},
    {"language.zh_Hans", "简体中文"},
    {"language.en_pirate", "Pirate English"},
    {"language.en_1337", "L33T English"},
    {"language.saved", "Language saved"},
    {"about.description", "Deneb is a community firmware mod for the UltiMaker 2+ Connect. Local-first, responsive, lightweight."},
    {"about.license", "Deneb MPL-2.0; LVGL MIT"},
    {"about.notices", "License files: Web UI > About"},
    {"about.version", "Version"},
    {"about.stock_base_fmt", "Stock base: %s"},
    {"about.printer_id", "Printer ID"},
    {"about.certifications", "Certifications"},
    {"error.title", "Error"},
    {"status.wait", "Waiting for status"},
    {"status.lost", "Status lost"},
    {"status.unknown_job", "Previous print outcome unknown"},
    {"status.cloud_job", "Cloud job"},
    {"error.details", "Error - tap for details"},
    {"error.thermal", "Temperature fault. Keep clear of hot parts. Have the heater and sensor checked before use."},
    {"error.motion", "Position may be unknown. Keep clear of the axes and check the motion system before use."},
    {"error.serial", "Controller link fault. Printer state is uncertain. Check communication before sending another command."},
    {"error.storage", "Storage fault. Check the card or USB drive and the job file when the printer is idle."},
    {"error.slow_bed", "The build plate did not get hot enough in time. The print has stopped. Keep cold drafts away, then try again."},
    {"error.slow_nozzle", "The nozzle did not get hot enough in time. The print has stopped. If it happens again, have the heater checked."},
    {"error.other", "Record the fault and check the printer before reuse. Closing this report leaves the fault unchanged."},
    {"error.nozzle", "Invalid nozzle temperature. Keep clear of hot parts. Have the nozzle sensor checked."},
    {"error.heater", "Nozzle heating fault. Keep clear of hot parts. Have the heater and sensor checked."},
    {"error.bed", "Invalid bed temperature. Keep clear of the plate. Have the bed sensor checked."},
    {"error.z", "Z limit switch fault. Keep clear. Do not move or home the axes. Have the Z drive and switch checked."},
    {"error.xy", "X/Y limit switch fault. Keep clear. Do not move or home the axes. Have the X/Y drives and switches checked."},
    {"error.position", "Move outside the build volume. Keep clear. Check the printer profile and model placement before slicing again."},
    {"error.electronics", "Controller electronics fault. Record the code and have the electronics checked before use."},
    {"error.power", "24 V power check failed. Do not use the printer. Have the power supply checked."},
    {"error.sensor_link", "Temperature sensor link lost. Keep clear of hot parts. Have the sensor connections checked."},
    {"error.unverified", "Controller firmware unverified. Motion is disabled. Have the installed firmware and verification record checked."},
    {"error.stopped", "The controller has stopped itself and ignores all moves. Switch the printer off and on again."},
    {"error.command", "Command failed. Check the printer state and the requested operation or G-code before retrying."},
    {"error.firmware", "Controller fault. Record the message and have the controller checked before use."},
    {"error.lost", "Printer state unknown. Check the printer before sending any commands."},
    {"error.cleared", "No fault reported"},
    {"error.recheck", "Check the printer and job status before use. Closing this page does not resume a print."},
    {"digital_factory.unknown", "No status available"},
    {"digital_factory.last_report", "Last cloud report"},
    {"error.er_code", "ER code"},
    {"error.ok", "OK"},
    {"confirm.title", "Confirm"},
    {"confirm.yes", "Yes"},
    {"confirm.no", "No"},
    {"jog.title", "Manual Control"},
    {"jog.x", "X"},
    {"jog.y", "Y"},
    {"jog.z", "Z"},
    {"jog.home", "Home"},
    {"jog.z_home", "Z Home"},
    {"jog.busy", "Printer busy or status unavailable"},
    {"jog.unconfirmed", "Move could not be confirmed."},
    {"jog.homes", "Homing first, then moving."},
    {"jog.homes_end", "Homing first. Stops at the end of the axis."},
    {"jog.end", "End of the axis. The move was shortened."},
    {"temp.title", "Temperature"},
    {"temp.nozzle", "Nozzle"},
    {"temp.bed", "Bed"},
    {"temp.set", "Set"},
    {"temp.cooldown", "Cooldown"},
    {"temp.auto_off", "Heaters turn off after 30 minutes without use."},
    {"cooldown.title", "Cooldown"},
    {"cooldown.message", "Cooling nozzle and bed to safe temperature."},
    {"maintenance.temperature", "Set Nozzle Temperature"},
    {"maintenance.update_firmware", "Update Firmware"},
    {"maintenance.move_buildplate", "Move Build Plate"},
    {"maintenance.level_buildplate", "Level Build Plate"},
    {"maintenance.diagnostics", "Diagnostics"},
    {"update.select", "Select a Deneb .deneb package from USB."},
    {"update.no_files", "No Deneb packages found on USB."},
    {"update.complete", "Update completed. Awaiting reboot."},
    {"maintenance.running", "Maintenance is running. Please wait."},
    {"maintenance.ended", "Maintenance ended. Its result is unavailable in this session."},
    {"update.failed", "Update failed. Check the update log before retrying."},
    {"factory_reset.complete", "Factory reset completed. Awaiting reboot."},
    {"factory_reset.failed", "Factory reset failed. Check the reset log before retrying."},
    {"update.started", "Update started. The printer may reboot."},
    {"update.tap_again_fmt", "Tap %s again to install"},
    {"update.check_releases", "Check Deneb releases"},
    {"update.check_pending", "Git release checks are pending private repo support"},
    {"network.title", "Network Configuration"},
    {"network.hostname_label", "Hostname:"},
    {"network.hostname_fmt", "Hostname: %s"},
    {"network.printer", "Printer"},
    {"network.addresses", "IPv4 addresses"},
    {"network.wifi_label", "WiFi:"},
    {"network.eth_label", "Ethernet:"},
    {"network.setup_wifi", "Set up Wi-Fi"},
    {"network.password", "Password (8-63)"},
    {"network.replace_wifi", "Replace any saved Wi-Fi network and password with these settings? The printer may disconnect."},
    {"network.save_wifi_fmt", "Save %s"},
    {"network.wifi_reload", "Wi-Fi saved. Reload failed. Restart when idle."},
    {"network.import_wifi", "Load WiFi Settings from USB"},
    {"network.disconnect_wifi", "Forget Wi-Fi"},
    {"network.forget_note", "Turn off Wi-Fi and remove this saved network and password? Wi-Fi setup will be required to reconnect."},
    {"network.import_eth", "Load Ethernet Settings from USB"},
    {"network.reset_eth", "Reset Ethernet to DHCP"},
    {"network.wifi_power", "WiFi"},
    {"network.wifi_turning_on", "Turning WiFi on..."},
    {"network.wifi_turning_off", "Turning WiFi off..."},
    {"network.wifi_enabled", "WiFi on"},
    {"network.wifi_disabled", "WiFi off"},
    {"network.wifi_no_config", "Load WiFi settings first"},
    {"network.wifi_toggle_failed", "WiFi change failed"},
    {"network.importing", "Importing WiFi config from USB..."},
    {"network.importing_eth", "Importing Ethernet config from USB..."},
    {"network.import_running", "Import already in progress"},
    {"network.import_start_failed", "Failed to start import"},
    {"network.no_usb", "No USB drive found"},
    {"network.no_wifi_txt", "wifi.txt not found on USB"},
    {"network.no_eth_txt", "eth.txt not found on USB"},
    {"network.wifi_disconnected", "Saved Wi-Fi network removed"},
    {"network.forget_reload", "Network removed. Wi-Fi may still be on until a restart."},
    {"network.forget_failed", "Could not confirm removal. Check Wi-Fi settings when idle."},
    {"network.wifi_no_ssid", "No SSID in wifi.txt"},
    {"network.wifi_parse_error", "Parse error in wifi.txt"},
    {"network.wifi_configured_fmt", "WiFi configured: %s"},
    {"network.wifi_save_failed", "Failed to save WiFi config"},
    {"network.wifi_restarting", "WiFi saved. Network restart failed."},
    {"network.wifi_ntp_restart_failed", "WiFi saved but time sync did not restart. Reboot when idle or fix NTP over SSH."},
    {"network.wifi_setup_failed", "WiFi setup failed"},
    {"network.wifi_not_configured", "WiFi not configured"},
    {"network.wifi_off_fmt", "WiFi off (%s)"},
    {"network.wifi_connected_fmt", "Connected to %s (%s)"},
    {"network.wifi_connecting_fmt", "Connecting to %s..."},
    {"network.wifi_configured", "WiFi configured"},
    {"network.eth_reset", "Ethernet reset to DHCP"},
    {"network.eth_parse_error", "Parse error in eth.txt"},
    {"network.eth_static_fmt", "Ethernet static: %s"},
    {"network.eth_dhcp_set", "Ethernet set to DHCP"},
    {"network.eth_save_failed", "Failed to save Ethernet config"},
    {"network.eth_restarting", "Ethernet saved. Network restart failed."},
    {"network.eth_ntp_restart_failed", "Ethernet saved but time sync did not restart. Reboot when idle or fix NTP over SSH."},
    {"network.eth_setup_failed", "Ethernet setup failed"},
    {"network.eth_status_static_fmt", "%s (static)"},
    {"network.eth_status_dhcp_fmt", "%s (DHCP)"},
    {"network.not_connected", "not connected"},
    {"diagnostics.message", "Save versions, status, the last fault and recent events to USB. No file names, network details or passwords."},
    {"diagnostics.web_only", "Download this summary in Web settings. Saving to USB comes later."},
    {"diagnostics.export_logs", "Save summary to USB"},
    {"diagnostics.export_started", "Saving summary..."},
    {"diagnostics.export_saved", "Saved deneb-diagnostics.json"},
    {"diagnostics.export_exists", "File exists. Move it before retrying."},
    {"diagnostics.export_failed", "Save failed. Check USB for a partial file."},
    {"diagnostics.air_manager_fmt", "Air Manager: %s"},
    {"diagnostics.build_volume_fmt", "Build volume: %.0f C"},
    {"diagnostics.build_volume_unknown", "Build volume: -- C"},
    {"diagnostics.fan_fmt", "Air Manager fan: %s"},
    {"diagnostics.present", "present"},
    {"diagnostics.not_present", "not present"},
    {"diagnostics.unknown", "unknown"},
    {"diagnostics.on", "on"},
    {"diagnostics.off", "off"},
    {"diagnostics.usb_required", "Insert a writable USB drive first"},
    {"level.message", "Clean the nozzle and get the calibration card. Keep your hands clear while the printer moves."},
    {"level.plate", "Return to Home to confirm the build plate is clear."},
    {"level.busy", "Printer busy or status unavailable"},
    {"level.moving", "Moving to leveling point..."},
    {"level.adjust_back", "Turn the back wheel until the card drags slightly under the nozzle. Then take out the card and keep your hands clear."},
    {"level.adjust_right", "Turn the front right wheel until the card drags slightly under the nozzle. Then take out the card and keep your hands clear."},
    {"level.adjust_left", "Turn the front left wheel until the card drags slightly under the nozzle. Then take out the card and keep your hands clear."},
    {"level.check_back", "Check the back again and turn the wheel if needed. Then take out the card and keep your hands clear."},
    {"level.done", "Build plate leveling complete."},
    {"level.cancelled", "Build plate leveling cancelled."},
    {"level.cancelling", "Cancelling after current move..."},
    {"level.cancel_unconfirmed", "Cancel could not be confirmed. Tap Cancel to retry."},
    {"level.failed", "Build plate leveling move failed."},
    {"level.step1", "Level Step 1"},
    {"level.step2", "Level Step 2"},
    {"level.step3", "Level Step 3"},
    {"level.step4", "Level Step 4"},
    {"level.finish", "Finish Leveling"},
    {"frame_lighting.on", "Frame Light On"},
    {"frame_lighting.off", "Frame Light Off"},
    {"frame_lighting.brightness_fmt", "Brightness: %d%%"},
    {"frame_lighting.status_fmt", "Saved: %s at %d%%"},
    {"frame_lighting.setting_fmt", "Setting: %s at %d%%"},
    {"frame_lighting.unknown", "Light unknown. Choose On or Off."},
    {"frame_lighting.save_unknown", "Save unconfirmed. Choose On or Off."},
    {"factory_reset.warning", "Factory reset erases local printer settings and reboots."},
    {"factory_reset.started", "Factory reset started"},
    {"factory_reset.tap_again", "Tap again to erase settings"},
    {"digital_factory.title", "Digital Factory"},
    {"digital_factory.receiving", "Receiving print"},
    {"digital_factory.receive_failed", "Transfer failed"},
    {"digital_factory.check_jobs", "Unconfirmed. Check Jobs"},
    {"digital_factory.cluster", "Cluster"},
    {"digital_factory.service", "Service"},
    {"digital_factory.request_running", "Digital Factory request already running"},
    {"digital_factory.requesting_pin", "Requesting pairing PIN..."},
    {"digital_factory.confirm_disconnect", "End cloud pairing?"},
    {"digital_factory.disconnect_requested", "Disconnect requested"},
    {"digital_factory.pair_show_pin", "Connect"},
    {"digital_factory.retry", "Retry connection"},
    {"digital_factory.enter_pin", "Enter in Digital Factory"},
    {"digital_factory.unconfirmed", "Request unconfirmed"},
    {"digital_factory.disconnect", "Disconnect"},
    {"digital_factory.status_connected", "Connected"},
    {"digital_factory.status_disconnected", "Disconnected"},
    {"digital_factory.status_reconnecting", "Reconnecting"},
    {"digital_factory.status_pin_fmt", "PIN: %s"},
    {"digital_factory.status_cloud_signin_required", "Cloud sign-in required"},
    {"digital_factory.status_disconnect_failed", "Disconnect failed"},
    {"usb.busy", "Close Print from USB, then try again."},
    {"usb.read_failed", "USB read failed. Check the drive and try again."},
    {"admin.format", "Reformat microSD"},
    {"admin.format_note", "Reformatting erases the whole card, including print files, logs and your own files."},
    {"format.scope", "Erase the whole microSD card? Print files, print history, material catalog, logs and all your other files on it are lost."},
    {"format.confirm", "Erase and format"},
    {"format.after", "No print or upload can start until formatting ends."},
    {"format.checking", "Checking the card..."},
    {"format.disabled", "Formatting is not available in this build."},
    {"format.unavailable", "Cannot format. Check the card. Let any print, upload or Stop finish. Reopen this page."},
    {"format.expired", "Confirmation expired. Open this page again."},
    {"format.running", "Formatting. Do not switch off or remove the card."},
    {"format.done", "Card formatted and ready."},
    {"format.failed", "Formatting failed. Format again or use another card."},
    {"print.no_preview", "No preview"},
    {"update.signed", "Deneb image with a valid signature"},
    {"update.bad_signature", "Deneb image with an invalid signature"},
    {"install.open", "Install"},
    {"install.title", "Install from USB"},
    {"install.updating", "Updating"},
    {"install.choose", "Choose the file to install."},
    {"install.disabled", "Installation is disabled until recovery is proven."},
    {"install.preparing", "Copying the file into memory and checking the copy..."},
    {"install.update_fmt", "Deneb %s replaces this version. Settings, passwords and SD card files are kept. Controller firmware %s stays."},
    {"install.reinstall_fmt", "Reinstall Deneb %s? Settings, passwords and SD card files are kept. Controller firmware %s stays."},
    {"install.downgrade_fmt", "Downgrade Deneb %s to %s? Older firmware may lack security fixes. Erases settings and passwords. SD card files stay."},
    {"install.stock_warning", "UltiMaker firmware. Installing it removes Deneb and erases all Deneb settings and passwords."},
    {"install.confirm", "Install"},
    {"install.confirm_reinstall", "Reinstall"},
    {"install.confirm_downgrade", "Erase & revert"},
    {"install.confirm_stock", "Install UltiMaker"},
    {"install.copy_failed", "The file could not be copied from USB. Nothing was installed."},
    {"install.no_space", "Not enough free memory to copy the file. Nothing was installed."},
    {"install.not_newer", "Refused: this Deneb version is not newer than the installed one."},
    {"install.no_version", "Refused: this build has no release version to compare."},
    {"install.controller", "Refused: the image carries other controller firmware, which this printer cannot program yet."},
    {"install.stock_archive", "This is the UltiMaker download. Put the omega2.bin it contains on the USB drive instead."},
    {"install.unknown", "Refused: the file was not recognized."},
    {"install.check_error", "The copy could not be checked. Nothing was installed."},
    {"install.busy", "Not available during a print, an upload or a pending Stop."},
    {"install.installing", "Installing. Do not switch the printer off. It restarts by itself when the installation is done."},
    {"install.failed", "The installation failed. Restart the printer before trying again."},
    {"install.not_started", "The installation did not start. Nothing was changed."},
    {"network.web_cert_label", "Web UI certificate SHA-256"},
    {"network.web_cert_absent", "Not created yet"},
    {"network.web_cert_invalid", "Cannot read the certificate"},
    {"plate.title", "Check build plate"},
    {"plate.cool", "Wait for the nozzle and plate to cool. Keep clear of hot parts."},
    {"plate.inspect", "Remove any print. Confirm only when the plate is clear."},
    {"plate.retry", "Removal not confirmed. Check the plate and try again."},
    {"plate.removed", "Print removed"},
    {"notice.title", "Notice"},
    {"notice.dismiss", "Dismiss"},
    {"notice.interrupted_title", "Print interrupted"},
    {"notice.interrupted_progress_fmt", "Last saved progress: %s"},
    {"notice.interrupted_body", "The printer restarted or lost power during this print. It will not resume. Check the plate and nozzle first."},
    {"notice.heat_off_title", "Heaters turned off"},
    {"notice.heat_off_body", "The heaters were on for 30 minutes without use. Set the temperature again if you still need the heat."},
    {"notice.heat_off_paused", "The nozzle was on for 30 minutes without use. The print is still paused."},
    {"notice.updated_title", "Firmware updated"},
    {"notice.updated_fmt", "Deneb %s is running.\nPrevious version: %s"},
    {"preview.setup_intro", "RAM preview. Try the menus and language. Settings last until reboot. Printing, motion and heating are disabled."},
    {"preview.setup_trust", "SSH and Web are off. Start the read-only Web dashboard only on a trusted network. Anyone on it can see live status."},
    /* image/check-image-policy.sh tells the two RAM builds apart by their Home
     * notice, so each carries only its own. The other stays a catalog key. */
#if !defined(DENEB_STATUS_ONLY) || defined(DENEB_RAM_PREVIEW)
    {"preview.home", "RAM preview - no control"},
#endif
#ifndef DENEB_RAM_PREVIEW
    {"preview.status_only", "Deneb RAM test - status only"},
#endif
    {"preview.run_checks", "Run checks"},
    {"status.offline", "Offline"},
    {"preview.last_temps", "Last reported temperatures"},
    {"preview.admin_ssh", "RAM preview. No changes to network settings."},
    {"preview.admin_web", "HTTPS status only. Anyone on this network can view it while enabled."},
    {"preview.ssh_off", "SSH disabled"},
    {"preview.ssh_check", "Check SSH status"},
    {"admin.web_ui", "Web UI"},
    {"preview.maintenance_off", "Updates and factory reset are disabled on this test image."},
    {"check.memory", "Memory data unavailable"},
    {"check.backlight_missing", "Backlight unavailable"},
    {"check.backlight", "Check backlight"},
    {"check.reset_missing", "Reset input unavailable"},
    {"check.touch_input", "Check touch input"},
    {"check.touch_read", "Touch read failed"},
    {"check.touch_wait", "Wait for the next target"},
    {"check.stopped", "CHECKS STOPPED"},
    {"check.passed", "CHECKS PASSED"},
    {"check.missed", "TOUCH MISSED"},
    {"check.retry", "Return to status before retrying"},
    {"check.touch_score_fmt", "Touch   %s / %s   within 15 px"},
    {"check.reset_times_fmt", "Reset   %s ms   /   %s ms"},
    {"check.summary_fmt", "Link OK    |    %s MiB available"},
    {"check.reset_read", "Reset read failed"},
    {"check.reset_again", "Reset pressed again"},
    {"check.touch_stage_fmt", "TOUCH     %s / %s"},
    {"check.tap_dot", "Tap the gold dot"},
    {"check.lift", "Lift fully before the next tap"},
    {"check.controller", "CONTROLLER"},
    {"check.reports", "Checking live reports"},
    {"check.leave_reset", "Leave reset released"},
    {"check.reset_stage_fmt", "RESET     %s / %s"},
    {"check.release", "Release reset"},
    {"check.tap_reset", "Tap reset briefly"},
    {"check.hold_reset", "Hold reset until prompted"},
    {"check.gap", "Sampling gap - try again"},
    {"check.held_fmt", "Held   %s.%s s"},
    {"check.tap_fmt", "Tap   %s ms"},
    {"check.button", "Use the physical button"},
    {"check.hold_time", "Hold for at least 6.5 seconds"},
    {"check.idle", "Keep the printer idle"},
    {"check.back", "Back to status"},
    {"check.timer", "Timer unavailable"},
    {"check.timeout", "Check timed out"},
    {"check.controller_status", "Check controller status"},
    {"check.no_status", "Status unavailable"},
    {"check.not_idle", "Printer is not idle"},
    {"check.temperatures", "Check temperatures"},
    {"check.link", "Controller link interrupted"},
    {"check.one_finger", "Use one finger"},
    {"check.touch_lost", "Touch reports lost"},
    {"check.touch_unexpected", "Unexpected touch"},
    {"check.touch_report", "Check touch report"},
};

enum { EN_DEFAULT_COUNT = sizeof(en_defaults) / sizeof(en_defaults[0]) };

/* Keep room for JSON-only keys as the embedded catalog grows. */
enum { LOCALE_SLOTS = EN_DEFAULT_COUNT + 16 > MAX_ENTRIES ? EN_DEFAULT_COUNT + 16 : MAX_ENTRIES };

typedef struct {
    int extra_count;
    uint16_t value_offsets[LOCALE_SLOTS]; /* 0 means no override, others are one-based. */
    uint16_t extra_keys[LOCALE_SLOTS - EN_DEFAULT_COUNT];
    char strings[];
} locale_catalog_t;

_Static_assert(MAX_FILE_SIZE <= UINT16_MAX, "value_offsets index the whole file");

static locale_catalog_t *catalog;
static bool initialized;
static char current_lang[MAX_LANG_LEN] = "en";

static int find_default(const char *key)
{
    for (int i = 0; i < EN_DEFAULT_COUNT; i++) {
        if (strcmp(en_defaults[i].key, key) == 0)
            return i;
    }
    return -1;
}

static int find_extra(const locale_catalog_t *loaded, const char *key)
{
    for (int i = 0; i < loaded->extra_count; i++) {
        if (strcmp(loaded->strings + loaded->extra_keys[i], key) == 0)
            return i;
    }
    return -1;
}

static int hex_value(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static int append_utf8(char *out, size_t *out_len, size_t max_len, unsigned int cp)
{
    if (cp <= 0x7f) {
        if (*out_len + 1 >= max_len)
            return 0;
        out[(*out_len)++] = (char)cp;
    } else if (cp <= 0x7ff) {
        if (*out_len + 2 >= max_len)
            return 0;
        out[(*out_len)++] = (char)(0xc0 | (cp >> 6));
        out[(*out_len)++] = (char)(0x80 | (cp & 0x3f));
    } else {
        if (*out_len + 3 >= max_len)
            return 0;
        out[(*out_len)++] = (char)(0xe0 | (cp >> 12));
        out[(*out_len)++] = (char)(0x80 | ((cp >> 6) & 0x3f));
        out[(*out_len)++] = (char)(0x80 | (cp & 0x3f));
    }

    return 1;
}

static int decode_json_string(const char *start, const char *end,
                              char *out, size_t max_len)
{
    size_t out_len = 0;
    const char *p = start;

    while (p < end) {
        if (*p != '\\') {
            if (out_len + 1 >= max_len)
                return 0;
            out[out_len++] = *p++;
            continue;
        }

        p++;
        if (p >= end)
            return 0;

        switch (*p) {
        case '"':
        case '\\':
        case '/':
            if (out_len + 1 >= max_len)
                return 0;
            out[out_len++] = *p++;
            break;
        case 'b':
            if (out_len + 1 >= max_len)
                return 0;
            out[out_len++] = '\b';
            p++;
            break;
        case 'f':
            if (out_len + 1 >= max_len)
                return 0;
            out[out_len++] = '\f';
            p++;
            break;
        case 'n':
            if (out_len + 1 >= max_len)
                return 0;
            out[out_len++] = '\n';
            p++;
            break;
        case 'r':
            if (out_len + 1 >= max_len)
                return 0;
            out[out_len++] = '\r';
            p++;
            break;
        case 't':
            if (out_len + 1 >= max_len)
                return 0;
            out[out_len++] = '\t';
            p++;
            break;
        case 'u': {
            unsigned int cp = 0;
            p++;
            if (end - p < 4)
                return 0;
            for (int i = 0; i < 4; i++) {
                int value = hex_value(p[i]);
                if (value < 0)
                    return 0;
                cp = (cp << 4) | (unsigned int)value;
            }
            p += 4;
            if (!append_utf8(out, &out_len, max_len, cp))
                return 0;
            break;
        }
        default:
            return 0;
        }
    }

    out[out_len] = '\0';
    return 1;
}

/**
 * Simple JSON string value parser.
 * Handles: "key": "value" pairs, with escaped quotes.
 * Does NOT handle nested objects, arrays, or non-string values.
 * This is intentional: locale files are flat key-value maps.
 */
static size_t parse_locale_json(locale_catalog_t *loaded)
{
    const char *p = loaded->strings;
    char *packed = loaded->strings;

    /* MAX_FILE_SIZE bounds the work. Slots are bounded where entries are stored. */
    while (*p) {
        /* Find next key */
        p = strchr(p, '"');
        if (!p) break;
        p++; /* skip opening quote */

        /* Read key */
        const char *key_start = p;
        while (*p && *p != '"') p++;
        if (!*p) break;
        size_t key_len = p - key_start;
        p++; /* skip closing quote */

        /* Find colon */
        while (*p && (*p == ' ' || *p == '\t' || *p == ':')) p++;
        if (*p != '"') continue; /* expect string value */
        p++; /* skip opening quote */

        /* Read value */
        const char *val_start = p;
        while (*p) {
            if (*p == '\\' && p[1]) {
                p += 2; /* skip escaped char */
                continue;
            }
            if (*p == '"') break;
            p++;
        }
        if (!*p) break;
        size_t val_len = p - val_start;
        p++; /* skip closing quote */

        char key[MAX_KEY_LEN];
        char value[MAX_VAL_LEN];
        if (key_len >= sizeof(key) ||
            !decode_json_string(val_start, val_start + val_len, value, sizeof(value)))
            continue;
        memcpy(key, key_start, key_len);
        key[key_len] = '\0';

        int slot = find_default(key);
        if (slot < 0) {
            int extra = find_extra(loaded, key);
            if (extra < 0) {
                if (loaded->extra_count == LOCALE_SLOTS - EN_DEFAULT_COUNT)
                    continue;
                extra = loaded->extra_count++;
                loaded->extra_keys[extra] = packed - loaded->strings;
                memcpy(packed, key, key_len + 1);
                packed += key_len + 1;
            }
            slot = EN_DEFAULT_COUNT + extra;
        } else if (strcmp(value, en_defaults[slot].val) == 0) {
            loaded->value_offsets[slot] = 0;
            continue;
        }

        /* Each packed pair is shorter than its JSON tokens already consumed. */
        loaded->value_offsets[slot] = packed - loaded->strings + 1;
        size_t value_size = strlen(value) + 1;
        memcpy(packed, value, value_size);
        packed += value_size;
    }

    return packed - loaded->strings;
}

static locale_catalog_t *load_catalog(const char *filename)
{
    int dir = open(LOCALE_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int fd = -1;
    if (dir >= 0) {
        fd = openat(dir, filename, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        close(dir);
    }
    FILE *f = fd >= 0 ? fdopen(fd, "r") : NULL;
    if (!f) {
        if (fd >= 0)
            close(fd);
        fprintf(stderr, "locale: %s/%s not found, using English defaults\n",
                LOCALE_DIR, filename);
        return NULL;
    }

    locale_catalog_t *loaded = NULL;
    if (fseek(f, 0, SEEK_END) == 0) {
        long size = ftell(f);
        if (size > 0 && size < MAX_FILE_SIZE && fseek(f, 0, SEEK_SET) == 0) {
            loaded = malloc(sizeof(*loaded) + size + 1);
            if (loaded && fread(loaded->strings, 1, size, f) != (size_t)size) {
                free(loaded);
                loaded = NULL;
            }
            if (loaded)
                loaded->strings[size] = '\0';
        }
    }
    fclose(f);
    if (!loaded)
        return NULL;

    memset(loaded, 0, offsetof(locale_catalog_t, strings));
    size_t packed = parse_locale_json(loaded);
    if (packed == 0) {
        free(loaded);
        return NULL;
    }
    locale_catalog_t *compact = realloc(loaded, sizeof(*loaded) + packed);
    return compact ? compact : loaded;
}

int locale_init(const char *lang)
{
    /* Keep the full path limit, including the directory and separator. */
    char filename[128 - sizeof(LOCALE_DIR)] = "";
    if (lang && *lang && strcmp(lang, "en") != 0 &&
        !strstr(lang, "..") && !strchr(lang, '/') && !strchr(lang, '\\')) {
        int length = snprintf(filename, sizeof(filename), "%s.json", lang);
        if (length < 0 || (size_t)length >= sizeof(filename))
            filename[0] = '\0';
    }

    if (lang != current_lang)
        snprintf(current_lang, sizeof(current_lang), "%s", lang ? lang : "en");

    free(catalog);
    catalog = filename[0] ? load_catalog(filename) : NULL;
    initialized = true;
    fprintf(stderr, "locale: loaded %d entries for '%s'\n",
            EN_DEFAULT_COUNT + (catalog ? catalog->extra_count : 0), current_lang);
    return 0;
}

const char *locale_get(const char *key)
{
    if (!initialized)
        return key;

    int slot = find_default(key);
    if (catalog) {
        if (slot < 0) {
            int extra = find_extra(catalog, key);
            if (extra < 0)
                return key;
            slot = EN_DEFAULT_COUNT + extra;
        }
        uint16_t offset = catalog->value_offsets[slot];
        if (offset)
            return catalog->strings + offset - 1;
    }
    return slot >= 0 ? en_defaults[slot].val : key;
}

const char *locale_english(const char *key)
{
    int slot = find_default(key);
    return slot >= 0 ? en_defaults[slot].val : key;
}

static void locale_append_text(char *out, size_t out_size, size_t *used,
                               const char *text)
{
    const char *value = text ? text : "";

    while (*value && *used + 1 < out_size)
        out[(*used)++] = *value++;
}

static int locale_format_string_values(char *out, size_t out_size,
                                       const char *key,
                                       const char *const *values,
                                       size_t value_count)
{
    const char *format;
    size_t used = 0;
    size_t value_index = 0;
    bool placeholder_mismatch = false;

    if (!out || out_size == 0 || !key || (!values && value_count != 0))
        return -1;

    out[0] = '\0';
    format = locale_get(key);
    while (*format && used + 1 < out_size) {
        if (format[0] == '%' && format[1] == 's') {
            if (value_index < value_count)
                locale_append_text(out, out_size, &used,
                                   values[value_index++]);
            else {
                locale_append_text(out, out_size, &used, "%s");
                placeholder_mismatch = true;
            }
            format += 2;
            continue;
        }
        out[used++] = *format++;
    }
    out[used] = '\0';

    return !placeholder_mismatch && value_index == value_count ? 0 : -1;
}

int locale_format_s(char *out, size_t out_size, const char *key,
                    const char *value)
{
    const char *values[] = {value};

    return locale_format_string_values(out, out_size, key, values, 1);
}

int locale_format_ss(char *out, size_t out_size, const char *key,
                     const char *first, const char *second)
{
    const char *values[] = {first, second};

    return locale_format_string_values(out, out_size, key, values, 2);
}

void locale_format_duration(char *out, size_t out_size, int seconds)
{
    if (seconds <= 0)
        snprintf(out, out_size, "--:--");
    else
        snprintf(out, out_size, "%d:%02d:%02d", seconds / 3600, (seconds % 3600) / 60,
                 seconds % 60);
}

int locale_set(const char *lang)
{
    return locale_init(lang);
}

const char *locale_current(void)
{
    return current_lang;
}

void locale_deinit(void)
{
    free(catalog);
    catalog = NULL;
    initialized = false;
}
