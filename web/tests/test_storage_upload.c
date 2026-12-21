/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#define main deneb_api_main
#include "../src/main.c"
#undef main
#include "api_deneb.h"
#include "background_action.h"
#include <assert.h>
#include <sys/statvfs.h>

static int storage_fd;
enum { BLOCK_BYTES = 4096, RESERVE_BLOCKS = 1024 * 1024 / BLOCK_BYTES };
static unsigned free_blocks;
static bool consume_space;
int __wrap_fstatvfs(int fd, struct statvfs *fs)
{
    if (fd != storage_fd) return -1;
    *fs = (struct statvfs) { .f_frsize = BLOCK_BYTES, .f_bavail = free_blocks };
    if (consume_space) free_blocks = RESERVE_BLOCKS - 1; /* Another writer dips into the reserve. */
    return 0;
}

#ifdef DENEB_IMAGE_ADMIN
static char key[UPLOAD_KEY_LEN + 1];
static int setup_complete;
int api_auth_is_setup_complete(void) { return setup_complete; }
void api_admin_execute(http_response_t *resp) { (void)resp; assert(0); }
void api_admin_abandon(http_response_t *resp) { (void)resp; assert(0); }
bool api_admin_prepare_reprint(const char *selection, api_print_upload_t *upload,
                               http_response_t *resp)
{
    (void)selection; (void)upload; (void)resp;
    assert(0);
    return false;
}
#endif

static deneb_sd_state_t storage = DENEB_SD_MISSING;
static unsigned enroll_attempts, ready_attempts;

int api_cluster_material_session(const http_request_t *req)
{
    return !strcmp(req->authorization, "Bearer fixture");
}

static int acquire(deneb_sd_lease_t *lease)
{
    if (storage != DENEB_SD_READY)
        return -1;
    lease->lock = deneb_background_action_share("lock");
    return lease->lock < 0 ? -1 : 0;
}

int deneb_sd_acquire(deneb_sd_lease_t *lease)
{
    ++enroll_attempts;
    return acquire(lease);
}

int deneb_sd_acquire_ready(deneb_sd_lease_t *lease)
{
    ++ready_attempts;
    return acquire(lease);
}

void deneb_sd_release(deneb_sd_lease_t *lease)
{
    if (lease->lock >= 0)
        assert(!close(lease->lock));
}

deneb_sd_state_t deneb_sd_inspect(deneb_sd_info_t *out, bool deep)
{
    assert(!out && !deep);
    return storage;
}

bool backend_zmq_poll(void) { return false; }
void __wrap_api_http_route(const http_request_t *req, http_response_t *resp)
{
    assert(!strcmp(req->path, "/api/v1/print_job"));
    assert(req->upload_size == req->content_length && req->upload_size > 0);
    resp->prepare_print_upload = 1;
}

upload_result_t __wrap_api_print_job_commit_upload(api_print_upload_t *upload, http_response_t *resp)
{
    (void)upload;
    (void)resp;
    assert(0);
}

void __real_api_print_job_release_upload(const api_print_upload_t *upload);
void __wrap_api_print_job_release_upload(const api_print_upload_t *upload)
{
    assert(deneb_background_action_running("lock"));
    __real_api_print_job_release_upload(upload);
}

static void expect_status(int fd, const char *status)
{
    char buf[1024] = {0};
    /* Collection already wrote the response. Read through the status
     * line without waiting for the connection to close. */
    size_t used = 0;
    while (!strstr(buf, "\r\n")) {
        ssize_t n = recv(fd, buf + used, sizeof(buf) - 1 - used, MSG_DONTWAIT);
        assert(n > 0);
        used += (size_t)n;
    }
    assert(!strncmp(buf, "HTTP/1.1 ", 9) && !strncmp(buf + 9, status, strlen(status)));
    assert(strstr(buf, "\r\n") == buf + 9 + strlen(status));
    assert(!close(fd));
    assert(!deneb_background_action_running("lock"));
}

static void start(int pair[2])
{
    const char request[] = "POST /api/v1/print_job HTTP/1.1\r\n"
        "Content-Type: multipart/form-data; boundary=fixture\r\n"
        "Content-Length: 32\r\n\r\npartial";
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    assert(wait_for_http(pair[0]));
    assert(write(pair[1], request, 7) == 7);
    handle_client(pair[0]);
    assert(find_http(pair[0]) && !find_upload(pair[0]));
    assert(write(pair[1], request + 7, sizeof(request) - 8) == sizeof(request) - 8);
    handle_client(pair[0]);
    assert(!find_http(pair[0]));
}

static void stage(int pair[2])
{
    const char body[] = "--fixture\r\nContent-Disposition: form-data; name=\"file\"; "
        "filename=\"job.gcode\"\r\n\r\n; fixture\n\r\n--fixture--\r\n";
    http_request_t req = { .method = "POST", .path = "/api/v1/print_job",
        .is_multipart = 1, .multipart_boundary = "fixture", .content_length = sizeof(body) - 1 };
#ifdef DENEB_IMAGE_ADMIN
    req.image_https = 1;
    memcpy(req.upload_key, key, sizeof(key));
#endif
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair) && !watch_fd(pair[0]));
    assert(!start_upload(pair[0], &req, body, sizeof(body) - 1));
    upload_t *upload = find_upload(pair[0]);
    assert(upload && upload->preparation_order);
    upload->request->storage.volume = storage_fd;
    start_print_preparation();
    assert(preparation.upload == upload && !pthread_join(preparation.thread, NULL));
    assert(preparation.prepared == !consume_space);
    assert(!access(preparation.files.staged_gcode, F_OK));
#ifdef DENEB_IMAGE_ADMIN
    /* A refused stage already saved its retryable result. Successful
     * preparation must hold the claim until the event loop collects it. */
    assert((preparation.receipt.fd >= 0) == preparation.prepared);
    if (preparation.prepared) {
        upload_receipt_t other;
        assert(upload_claim(storage_fd, key, &other) == 503);
    }
#endif
}

static void collect(void)
{
    assert(!collect_print_upload(false));
#ifdef DENEB_IMAGE_ADMIN
    if (preparation.upload) {
        /* A disconnect or card change after staging still needs the receipt worker. */
        assert(deneb_background_action_running("lock"));
        assert(!pthread_join(preparation.thread, NULL));
        assert(!collect_print_upload(false));
    }
#endif
    assert(!preparation.upload && !deneb_background_action_running("lock"));
}

#define JOB DENEB_PRINT_JOB_SPOOL_DIR "/job.gcode"
static int swap_during_rename;
static bool read_only_after_exchange;

static unsigned extracts;
deneb_ufp_model_result_t __wrap_deneb_print_job_file_extract_ufp_model_gcode(
    const char *path, const char *output, size_t bytes, const atomic_bool *cancelled)
{
    (void)path;
    (void)output;
    assert(!atomic_load(cancelled) && bytes == 4097);
    ++extracts;
    return DENEB_UFP_MODEL_EXTRACT_FAILED;
}

static void check_ufp_space(unsigned blocks, bool enough)
{
    /* Synthetic ZIP directory only. Its compressed body fits in one
     * block, but the declared model requires two. Never run unzip. */
    FILE *file = fopen("multipart", "wb");
    assert(file);
    fputs("--body\r\nContent-Disposition: form-data; name=\"file\"; filename=\"job.ufp\"\r\n\r\n", file);
    unsigned char hdr[46] = {'P','K',1,2, [24] = 1, [25] = 16, [28] = 14};
    unsigned char end[22] = {'P','K',5,6};
    assert(fwrite(hdr, 1, sizeof(hdr), file) == sizeof(hdr));
    fputs("3D/model.gcode", file);
    assert(fwrite(end, 1, sizeof(end), file) == sizeof(end));
    fputs("\r\n--body--\r\n", file);
    assert(!fclose(file));
    assert(!mkdir("card", 0700));
    storage_fd = open("card", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(storage_fd >= 0);
    api_print_upload_t upload = { .volume_fd = storage_fd, .spool_fd = -1 };
    free_blocks = blocks;
    extracts = 0;
    atomic_bool cancelled = false;
    http_response_t resp;
    api_http_response_init(&resp);
    assert(api_print_job_prepare_upload("body", "multipart", &upload, &resp, &cancelled) < 0);
    assert(extracts == (enough ? 1u : 0u));
    assert(resp.status_code == (enough ? 400 : 507));
    free(resp.body);
    api_upload_spool_release(&upload);
    assert(!close(storage_fd) && !unlink("multipart"));
    assert(!rmdir(DENEB_PRINT_JOB_SPOOL_DIR) && !rmdir("card"));
}

static void swap_volume(void)
{
    /* Simulate the mount disappearing. A new tree at the same path must
     * neither receive the job nor lose its own file during rollback. */
    assert(!rename("card", "detached"));
    assert(!mkdir("card", 0700));
    assert(!mkdir(DENEB_PRINT_JOB_SPOOL_DIR, 0700));
    int fd = open(JOB, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && write(fd, "safe", 4) == 4 && !close(fd));
}

int __real_renameat2(int from, const char *src, int to, const char *dest, unsigned flags);
int __wrap_renameat2(int from, const char *src, int to, const char *dest, unsigned flags)
{
    if (swap_during_rename && flags == RENAME_NOREPLACE)
        swap_volume();
    int result = __real_renameat2(from, src, to, dest, flags);
    if (!result && flags == RENAME_EXCHANGE && read_only_after_exchange)
        storage = DENEB_SD_READ_ONLY;
    return result;
}

int __real_renameat(int from, const char *src, int to, const char *dest);
int __wrap_renameat(int from, const char *src, int to, const char *dest)
{
    if (storage == DENEB_SD_READ_ONLY) {
        errno = EROFS;
        return -1;
    }
    return __real_renameat(from, src, to, dest);
}

static void check_spool(int swap, bool existing)
{
    assert(!mkdir("card", 0700));
    api_print_upload_t upload = {
        .volume_fd = open("card", O_RDONLY | O_DIRECTORY | O_CLOEXEC),
        .spool_fd = -1,
        .storage = { .filename = "job.gcode", .dest_path = JOB }
    };
    assert(upload.volume_fd >= 0 && !api_upload_spool_stage(&upload));
    api_print_upload_t other = { .volume_fd = upload.volume_fd, .spool_fd = -1 };
    assert(api_upload_spool_stage(&other) < 0);
    assert(!other.staged_directory[0]);
    api_upload_spool_release(&other);
    storage_fd = upload.volume_fd;
    /* The Web UI reads the stager's own room. 256 blocks are the 1 MiB reserve. */
    long long units;
    unsigned long unit;
    free_blocks = RESERVE_BLOCKS + 1;
    assert(api_upload_spool_space(&upload, 4096) == 1);
    assert(api_upload_spool_space(&upload, 4097) == 0);
    free_blocks = RESERVE_BLOCKS - 1;
    assert(api_upload_spool_space(&upload, 0) == 0);
    assert(!api_upload_room(storage_fd, &units, &unit) && units == -1 && unit == 4096);
    free_blocks = RESERVE_BLOCKS + 1;
    assert(!api_upload_room(storage_fd, &units, &unit) && units == 1);
    assert(api_upload_room(-1, &units, &unit) < 0);
    free_blocks = RESERVE_BLOCKS - 1;
    assert(api_upload_spool_space(&(api_print_upload_t){ .volume_fd = -1 }, 4) < 0);
    int fd = open(upload.staged_gcode, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && write(fd, "data", 4) == 4 && !close(fd));
    if (existing) {
        fd = open(JOB, O_WRONLY | O_CREAT | O_EXCL, 0600);
        assert(fd >= 0 && write(fd, "kept", 4) == 4 && !close(fd));
    }
    if (swap == 1)
        swap_volume();
    swap_during_rename = swap == 2;
    assert(api_upload_spool_publish(&upload) == (swap ? UPLOAD_PUBLISH_FAILED : UPLOAD_PUBLISHED));
    if (!swap) {
        assert(api_upload_spool_stage(&other) < 0);
        api_upload_spool_release(&other);
        if (existing)
            assert(!api_upload_spool_rollback(&upload));
    }
    assert(!strcmp(upload.storage.dest_path, JOB));
    api_upload_spool_release(&upload);
    assert(fcntl(upload.spool_fd, F_GETFD) == -1 && errno == EBADF);
    if (!swap) {
        assert(!api_upload_spool_stage(&other));
        api_upload_spool_release(&other);
    }
    assert(!close(upload.volume_fd));

    fd = open(JOB, O_RDONLY);
    char data[4];
    assert(fd >= 0 && read(fd, data, 4) == 4 && !close(fd));
    assert(!memcmp(data, swap ? "safe" : existing ? "kept" : "data", 4));
    assert(!unlink(JOB) && !rmdir(DENEB_PRINT_JOB_SPOOL_DIR) && !rmdir("card"));
    if (swap) {
        if (existing) {
            const char *old = "detached/" DENEB_PRINT_JOB_SPOOL_NAME "/job.gcode";
            fd = open(old, O_RDONLY);
            assert(fd >= 0 && read(fd, data, 4) == 4 && !close(fd));
            assert(!memcmp(data, "kept", 4) && !unlink(old));
        }
        assert(!rmdir("detached/" DENEB_PRINT_JOB_SPOOL_NAME));
        assert(!rmdir("detached"));
    }
}

/* Both rejection paths must preserve the old file for recovery. */
static void check_failed_restore(bool during_publish)
{
    assert(!mkdir("card", 0700));
    api_print_upload_t upload = {
        .volume_fd = open("card", O_RDONLY | O_DIRECTORY | O_CLOEXEC),
        .spool_fd = -1,
        .storage = { .filename = "job.gcode", .dest_path = JOB }
    };
    swap_during_rename = 0;
    assert(upload.volume_fd >= 0 && !api_upload_spool_stage(&upload));
    int fd = open(JOB, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && write(fd, "kept", 4) == 4 && !close(fd));
    fd = open(upload.staged_gcode, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && !close(fd));
    int stage = open(upload.staged_directory, O_RDONLY | O_DIRECTORY);
    int spool = dup(upload.spool_fd);
    assert(stage >= 0 && spool >= 0);
    if (during_publish) {
        read_only_after_exchange = true;
        assert(api_upload_spool_publish(&upload) == UPLOAD_ROLLBACK_FAILED);
        assert(storage == DENEB_SD_READ_ONLY);
        read_only_after_exchange = false;
    } else {
        assert(!api_upload_spool_publish(&upload));
        assert(!unlink(JOB) && !mkdir(JOB, 0700));
        assert(api_upload_spool_rollback(&upload) < 0);
    }
    api_upload_spool_release(&upload);
    char data[4];
    fd = openat(stage, "job", O_RDONLY);
    assert(fd >= 0 && read(fd, data, 4) == 4 && !close(fd) && !memcmp(data, "kept", 4));
    assert(!unlinkat(stage, "job", 0) && !close(stage));
    const char *dir = strrchr(upload.staged_directory, '/');
    assert(dir && !unlinkat(spool, dir + 1, AT_REMOVEDIR));
    assert(!close(spool) && !close(upload.volume_fd));
    storage = DENEB_SD_READY;
    assert(during_publish ? !unlink(JOB) : !rmdir(JOB));
    assert(!rmdir(DENEB_PRINT_JOB_SPOOL_DIR) && !rmdir("card"));
}

int main(void)
{
    char tmp[] = "./upload-XXXXXX";
    int pair[2];
    assert(mkdtemp(tmp) && !chdir(tmp));
#ifndef DENEB_IMAGE_ADMIN
    /* Even with storage ready, the status-only build cannot serve history. */
    http_response_t response = {0};
    storage = DENEB_SD_READY;
    api_deneb_print_jobs_get(&(http_request_t){0}, &response);
    assert(response.status_code == 403);
    free(response.body);
#endif
    storage = DENEB_SD_MISSING;
    const char *paths[] = {CLUSTER_MATERIALS_PATH, CLUSTER_MATERIALS_PATH "/",
                           CLUSTER_MATERIALS_PATH "/profile"};
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        http_request_t req = {.method = "POST", .is_multipart = 1, .content_length = 32};
        snprintf(req.path, sizeof(req.path), "%s", paths[i]);
        assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
        const deneb_sd_state_t unavailable[] = {DENEB_SD_MISSING, DENEB_SD_CHANGED, DENEB_SD_READ_ONLY};
        for (size_t j = 0; j < sizeof(unavailable) / sizeof(unavailable[0]); ++j) {
            storage = unavailable[j];
            unsigned before = ready_attempts;
            assert(start_upload(pair[0], &req, "partial", 7) == -2);
            assert(!enroll_attempts && ready_attempts == before + 1 && !find_upload(pair[0]));
        }
        storage = DENEB_SD_READY;
        unsigned before = ready_attempts;
        assert(!start_upload(pair[0], &req, "partial", 7));
        upload_t *upload = find_upload(pair[0]);
        assert(upload && upload->request->storage.lock >= 0 && deneb_background_action_running("lock"));
        assert(!enroll_attempts && ready_attempts == before + 1);
        release_upload(upload);
        assert(!deneb_background_action_running("lock"));
        strcpy(req.authorization, "Bearer invalid");
        assert(start_upload(pair[0], &req, "partial", 7) == -3);
        assert(ready_attempts == before + 1 && !find_upload(pair[0]));
        storage = DENEB_SD_MISSING;
        strcpy(req.authorization, "Bearer fixture");
        assert(start_upload(pair[0], &req, "partial", 7) == -2);
        assert(!close(pair[0]) && !close(pair[1]));
        assert(!enroll_attempts && ready_attempts == before + 2);
    }
#ifdef DENEB_IMAGE_ADMIN
    /* Refuse on headers, before a partial Web upload enrolls or leases a card. */
    storage = DENEB_SD_READY;
    start(pair);
    assert(!enroll_attempts && !find_upload(pair[0]));
    expect_status(pair[1], "403 Forbidden");
    assert(!unlink(DENEB_ACTIVITY_PATH));
    setup_complete = 1;
#endif
    storage = DENEB_SD_MISSING;
    start(pair);
    assert(!find_upload(pair[0]));
    expect_status(pair[1], "503 Service Unavailable");

    /* A browser cancel closes the connection mid-body. The partial body is
     * deleted and the card lease is released. */
    storage = DENEB_SD_READY;
    start(pair);
    char partial[sizeof(((upload_request_t *)0)->upload_path)];
    assert(find_upload(pair[0]) && deneb_background_action_running("lock"));
    snprintf(partial, sizeof(partial), "%s", find_upload(pair[0])->request->upload_path);
    struct stat body;
    assert(!stat(partial, &body) && S_ISREG(body.st_mode) && !body.st_nlink);
    close_client(pair[0]);
    assert(access(partial, F_OK) && errno == ENOENT);
    assert(!close(pair[1]) && !deneb_background_action_running("lock"));

    assert(!mkdir("card", 0700));
    storage_fd = open("card", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    assert(storage_fd >= 0 && epoll_fd >= 0);
#ifdef DENEB_IMAGE_ADMIN
    /* Reuse one browser reservation after the space refusal and disconnect. */
    assert(!upload_reserve(storage_fd, key));
#endif
    /* The file fits at preflight but the reserve is gone after copying.
     * The commit wrapper aborts if any attempt reaches the print service. */
    consume_space = true;
    free_blocks = RESERVE_BLOCKS + 1;
    stage(pair);
    snprintf(partial, sizeof(partial), "%s", preparation.upload->request->upload_path);
    collect();
    expect_status(pair[1], "507 Insufficient Storage");
    assert(access(partial, F_OK) && errno == ENOENT);
    assert(!rmdir(DENEB_PRINT_JOB_SPOOL_DIR));

    /* Disconnect once the worker has staged the file but before collection. */
    consume_space = false;
    free_blocks = RESERVE_BLOCKS + 1;
    stage(pair);
    snprintf(partial, sizeof(partial), "%s", preparation.upload->request->upload_path);
    close_client(pair[0]);
    assert(preparation.upload->client_fd == -1 && atomic_load(&preparation.cancelled));
    assert(deneb_background_action_running("lock") && !access(partial, F_OK));
    collect();
    assert(access(partial, F_OK) && errno == ENOENT);
    /* Closing the spool descriptor alone makes the /proc path disappear.
     * Removing the empty spool also proves the staged tree is gone. */
    assert(!rmdir(DENEB_PRINT_JOB_SPOOL_DIR));
    char reply;
    assert(read(pair[1], &reply, 1) == 0 && !close(pair[1]));

    stage(pair);
    assert(deneb_background_action_running("lock"));
    storage = DENEB_SD_CHANGED;
    collect();
    expect_status(pair[1], "503 Service Unavailable");
#ifdef DENEB_IMAGE_ADMIN
    assert(!unlinkat(storage_fd, ".deneb-web-receipts", 0));
#endif
    assert(!close(epoll_fd) && !close(storage_fd));
    assert(!rmdir(DENEB_PRINT_JOB_SPOOL_DIR) && !rmdir("card"));
    storage = DENEB_SD_READY;
    check_ufp_space(RESERVE_BLOCKS + 1, false);
    check_ufp_space(RESERVE_BLOCKS + 2, true);
    for (int swap = 0; swap < 3; swap++) {
        check_spool(swap, false);
        check_spool(swap, true);
    }
    check_failed_restore(false);
    check_failed_restore(true);
    assert(!unlink("lock") && !chdir("..") && !rmdir(tmp));
    return 0;
}
