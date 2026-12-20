/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_API_ADMIN_H
#define DENEB_API_ADMIN_H
#include "api_http.h"
#include "api_print_job.h"
/* Runs on one transient worker. The event loop has already authorized
 * the action and consumed any required one-use invitation. */
void api_admin_execute(http_response_t *resp);
void api_admin_ack_file_refusal(const http_request_t *req, http_response_t *resp);
void api_jog_prepare(const http_request_t *req, http_response_t *resp);
void api_jog_submit(const http_request_t *req, http_response_t *resp);
void api_admin_get(const http_request_t *req, http_response_t *resp);
void api_admin_profile_get(const http_request_t *req, http_response_t *resp);
void api_upload_reserve_post(const http_request_t *req, http_response_t *resp);
void api_admin_storage_get(const http_request_t *req, http_response_t *resp);
void api_admin_files(const http_request_t *req, http_response_t *resp);
void api_admin_inspect(const http_request_t *req, http_response_t *resp);
#ifdef DENEB_WEB_USB
void api_admin_usb(const http_request_t *req, http_response_t *resp);
#endif
void api_admin_reprint(const http_request_t *req, http_response_t *resp);
void api_admin_conflict(const http_request_t *req, http_response_t *resp);
bool api_admin_prepare_reprint(const char *selection, api_print_upload_t *upload,
                               http_response_t *resp);
#ifdef DENEB_RELEASE_CHECK
void api_admin_release_post(const http_request_t *req, http_response_t *resp);
#endif
void api_admin_ssh_put(const http_request_t *req, http_response_t *resp);
#ifndef DENEB_RAM_PREVIEW
void api_admin_touch_sound_put(const http_request_t *req, http_response_t *resp);
#endif
void api_admin_password_put(const http_request_t *req, http_response_t *resp);
#ifndef DENEB_RAM_PREVIEW
void api_admin_job_policy_put(const http_request_t *req, http_response_t *resp);
#endif
void api_admin_wifi_put(const http_request_t *req, http_response_t *resp);
void api_admin_activity_get(const http_request_t *req, http_response_t *resp);
void api_admin_diagnostics_get(const http_request_t *req, http_response_t *resp);
/* Reformat the microSD card: POST "prepare" returns a single-use
 * confirmation, PUT with exactly that confirmation formats. HTTPS only. */
void api_admin_format_post(const http_request_t *req, http_response_t *resp);
void api_admin_format_put(const http_request_t *req, http_response_t *resp);
#ifdef DENEB_WEB_RESTART
void api_admin_restart(const http_request_t *req, http_response_t *resp);
void api_admin_forget_restart(void);
#endif
/* Drops what an action prepared on the event loop when its worker never
 * starts, such as the lock a confirmed reformat holds. */
void api_admin_abandon(http_response_t *resp);
#endif
