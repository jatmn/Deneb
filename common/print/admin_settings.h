/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_ADMIN_SETTINGS_H
#define DENEB_ADMIN_SETTINGS_H
#include <stdbool.h>
#include <string.h>

/* Installed image only. Queries return 1 on, 0 off, -1 unavailable. */
int deneb_ssh_running(void);
bool deneb_ssh_set(bool enabled);
bool deneb_ssh_password_valid(const char *password);
bool deneb_ssh_password_set(const char *password);
int deneb_web_pages_enabled(void);
bool deneb_web_pages_set(bool enabled);
/* A clock that was never set reads 1970. The Web certificate takes its dates
 * from the clock, so deneb-web-certificate makes none before this time
 * (2025-01-01 UTC) and the Web service does not start. Keep both in step. */
#define DENEB_CLOCK_FLOOR 1735689600
bool deneb_clock_is_set(void);
#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
/* Missing preference means silent. Only a result of 1 enables feedback.
 * If a save is unconfirmed, reread before displaying the current state. */
int deneb_touch_sound_enabled(void);
bool deneb_touch_sound_set(bool enabled);
/* A separate opt-in. Playback requires both preferences to be on. */
#define DENEB_STARTUP_SOUND 1
int deneb_startup_sound_enabled(void);
bool deneb_startup_sound_set(bool enabled);
/* For new job checks only. 0 warns (including an absent record), 1 rejects
 * jobs with warnings, -1 means unavailable. Reread after saving. */
int deneb_reject_job_warnings(void);
bool deneb_set_reject_job_warnings(bool enabled);
/* Web saves. Under the same lock as the write, refuse unless the
 * touchscreen shows the Web pages. 0 saved, 1 refused, -1 not confirmed. */
int deneb_web_touch_sound_set(bool enabled);
int deneb_web_set_reject_job_warnings(bool enabled);
#endif
bool deneb_wifi_valid(const char *ssid, const char *password);
/* The one rule for the saved Wi-Fi switch: on only when both "disabled"
 * options of the client profile are saved as 0. NULL is a missing option. */
static inline bool deneb_wifi_switch_on(const char *radio_disabled, const char *station_disabled)
{
    return radio_disabled && station_disabled &&
           !strcmp(radio_disabled, "0") && !strcmp(station_disabled, "0");
}
/* The saved Wi-Fi switch, as the touchscreen shows it: 1 on, 0 off or no
 * saved network, -1 unavailable. It says nothing about the connection. Reads
 * the settings in this process, so the API can call it for each request. */
int deneb_wifi_enabled(void);
/* 0 saved and reload requested, 1 saved but reload failed, -1 not confirmed,
 * -2 committed but file protection unconfirmed, reload withheld. */
int deneb_wifi_client(const char *ssid, const char *password, bool sae);
/* Local confirmation names the saved station. Same return values as above. */
int deneb_wifi_forget(const char *expected_ssid);

/* Factory reset only. The caller already holds the exclusive maintenance
 * lock. Switching SSH off takes only the admin lock. */
bool deneb_reset_ssh_off(void);
/* Caller has confirmed the restart and holds exclusive maintenance. */
bool deneb_reset_restart(void);

#endif
