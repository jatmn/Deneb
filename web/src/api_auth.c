/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Auth endpoint implementations.
 * Full RFC 2617 HTTP Digest auth for Cura + session tokens for web UI.
 */

#include "api_auth.h"
#include "md5.h"
#include "json_writer.h"
#include "print_string.h"
#include "record_file.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <fcntl.h>
#include <sys/random.h>
#include <unistd.h>
#include <crypt.h>

#ifndef DENEB_API_AUTH_CONFIG_PATH
#define DENEB_API_AUTH_CONFIG_PATH "/etc/deneb/web-auth.conf"
#endif
#define MAX_TOKENS        8
#define TOKEN_LEN         64
#define MAX_NONCES        16
#define NONCE_EXPIRY_SEC  300  /* 5 minutes */
#define DIGEST_REALM      "deneb"

/* Stored session token */
typedef struct {
    char token[TOKEN_LEN];
    time_t expires;
} session_token_t;

/* Stored nonce for Digest auth */
typedef struct {
    char nonce[64];
    time_t created;
    int nc;  /* last used nonce count */
} digest_nonce_t;

static int auth_disabled = 0;
static int setup_complete = 0;

/* SHA-256 crypt hash for web UI login */
static char password_hash[128] = "";

/* MD5 HA1 for Digest auth: MD5(username:realm:password) */
typedef struct {
    char ha1[33];
    char username[64];
    int guest; /* Given out while anyone could ask, so they end with Open Access */
} digest_credentials_t;
static digest_credentials_t cura = {.username = "operator"};

static session_token_t tokens[MAX_TOKENS];
static int token_count = 0;
static int session_reset_pending;

/* Web sign-in and Digest accept the same password and share one limit.
 * Only the API event loop signs in. */
enum { LOGIN_LIMIT = 5, LOGIN_WINDOW_MS = 60000, LOGIN_WAIT_MS = 15000 };
static uint64_t failed_at[LOGIN_LIMIT];
static unsigned failures;
static uint64_t retry_at;

static digest_nonce_t nonces[MAX_NONCES];
static int nonce_count = 0;

static int login_clock(uint64_t *ms)
{
    struct timespec now;
    if (clock_gettime(CLOCK_BOOTTIME, &now))
        return 0;
    *ms = (uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
    return 1;
}

static void count_failure(void)
{
    uint64_t ms;
    if (!login_clock(&ms))
        return;
    unsigned recent = 0;
    for (unsigned i = 0; i < failures; ++i)
        if (ms - failed_at[i] < LOGIN_WINDOW_MS)
            failed_at[recent++] = failed_at[i];
    failed_at[recent++] = ms;
    failures = recent;
    if (failures == LOGIN_LIMIT) {
        failures = 0;
        retry_at = ms + LOGIN_WAIT_MS;
    }
}

int api_auth_refuse_paused(http_response_t *resp)
{
    uint64_t ms;
    if (!login_clock(&ms)) {
        resp->status_code = 503;
        api_http_set_body_str(resp, "{\"message\":\"Sign-in unavailable\"}");
        return 1;
    }
    if (ms >= retry_at)
        return 0;
    resp->status_code = 429;
    resp->retry_after = (unsigned)((retry_at - ms + 999) / 1000);
    char body[96];
    snprintf(body, sizeof(body), "{\"message\":\"Too many failed sign-ins\",\"retry_after\":%u}",
             resp->retry_after);
    api_http_set_body_str(resp, body);
    return 1;
}

static int generate_random_hex(char *out, size_t len)
{
    unsigned char buf[64];
    if (len < 2 || len - 1 > sizeof(buf) || getrandom(buf, len - 1, 0) != (ssize_t)(len - 1))
        return 0;
    for (size_t i = 0; i < len - 1; i++)
        out[i] = "0123456789abcdef"[buf[i] & 0x0f];
    out[len - 1] = '\0';
    return 1;
}

static void load_config(void)
{
    FILE *f = fopen(DENEB_API_AUTH_CONFIG_PATH, "r");
    if (!f) { setup_complete = 0; return; }
    setup_complete = 0;
    cura.guest = -1;

    char line[256];
    while (fgets(line, sizeof(line), f)) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        if (strncmp(line, "setup_complete=", 15) == 0) {
            int parsed;
            if (deneb_parse_int(line + 15, &parsed) == 0)
                setup_complete = parsed;
        } else if (strncmp(line, "auth_disabled=", 14) == 0) {
            int parsed;
            if (deneb_parse_int(line + 14, &parsed) == 0)
                auth_disabled = parsed;
        } else if (strncmp(line, "password=", 9) == 0)
            snprintf(password_hash, sizeof(password_hash), "%s", line + 9);
        /* Ignore digest_ha1. Builds with a wrong MD5 table wrote it, so a
         * correct answer would count as a wrong password. */
        else if (strncmp(line, "digest_md5=", 11) == 0)
            snprintf(cura.ha1, sizeof(cura.ha1), "%s", line + 11);
        else if (strncmp(line, "digest_user=", 12) == 0)
            snprintf(cura.username, sizeof(cura.username), "%s", line + 12);
        else if (strncmp(line, "digest_guest=", 13) == 0)
            cura.guest = line[13] != '0';
    }
    fclose(f);
    if (cura.guest < 0) /* Earlier builds did not note it */
        cura.guest = auth_disabled && strcmp(cura.username, "operator");

    if (!setup_complete && (password_hash[0] != '\0' || auth_disabled)) {
        setup_complete = 1;
    }
}

static int save_config(int complete, int disabled, const char *hash, const digest_credentials_t *digest)
{
    char text[512];
    int n = snprintf(text, sizeof(text),
        "setup_complete=%d\nauth_disabled=%d\npassword=%s\ndigest_md5=%s\ndigest_user=%s\ndigest_guest=%d\n",
        complete, disabled, hash, digest->ha1, digest->username, digest->guest);
    if (n <= 0 || (size_t)n >= sizeof(text))
        return DENEB_RECORD_FILE_IO;
    char path[] = DENEB_API_AUTH_CONFIG_PATH;
    char *name = strrchr(path, '/');
    const char *parent = ".";
    if (name) {
        *name++ = '\0';
        parent = path[0] ? path : "/";
    } else {
        name = path;
    }
    int dir = open(parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (dir < 0)
        return DENEB_RECORD_FILE_IO;
    int result = deneb_record_file_write(dir, name, text, (size_t)n);
    close(dir);
    return result;
}

static int save_error(http_response_t *resp, int result)
{
    resp->status_code = 503;
    api_http_set_body_str(resp, result == DENEB_RECORD_FILE_UNCONFIRMED ?
        "{\"message\":\"Access changed. Save unconfirmed. Check access after restart.\",\"outcome\":\"unknown\"}" :
        "{\"message\":\"Access unchanged. Could not save settings.\",\"outcome\":\"rejected\"}");
    return 0;
}

static digest_nonce_t *create_nonce(void)
{
    /* Evict expired or oldest */
    time_t now = time(NULL);
    for (int i = 0; i < nonce_count; i++) {
        if (now - nonces[i].created > NONCE_EXPIRY_SEC) {
            memmove(&nonces[i], &nonces[i+1],
                    sizeof(digest_nonce_t) * (size_t)(nonce_count - i - 1));
            nonce_count--;
            i--;
        }
    }
    if (nonce_count >= MAX_NONCES) {
        memmove(&nonces[0], &nonces[1], sizeof(digest_nonce_t) * (MAX_NONCES - 1));
        nonce_count = MAX_NONCES - 1;
    }

    digest_nonce_t *n = &nonces[nonce_count];
    if (!generate_random_hex(n->nonce, sizeof(n->nonce)))
        return NULL;
    nonce_count++;
    n->created = now;
    n->nc = 0;
    return n;
}

static int validate_nonce(const char *nonce)
{
    time_t now = time(NULL);
    for (int i = 0; i < nonce_count; i++) {
        if (strcmp(nonces[i].nonce, nonce) == 0 &&
            now - nonces[i].created <= NONCE_EXPIRY_SEC) {
            return 1;
        }
    }
    return 0;
}

static void set_digest_credentials(digest_credentials_t *out, const char *username, const char *password)
{
    snprintf(out->username, sizeof(out->username), "%s", username);
    out->guest = 0;

    md5_ctx_t ctx;
    uint8_t digest[16];
    md5_init(&ctx);
    md5_update(&ctx, out->username, strlen(out->username));
    md5_update(&ctx, ":", 1);
    md5_update(&ctx, DIGEST_REALM, strlen(DIGEST_REALM));
    md5_update(&ctx, ":", 1);
    md5_update(&ctx, password, strlen(password));
    md5_final(&ctx, digest);
    for (int i = 0; i < 16; i++) {
        out->ha1[i*2]   = "0123456789abcdef"[digest[i] >> 4];
        out->ha1[i*2+1] = "0123456789abcdef"[digest[i] & 0x0f];
    }
    out->ha1[32] = '\0';
}

/* Extract a quoted field value from a string: field="value".
 * A value that does not fit is refused, never cut. */
static int extract_quoted(const char *haystack, const char *field, char *out, size_t out_sz)
{
    char search[64];
    snprintf(search, sizeof(search), "%s=\"", field);
    const char *p = strstr(haystack, search);
    if (!p) return -1;
    p += strlen(search);
    const char *end = strchr(p, '"');
    if (!end) return -1;
    size_t len = (size_t)(end - p);
    if (len >= out_sz) return -1;
    memcpy(out, p, len);
    out[len] = '\0';
    return 0;
}

/* Extract an unquoted field value: field=value */
static int extract_unquoted(const char *haystack, const char *field, char *out, size_t out_sz)
{
    char search[64];
    snprintf(search, sizeof(search), "%s=", field);
    const char *p = strstr(haystack, search);
    if (!p) return -1;
    p += strlen(search);
    const char *end = p;
    while (*end && *end != ',' && *end != ' ' && *end != '\r' && *end != '\n') end++;
    size_t len = (size_t)(end - p);
    if (len >= out_sz) return -1;
    memcpy(out, p, len);
    out[len] = '\0';
    return 0;
}

void api_auth_init(void)
{
    memset(tokens, 0, sizeof(tokens));
    memset(nonces, 0, sizeof(nonces));
    load_config();
}

/* POST /api/v1/auth/request — generate nonce for Digest auth */
void api_auth_request_post(const http_request_t *req, http_response_t *resp)
{
    if (!api_auth_is_disabled() && !api_http_check_auth(req)) {
        if (api_http_refuse_paused(req, resp))
            return;
        resp->status_code = 403;
        api_http_set_body_str(resp, "{\"message\":\"Pairing requires Open Access or an existing web session\"}");
        return;
    }

    char id[33];
    char key[33];
    if (!generate_random_hex(id, sizeof(id)) || !generate_random_hex(key, sizeof(key))) {
        save_error(resp, DENEB_RECORD_FILE_IO);
        return;
    }
    digest_credentials_t candidate;
    set_digest_credentials(&candidate, id, key);
    candidate.guest = api_auth_is_disabled();
    int result = save_config(setup_complete, auth_disabled, password_hash, &candidate);
    if (!result || result == DENEB_RECORD_FILE_UNCONFIRMED)
        cura = candidate;
    if (result) {
        save_error(resp, result);
        return;
    }

    char buf[256];
    json_writer_t w;
    json_init(&w, buf, sizeof(buf));
    json_obj_open(&w);
    json_str(&w, "id", id);
    json_str(&w, "key", key);
    json_obj_close(&w);
    json_len(&w);
    api_http_set_body_str(resp, buf);
}

/* GET /api/v1/auth/check/{id} — check auth status */
void api_auth_check_get(const http_request_t *req, http_response_t *resp)
{
    const char *id = req->path + strlen("/api/v1/auth/check/");
    if (!*id) {
        resp->status_code = 400;
        api_http_set_body_str(resp, "{\"message\":\"Missing id\"}");
        return;
    }

    /* If auth is disabled or setup not done, always authorized */
    if (auth_disabled || !setup_complete) {
        api_http_set_body_str(resp, "{\"message\":\"authorized\"}");
        return;
    }

    if (strcmp(id, cura.username) == 0 && cura.ha1[0] != '\0') {
        api_http_set_body_str(resp, "{\"message\":\"authorized\"}");
        return;
    }

    /* Check if there's a valid session token in the request */
    const char *auth = api_http_authorization(req);
    if (auth && strncasecmp(auth, "Bearer ", 7) == 0 &&
        api_auth_validate_token(auth + 7)) {
        api_http_set_body_str(resp, "{\"message\":\"authorized\"}");
        return;
    }

    api_http_set_body_str(resp, "{\"message\":\"unauthorized\"}");
}

/* GET /api/v1/auth/verify — test Digest credentials */
void api_auth_verify_get(const http_request_t *req, http_response_t *resp)
{
    /* If we got here, auth was validated by api_http_check_auth */
    (void)req;
    api_http_set_body_str(resp, "{\"message\":\"ok\"}");
}

int api_auth_validate_token(const char *token)
{
    if (auth_disabled || !setup_complete) return 1;
    time_t now = time(NULL);
    for (int i = 0; i < token_count; i++) {
        if (strcmp(tokens[i].token, token) == 0 && tokens[i].expires > now)
            return 1;
    }
    return 0;
}

/* A Digest uri is the request target: a path or an absolute URI, with or
 * without the query. No route with authentication reads the query. */
static int uri_names_path(const char *uri, const char *path)
{
    if (strncasecmp(uri, "http://", 7) == 0 || strncasecmp(uri, "https://", 8) == 0) {
        uri = strchr(strchr(uri, '/') + 2, '/');
        if (!uri) return 0;
    }
    size_t len = strcspn(uri, "?");
    return strlen(path) == len && memcmp(uri, path, len) == 0;
}

int api_auth_validate_digest(const char *digest_header, const char *method, const char *path)
{
    if (auth_disabled || !setup_complete) return 1;
    if (cura.ha1[0] == '\0') return 0;  /* no password set */

    /* Parse Digest header fields */
    char username[64], realm[64], nonce[64], uri[256], response[64];
    char qop[16], nc[16], cnonce[64];

    if (extract_quoted(digest_header, "username", username, sizeof(username)) < 0) return 0;
    if (extract_quoted(digest_header, "realm", realm, sizeof(realm)) < 0) return 0;
    if (extract_quoted(digest_header, "nonce", nonce, sizeof(nonce)) < 0) return 0;
    if (extract_quoted(digest_header, "uri", uri, sizeof(uri)) < 0) return 0;
    if (extract_quoted(digest_header, "response", response, sizeof(response)) < 0) return 0;
    if (strlen(response) != 32 || strspn(response, "0123456789abcdef") != 32) return 0;

    /* qop, nc and cnonce are optional, but only together */
    int has_qop = (extract_quoted(digest_header, "qop", qop, sizeof(qop)) == 0 ||
                   extract_unquoted(digest_header, "qop", qop, sizeof(qop)) == 0);
    int has_nc = (extract_unquoted(digest_header, "nc", nc, sizeof(nc)) == 0);
    int has_cnonce = (extract_quoted(digest_header, "cnonce", cnonce, sizeof(cnonce)) == 0);
    if (has_nc != has_qop || has_cnonce != has_qop) return 0;

    /* Validate username matches */
    if (strcmp(username, cura.username) != 0) return 0;

    /* Validate nonce is still valid */
    if (!validate_nonce(nonce)) return 0;

    if (!uri_names_path(uri, path)) return 0;

    /* From here on this is a password guess. Never check one during a pause. */
    uint64_t ms;
    if (!login_clock(&ms) || ms < retry_at) return 0;

    /* Compute HA2 = MD5(method:uri) */
    char ha2[33];
    md5_hex_concat(method, uri, ha2);

    /* Compute expected response */
    char expected[33];
    if (has_qop) {
        /* response = MD5(HA1:nonce:nc:cnonce:qop:HA2) */
        md5_ctx_t ctx;
        uint8_t digest[16];
        md5_init(&ctx);
        md5_update(&ctx, cura.ha1, 32);
        md5_update(&ctx, ":", 1);
        md5_update(&ctx, nonce, strlen(nonce));
        md5_update(&ctx, ":", 1);
        md5_update(&ctx, nc, strlen(nc));
        md5_update(&ctx, ":", 1);
        md5_update(&ctx, cnonce, strlen(cnonce));
        md5_update(&ctx, ":", 1);
        md5_update(&ctx, qop, strlen(qop));
        md5_update(&ctx, ":", 1);
        md5_update(&ctx, ha2, 32);
        md5_final(&ctx, digest);
        for (int i = 0; i < 16; i++) {
            expected[i*2]   = "0123456789abcdef"[digest[i] >> 4];
            expected[i*2+1] = "0123456789abcdef"[digest[i] & 0x0f];
        }
        expected[32] = '\0';
    } else {
        /* Simple: response = MD5(HA1:nonce:HA2) */
        md5_ctx_t ctx;
        uint8_t digest[16];
        md5_init(&ctx);
        md5_update(&ctx, cura.ha1, 32);
        md5_update(&ctx, ":", 1);
        md5_update(&ctx, nonce, strlen(nonce));
        md5_update(&ctx, ":", 1);
        md5_update(&ctx, ha2, 32);
        md5_final(&ctx, digest);
        for (int i = 0; i < 16; i++) {
            expected[i*2]   = "0123456789abcdef"[digest[i] >> 4];
            expected[i*2+1] = "0123456789abcdef"[digest[i] & 0x0f];
        }
        expected[32] = '\0';
    }

    /* Constant-time comparison */
    volatile unsigned char diff = 0;
    for (int i = 0; i < 32; i++)
        diff |= (unsigned char)(expected[i] ^ response[i]);
    if (diff) {
        count_failure();
        return 0;
    }
    /* Keep earlier failures. A client that sends Digest with every request
     * would otherwise clear them for someone else who is guessing. */
    return 1;
}

int api_auth_is_disabled(void)
{
    return auth_disabled || !setup_complete;
}

int api_auth_is_setup_complete(void)
{
    return setup_complete;
}

/* Generate a nonce value for WWW-Authenticate header */
const char *api_auth_get_realm(void) { return DIGEST_REALM; }
const char *api_auth_get_nonce(void)
{
    digest_nonce_t *n = create_nonce();
    return n ? n->nonce : "00000000000000000000000000000000";
}

int api_auth_add_session_token(const char *token, int expiry_days)
{
    if (token_count >= MAX_TOKENS) {
        memmove(&tokens[0], &tokens[1],
                sizeof(session_token_t) * (MAX_TOKENS - 1));
        token_count = MAX_TOKENS - 1;
    }
    session_token_t *t = &tokens[token_count++];
    snprintf(t->token, TOKEN_LEN, "%s", token);
    t->expires = time(NULL) + (time_t)expiry_days * 86400;
    return 0;
}

int api_auth_apply_setup(int disabled, const char *password, http_response_t *resp)
{
    char hash[sizeof(password_hash)];
    digest_credentials_t digest = cura;
    if (password) {
        char salt[19] = "$5$";
        if (!generate_random_hex(salt + 3, sizeof(salt) - 3))
            return save_error(resp, DENEB_RECORD_FILE_IO);
        const char *hashed = crypt(password, salt);
        if (!hashed || strncmp(hashed, "$5$", 3) || strlen(hashed) >= sizeof(hash))
            return save_error(resp, DENEB_RECORD_FILE_IO);
        strcpy(hash, hashed);
        set_digest_credentials(&digest, "operator", password);
    } else if (!disabled && digest.guest) {
        /* The next Web sign-in saves new ones for the password. */
        digest = (digest_credentials_t){.username = "operator"};
    }
    int result = save_config(1, disabled, password ? hash : password_hash, &digest);
    if (result && result != DENEB_RECORD_FILE_UNCONFIRMED)
        return save_error(resp, result);
    /* After rename, follow the visible record even if the directory sync failed. */
    if (password || disabled != api_auth_is_disabled()) {
        failures = 0;
        retry_at = 0;
        memset(tokens, 0, sizeof(tokens));
        token_count = 0;
        nonce_count = 0;
        session_reset_pending = 1;
    }
    if (password)
        strcpy(password_hash, hash);
    cura = digest;
    auth_disabled = disabled;
    setup_complete = 1;
    return result ? save_error(resp, result) : 1;
}

int api_auth_take_session_reset(void)
{
    int pending = session_reset_pending;
    session_reset_pending = 0;
    return pending;
}

static int password_matches(const char *password)
{
    if (password_hash[0] == '\0') return 0;
    const char *hashed = crypt(password, password_hash);
    if (!hashed) return 0;
    size_t len = strlen(password_hash);
    if (strlen(hashed) != len) return 0;
    volatile unsigned char diff = 0;
    for (size_t i = 0; i < len; i++)
        diff |= (unsigned char)(hashed[i] ^ password_hash[i]);
    return diff == 0 ? 1 : 0;
}

int api_auth_check_password(const char *password, http_response_t *resp)
{
    /* Skip the password hash during a pause. Retries never extend it. */
    if (api_auth_refuse_paused(resp))
        return 0;
    if (password_matches(password)) {
        failures = 0;
        /* Replace an ignored digest_ha1. If it cannot be saved, the next
         * sign-in tries again. */
        if (!cura.ha1[0]) {
            digest_credentials_t candidate;
            set_digest_credentials(&candidate, "operator", password);
            int result = save_config(setup_complete, auth_disabled, password_hash, &candidate);
            if (!result || result == DENEB_RECORD_FILE_UNCONFIRMED)
                cura = candidate;
        }
        return 1;
    }
    if (password_hash[0])
        count_failure();
    if (!api_auth_refuse_paused(resp)) {
        resp->status_code = 401;
        api_http_set_body_str(resp, "{\"message\":\"Invalid password\"}");
    }
    return 0;
}

int api_auth_has_password(void)
{
    return password_hash[0] != '\0';
}
