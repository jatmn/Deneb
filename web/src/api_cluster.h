/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Cura local cluster API compatibility handlers.
 */

#ifndef API_CLUSTER_H
#define API_CLUSTER_H

#include "api_http.h"
#include "printer_status_response.h"

#define CLUSTER_MATERIALS_PATH "/cluster-api/v1/materials"

/* API loop only. The strings are borrowed until the next cache refresh. */
deneb_printer_profile_t api_cluster_printer_profile(void);

int api_cluster_material_session(const http_request_t *req);
void api_cluster_materials_get(const http_request_t *req, http_response_t *resp);
void api_cluster_printers_get(const http_request_t *req, http_response_t *resp);
void api_cluster_print_jobs_get(const http_request_t *req, http_response_t *resp);
void api_cluster_print_jobs_post(const http_request_t *req, http_response_t *resp);
void api_cluster_print_job_action_put(const http_request_t *req, http_response_t *resp);
void api_cluster_print_job_move_post(const http_request_t *req, http_response_t *resp);
void api_cluster_print_job_put(const http_request_t *req, http_response_t *resp);
void api_cluster_print_job_delete(const http_request_t *req, http_response_t *resp);
void api_cluster_print_job_preview_get(const http_request_t *req, http_response_t *resp);

#endif /* API_CLUSTER_H */
