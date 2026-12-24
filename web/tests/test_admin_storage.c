/* SPDX-License-Identifier: MPL-2.0 */
/* The HTTPS fixture measures its working directory. Exercise the image
 * worker here with a simulated card and the real upload reserve. */
#include "../src/api_admin.c"
#include "diagnostics_log_extract.h"
#include <assert.h>
#include <stdlib.h>
#include <sys/statvfs.h>

static int lease_result, acquisitions, readings;
static deneb_sd_state_t card = DENEB_SD_READY;
static const char *reason;
static int volume = -1;
static unsigned free_blocks;
static bool stat_error;

int api_auth_is_setup_complete(void) { return 1; }

int deneb_sd_acquire_action(deneb_sd_lease_t *lease, bool enroll)
{
    assert(!enroll);
    ++acquisitions;
    if (lease_result) return lease_result;
    assert(volume < 0);
    volume = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(volume >= 0);
    lease->volume = volume;
    lease->lock = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(lease->lock >= 0 && !flock(lease->lock, LOCK_SH | LOCK_NB));
    return 0;
}
/* The material catalog only. */
int deneb_sd_acquire_ready(deneb_sd_lease_t *lease) { return deneb_sd_acquire_action(lease, false); }

/* Asked only for a refused lease or a failed reading, after its release. */
deneb_sd_state_t deneb_sd_report(void)
{
    assert(acquisitions == 1 && volume < 0);
    return card;
}

void deneb_sd_release(deneb_sd_lease_t *lease)
{
    assert(lease->volume == volume);
    if (volume >= 0) assert(!close(volume));
    if (lease->lock >= 0) assert(!close(lease->lock));
    volume = lease->volume = -1;
}

static bool approved = true;
deneb_sd_state_t deneb_sd_inspect(deneb_sd_info_t *out, bool deep)
{
    assert(!out && !deep);
    return DENEB_SD_READY;
}
int deneb_sd_pin_approval(void) { return open("receipt", O_RDONLY | O_CLOEXEC); }
bool deneb_sd_approval_current(int pin) { return pin >= 0 && approved; }
bool deneb_sd_lease_current(const deneb_sd_lease_t *lease) { return lease->volume == volume; }

static const char *path = DENEB_PRINT_JOB_SPOOL_NAME "/part.gcode";
static enum { NORMAL, READ_ERROR, LOST_APPROVAL, SPOOL_REPLACED, FILE_CHANGED } during_read;
int __real_deneb_print_job_file_metadata_fd(int fd, deneb_print_job_file_metadata_t *meta);
int __wrap_deneb_print_job_file_metadata_fd(int fd, deneb_print_job_file_metadata_t *meta)
{
    assert((fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDONLY);
    if (during_read == READ_ERROR) return -1;
    int rc = __real_deneb_print_job_file_metadata_fd(fd, meta);
    if (during_read == LOST_APPROVAL) approved = false;
    if (during_read == SPOOL_REPLACED) {
        assert(!rename(DENEB_PRINT_JOB_SPOOL_NAME, "old-spool"));
        assert(!mkdir(DENEB_PRINT_JOB_SPOOL_NAME, 0700));
    }
    if (during_read == FILE_CHANGED) {
        int writer = open(path, O_WRONLY | O_APPEND);
        assert(writer >= 0 && write(writer, "\n", 1) == 1 && !close(writer));
    }
    return rc;
}

static void inspect(const char *selection, int expected)
{
    http_request_t req = { .method = "POST", .image_https = 1, .content_type = "text/plain" };
    req.body_len = snprintf(req.body, sizeof(req.body), "%s", selection);
    http_response_t resp;
    api_http_response_init(&resp);
    acquisitions = 0;
    api_admin_inspect(&req, &resp);
    assert(resp.admin_action == ADMIN_INSPECT && !acquisitions);
    stored_files(&resp);
    assert(acquisitions == 1 && volume < 0 && resp.status_code == expected);
    assert(resp.body && !!strstr(resp.body, "nozzle_mm") == (expected == 200));
    free(resp.body);
}

static void select_file(http_response_t *resp)
{
    resp->admin_action = ADMIN_FILES;
    strcpy(resp->file_request, "0");
    stored_files(resp);
    assert(resp->status_code == 200);
    const char *id = strstr(resp->body, "\"id\":\"");
    assert(id);
    snprintf(resp->file_request, sizeof(resp->file_request), "%.64s\npart.gcode", id + 6);
}

static void check_files(void)
{
    char root[] = "files-XXXXXX";
    assert(mkdtemp(root) && !chdir(root));
    assert(!mkdir(DENEB_PRINT_JOB_SPOOL_NAME, 0700));
    assert(!close(open("receipt", O_CREAT | O_WRONLY, 0600)));
    int file = open(path, O_CREAT | O_WRONLY, 0600);
    assert(file >= 0 && write(file, ";test", 5) == 5 && !close(file));
    http_response_t resp;
    api_http_response_init(&resp);
    select_file(&resp);
    during_read = FILE_CHANGED;
    inspect(resp.file_request, 409);
    during_read = NORMAL;
    select_file(&resp);
    api_print_upload_t saved = { .volume_fd = open(".", O_RDONLY | O_DIRECTORY), .spool_fd = -1 };
    assert(saved.volume_fd >= 0);
    assert(api_admin_prepare_reprint(resp.file_request, &saved, &resp));
    assert(api_upload_spool_reprint_current(&saved));
    /* The public path still reaches the same file through this alias,
     * but the spool is no longer the directory we locked by that name. */
    assert(!rename(DENEB_PRINT_JOB_SPOOL_NAME, "moved"));
    assert(!symlink("moved", DENEB_PRINT_JOB_SPOOL_NAME));
    assert(!api_upload_spool_reprint_current(&saved));
    assert(!unlink(DENEB_PRINT_JOB_SPOOL_NAME));
    assert(!rename("moved", DENEB_PRINT_JOB_SPOOL_NAME));
    strcpy(saved.storage.dest_path, DENEB_PRINT_JOB_SPOOL_DIR "/other.gcode");
    assert(!api_upload_spool_reprint_current(&saved));
    strcpy(saved.storage.dest_path, DENEB_PRINT_JOB_SPOOL_DIR "/part.gcode");
    strcpy(saved.storage.filename, "./part.gcode");
    assert(!api_upload_spool_reprint_current(&saved));
    strcpy(saved.storage.filename, "part.gcode");
    assert(api_upload_spool_reprint_current(&saved));
    int writer = open(DENEB_PRINT_JOB_SPOOL_NAME, O_RDONLY | O_DIRECTORY);
    assert(writer >= 0 && flock(writer, LOCK_EX | LOCK_NB));
    inspect(resp.file_request, 503);
    api_print_job_release_upload(&saved);
    assert(!flock(writer, LOCK_EX | LOCK_NB) && !close(writer));
    during_read = READ_ERROR;
    inspect(resp.file_request, 503);
    during_read = LOST_APPROVAL;
    inspect(resp.file_request, 409);
    approved = true;
    during_read = SPOOL_REPLACED;
    inspect(resp.file_request, 409);
    assert(!rmdir(DENEB_PRINT_JOB_SPOOL_NAME));
    assert(!rename("old-spool", DENEB_PRINT_JOB_SPOOL_NAME));
    during_read = NORMAL;
    assert(!access(path, F_OK));
    resp.admin_action = ADMIN_REMOVE;
    int job = open(".", O_DIRECTORY | O_RDONLY);
    assert(job >= 0 && !flock(job, LOCK_SH));
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (attempt == 1) {
            assert(!close(job));
            approved = false;
        } else if (attempt == 2) {
            approved = true;
            assert(!rename("receipt", "old"));
            assert(!close(open("receipt", O_CREAT | O_WRONLY, 0600)));
        }
        resp.status_code = 200;
        /* Shared print leases permit inspection. Neither revoked approval
         * nor another card's new receipt can authorize the old listing. */
        inspect(resp.file_request, attempt == 0 ? 200 : 409);
        resp.queue_lock = open(".", O_DIRECTORY | O_RDONLY);
        assert(resp.queue_lock >= 0);
        stored_files(&resp);
        assert(resp.status_code == 409 && !access(path, F_OK) && volume < 0);
        if (attempt > 0) {
            assert(!api_admin_prepare_reprint(resp.file_request, &saved, &resp));
            api_print_job_release_upload(&saved);
        }
    }
    assert(!close(saved.volume_fd));
    lease_result = DENEB_SD_LEASE_ABSENT;
    inspect(resp.file_request, 503);
    lease_result = 0;
    free(resp.body);
    assert(!unlink(path) && !rmdir(DENEB_PRINT_JOB_SPOOL_NAME));
    assert(!unlink("receipt") && !unlink("old") && !chdir("..") && !rmdir(root));
}

#define LEFTOVER DENEB_PRINT_JOB_SPOOL_NAME "/.upload-abc123"
int __wrap_fstatvfs(int fd, struct statvfs *fs)
{
    assert(volume >= 0 && fd == volume);
    ++readings;
    if (stat_error) return -1;
    /* An interrupted upload uses the last free blocks. */
    unsigned available = access(LEFTOVER "/job", F_OK) ? free_blocks : 0;
    *fs = (struct statvfs){ .f_frsize = 4096, .f_bavail = available };
    return 0;
}

static void check_storage(unsigned blocks, const char *expected)
{
    http_request_t req = { .method = "GET", .image_https = 1 };
    http_response_t resp;
    api_http_response_init(&resp);
    free_blocks = blocks;
    acquisitions = readings = 0;
    api_admin_storage_get(&req, &resp);
    assert(resp.admin_action == ADMIN_STORAGE && !acquisitions);
    read_storage(&resp);
    assert(acquisitions == 1 && readings == !lease_result);
    assert(volume < 0);
    assert(resp.body);
    if (expected)
        assert(resp.status_code == 200 && !strcmp(resp.body, expected));
    else
        assert(resp.status_code == 503 && !strstr(resp.body, "free_bytes"));
    char named[64];
    snprintf(named, sizeof(named), "\"outcome\":\"rejected\",\"reason\":\"%s\"}", reason ? reason : "");
    assert(!strstr(resp.body, "reason") == !reason && (!reason || strstr(resp.body, named)));
    free(resp.body);
}

static printer_state_t live;
const printer_state_t *backend_zmq_get_state(void) { return &live; }

/* The request loop only takes the status. The card and its log can take a
 * second, so they wait for the worker. */
static void check_diagnostics(void)
{
    http_request_t req = { .method = "GET", .image_https = 1 };
    http_response_t resp;
    api_http_response_init(&resp);
    char root[] = "logs-XXXXXX";
    assert(mkdtemp(root) && !chdir(root) && !mkdir(DENEB_SD_LOG_DIR, 0700));
    FILE *log = fopen(DENEB_SD_LOG_DIR "/" DENEB_SD_LOG_NAME, "w");
    assert(log && fputs(DENEB_SD_LOG_HEADER "ts=\"t1\" event=log_open component=deneb-printsvc\n", log) >= 0);
    assert(!fclose(log));
    live = (printer_state_t){ .connected = true, .flow_sent = 41 };
    acquisitions = 0;
    resp.admin_action = ADMIN_BUSY;
    api_admin_diagnostics_get(&req, &resp);
    assert(resp.status_code == 503 && resp.admin_action == ADMIN_BUSY);
    free(resp.body);
    api_http_response_init(&resp);
    api_admin_diagnostics_get(&req, &resp);
    assert(resp.admin_action == ADMIN_DIAGNOSTICS && !resp.body && !acquisitions);
    live.flow_sent = 42;
    read_diagnostics(&resp);
    assert(resp.status_code == 200 && acquisitions == 1 && volume < 0);
    assert(strstr(resp.body, "\"sent\":41,") && strstr(resp.body, "\"log\":[\n\"t1 log_open\"\n]}\n"));
    free(resp.body);
    assert(!unlink(DENEB_SD_LOG_DIR "/" DENEB_SD_LOG_NAME) && !rmdir(DENEB_SD_LOG_DIR));
    assert(!chdir("..") && !rmdir(root));
}

int main(void)
{
    check_files();
    check_diagnostics();
    /* 256 blocks are reserved for metadata. */
    check_storage(255, "{\"free_bytes\":0}");
    check_storage(256, "{\"free_bytes\":0}");
    check_storage(258, "{\"free_bytes\":8192}");
    /* The browser refuses a file above this reading and sends nothing, so
     * the reading itself must clear a leftover, but never a held upload. */
    char root[] = "space-XXXXXX";
    assert(mkdtemp(root) && !chdir(root));
    assert(!mkdir(DENEB_PRINT_JOB_SPOOL_NAME, 0755) && !mkdir(LEFTOVER, 0700));
    assert(!close(open(LEFTOVER "/job", O_CREAT | O_WRONLY, 0600)));
    int upload = open(DENEB_PRINT_JOB_SPOOL_NAME, O_RDONLY | O_DIRECTORY);
    assert(upload >= 0 && !flock(upload, LOCK_EX | LOCK_NB));
    check_storage(258, "{\"free_bytes\":0}");
    assert(!access(LEFTOVER "/job", F_OK) && !close(upload));
    check_storage(258, "{\"free_bytes\":8192}");
    assert(access(LEFTOVER, F_OK) && !rmdir(DENEB_PRINT_JOB_SPOOL_NAME));
    assert(!chdir("..") && !rmdir(root));
    stat_error = true;
    check_storage(258, NULL);
    stat_error = false;
    lease_result = DENEB_SD_LEASE_ABSENT;
    check_storage(258, NULL);
    lease_result = DENEB_SD_LEASE_UNAVAILABLE;
    check_storage(258, NULL);
    lease_result = DENEB_SD_LEASE_READ_ONLY;
    check_storage(258, NULL);
    /* A refused reading names the card's state for the browser, but not a
     * first card, which the upload itself still accepts. */
    static const struct { deneb_sd_state_t state; const char *reason; } cards[] = {
        {DENEB_SD_UNKNOWN, "unavailable"}, {DENEB_SD_MISSING, "missing"},
        {DENEB_SD_TOO_SMALL, "too_small"}, {DENEB_SD_CHANGED, "changed"},
        {DENEB_SD_READ_ONLY, "read_only"}, {DENEB_SD_NO_VOLUME, "no_volume"},
        {DENEB_SD_EMPTY, "unavailable"}, {DENEB_SD_PREPARING, "unavailable"},
        {DENEB_SD_FIRST_USE, NULL}, {DENEB_SD_READY, NULL},
    };
    for (size_t i = 0; i < sizeof(cards) / sizeof(cards[0]); ++i) {
        card = cards[i].state;
        reason = cards[i].reason;
        check_storage(258, NULL);
    }
    return 0;
}
