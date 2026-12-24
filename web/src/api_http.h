/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * HTTP request/response handling and routing.
 */

#ifndef API_HTTP_H
#define API_HTTP_H

#include <stddef.h>
#include <stdint.h>
#ifdef DENEB_IMAGE_ADMIN
#include "upload_receipt.h"
#endif

#define HTTP_MAX_PATH    256
#define HTTP_MAX_HEADERS 16
#define HTTP_HEADER_VALUE_SIZE 256
#define HTTP_AUTHORIZATION_SIZE 512 /* a Digest answer for a paired client exceeds 255 */
#define HTTP_MAX_BODY    4096
#define HTTP_MAX_CONTENT_LENGTH (50 * 1024 * 1024)
#define HTTP_MULTIPART_BOUNDARY_SIZE 128

/* Parsed HTTP request */
typedef struct {
    char method[8];                    /* GET, POST, PUT, DELETE */
    char path[HTTP_MAX_PATH];          /* e.g. /api/v1/printer/status */
    char query[HTTP_MAX_PATH];         /* query string after ? */
    char authorization[HTTP_AUTHORIZATION_SIZE]; /* first Bearer/Digest Authorization header */
    char body[HTTP_MAX_BODY];
    size_t body_offset;
    int body_len;
    char content_type[64];
    int content_length;
#ifdef DENEB_IMAGE_ADMIN
    int image_https;
    char upload_key[UPLOAD_KEY_LEN + 1];
#endif
    /* For multipart file uploads */
    char upload_path[128];             /* temp file path if body was streamed */
    int upload_size;                   /* bytes written to upload_path */
    char multipart_boundary[HTTP_MULTIPART_BOUNDARY_SIZE]; /* parsed from Content-Type */
    int is_multipart;                  /* 1 if Content-Type is multipart/form-data */
} http_request_t;

/* HTTP response - built incrementally */
typedef struct {
    int status_code;
    char content_type[64];
    char *body;
    size_t body_len;
    size_t body_cap;
    int keep_alive;
    int prepare_print_upload;
    int catalog_read_only;
    unsigned retry_after;      /* Seconds, zero omits the header. */
#ifdef DENEB_IMAGE_ADMIN
    enum admin_action {
           ADMIN_NONE, ADMIN_BUSY, ADMIN_READ, ADMIN_RESERVE, ADMIN_STORAGE, ADMIN_RELEASE, ADMIN_SSH_ON, ADMIN_SSH_OFF,
           ADMIN_TOUCH_SOUND_ON, ADMIN_TOUCH_SOUND_OFF, ADMIN_PROFILE, ADMIN_DIAGNOSTICS,
           ADMIN_PASSWORD, ADMIN_PAIRED_PASSWORD, ADMIN_WPA2, ADMIN_WPA3,
           ADMIN_REJECT_WARNINGS, ADMIN_ALLOW_WARNINGS,
           ADMIN_FORMAT_OFFER, ADMIN_FORMAT, ADMIN_FILES, ADMIN_INSPECT, ADMIN_REMOVE, ADMIN_RESTART,
           ADMIN_USB_LIST, ADMIN_USB_SAVE, ADMIN_USB_UPDATES, ADMIN_USB_VERSIONS } admin_action;
    char file_request[65 + 128];
    int queue_lock, restart_lock, upload_active;
    char admin_password[64];
    char admin_ssid[33];
#endif
    /* Nonzero for an SSE response, including the initial event revision. */
    uint64_t sse_revision;
    /* For Digest auth challenge */
    char auth_challenge[256];
} http_response_t;

/* Route handler function type */
typedef void (*route_handler_t)(const http_request_t *req, http_response_t *resp);

/* Route entry */
typedef struct {
    const char *method;
    const char *pattern;       /* e.g. "/api/v1/printer/status" */
    route_handler_t handler;
    int requires_auth;         /* 1 = requires valid auth */
} api_route_t;

/* Initialize HTTP module. */
void api_http_init(void);

/* The receive buffer has a trailing NUL outside len. Multipart POSTs are
 * ready once the headers arrive so their bodies can stream to disk. */
enum { HTTP_PARSE_ERROR = -1, HTTP_PARSE_READY = 0, HTTP_PARSE_MORE = 1 };
int api_http_parse(http_request_t *req, const char *raw, size_t len);

#ifdef DENEB_IMAGE_ADMIN
/* Check Web printer writes before dispatch and before taking upload storage. */
int api_http_reject_unconfigured(const http_request_t *req, http_response_t *resp);
#endif

/* Route a parsed request to the appropriate handler. */
void api_http_route(const http_request_t *req, http_response_t *resp);

/* Serialize only the HTTP response headers. Returns bytes written or -1. */
int api_http_serialize_headers(const http_response_t *resp, char *buf, size_t cap);

/* Initialize a response with defaults. */
void api_http_response_init(http_response_t *resp);

/* Set response body (copies data). */
void api_http_set_body(http_response_t *resp, const char *data, size_t len);

/* Set response body from null-terminated string. */
void api_http_set_body_str(http_response_t *resp, const char *str);

/* Check if request requires auth and validate it. Returns 1 if authorized. */
int api_http_check_auth(const http_request_t *req);

/* For a request that failed the check. Returns 1 with a prepared response,
 * the same for every Digest answer, while a sign-in pause is running. */
int api_http_refuse_paused(const http_request_t *req, http_response_t *resp);

/* Borrow the first Authorization header with a supported scheme, if any. */
const char *api_http_authorization(const http_request_t *req);

#endif /* API_HTTP_H */
