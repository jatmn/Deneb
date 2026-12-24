/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#define main deneb_api_main
#include "../src/main.c"
#undef main
#include "api_deneb.h"
#include "background_action.h"
#include <assert.h>
#include <dirent.h>
#include <linux/magic.h>
#include <sys/statvfs.h>
#include <sys/vfs.h>
#include <sys/wait.h>

static int storage_fd;
enum { BLOCK_BYTES = 4096, RESERVE_BLOCKS = 1024 * 1024 / BLOCK_BYTES };
static unsigned free_blocks;
static bool consume_space;

static bool fat_card;
int __real_fstatfs(int fd, struct statfs *fs);
int __wrap_fstatfs(int fd, struct statfs *fs)
{
    int result = __real_fstatfs(fd, fs);
    if (fat_card) fs->f_type = MSDOS_SUPER_MAGIC;
    return result;
}

/* Hidden names in the spool, or only the staged files below them. */
static unsigned hidden_uploads(bool files)
{
    unsigned count = 0;
    DIR *dir = opendir(DENEB_PRINT_JOB_SPOOL_DIR);
    for (struct dirent *e; dir && (e = readdir(dir));) {
        char path[512];
        snprintf(path, sizeof(path), DENEB_PRINT_JOB_SPOOL_DIR "/%s/job", e->d_name);
        if (e->d_name[0] == '.' && strcmp(e->d_name, ".") && strcmp(e->d_name, "..") &&
            (!files || !access(path, F_OK)))
            ++count;
    }
    if (dir) closedir(dir);
    return count;
}

static bool leftovers_fill_card;
int __wrap_fstatvfs(int fd, struct statvfs *fs)
{
    if (fd != storage_fd) return -1;
    if (leftovers_fill_card)
        free_blocks = RESERVE_BLOCKS + !hidden_uploads(true);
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
static bool confirmed_enroll;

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

/* The only first lease for a job: its start must not wait for the card. */
int deneb_sd_acquire_unread(deneb_sd_lease_t *lease, bool enroll)
{
    ++*(enroll ? &enroll_attempts : &ready_attempts);
    return acquire(lease);
}

bool deneb_sd_confirm_action(const deneb_sd_lease_t *lease, bool enroll)
{
    assert(lease->lock >= 0);
    confirmed_enroll = enroll;
    return storage == DENEB_SD_READY;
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
    assert(confirmed_enroll && preparation.prepared == !consume_space);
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

/* Where a separate API process dies while it saves a job. Registration
 * leaves the spool alone, so PUBLISHED covers everything up to release. */
static enum crash {
    NO_CRASH, BEFORE_FOLDER, EMPTY_FOLDER, PARTIAL_FILE, BEFORE_SYNC, STAGED,
    PUBLISHED, ROLLED_BACK, CRASHES
} crash;

static void crash_at(enum crash step)
{
    if (crash == step) _exit(0);
}

char *__real_mkdtemp(char *name);
char *__wrap_mkdtemp(char *name)
{
    crash_at(BEFORE_FOLDER);
    char *made = __real_mkdtemp(name);
    crash_at(EMPTY_FOLDER);
    return made;
}

ssize_t __real_write(int fd, const void *data, size_t bytes);
ssize_t __wrap_write(int fd, const void *data, size_t bytes)
{
    ssize_t n = __real_write(fd, data, crash == PARTIAL_FILE ? bytes / 2 : bytes);
    crash_at(PARTIAL_FILE);
    return n;
}

int __real_fsync(int fd);
int __wrap_fsync(int fd)
{
    crash_at(BEFORE_SYNC);
    return __real_fsync(fd);
}

int __real_renameat2(int from, const char *src, int to, const char *dest, unsigned flags);
int __wrap_renameat2(int from, const char *src, int to, const char *dest, unsigned flags)
{
    if (swap_during_rename && flags == RENAME_NOREPLACE)
        swap_volume();
    int result = __real_renameat2(from, src, to, dest, flags);
    if (!result) crash_at(PUBLISHED);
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

static void put(const char *path, const char *text)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text) && !close(fd));
}

static void expect_file(const char *path, const char *text)
{
    char data[64] = {0};
    int fd = open(path, O_RDONLY | O_NOFOLLOW);
    if (!text) {
        assert(fd < 0 && errno == ENOENT);
        return;
    }
    assert(fd >= 0 && read(fd, data, sizeof(data) - 1) == (ssize_t)strlen(text) && !close(fd));
    assert(!strcmp(data, text));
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
    put(upload.staged_gcode, "new");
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
    /* A card that refuses every rename leaves the staging name. */
    const char *name = during_publish ? "job" : "previous";
    fd = openat(stage, name, O_RDONLY);
    assert(fd >= 0 && read(fd, data, 4) == 4 && !close(fd) && !memcmp(data, "kept", 4));
    assert(!close(spool));
    storage = DENEB_SD_READY;
    /* The next upload leaves the copy kept on purpose. Without that name it
     * clears the leftover, and the job's name has the complete new file. */
    api_print_upload_t next = { .volume_fd = upload.volume_fd, .spool_fd = -1 };
    assert(!api_upload_spool_stage(&next));
    api_upload_spool_release(&next);
    assert(faccessat(stage, name, F_OK, 0) == (during_publish ? -1 : 0));
    assert(hidden_uploads(false) == !during_publish);
    if (during_publish) {
        expect_file(JOB, "new");
    } else {
        char kept[128];
        snprintf(kept, sizeof(kept), DENEB_PRINT_JOB_SPOOL_DIR "%s",
                 strrchr(upload.staged_directory, '/'));
        assert(!unlinkat(stage, name, 0) && !rmdir(kept));
    }
    assert(!close(stage) && !close(upload.volume_fd));
    assert(during_publish ? !unlink(JOB) : !rmdir(JOB));
    assert(!rmdir(DENEB_PRINT_JOB_SPOOL_DIR) && !rmdir("card"));
}

/* The worker's own path from a received body to a staged, synced file. */
static int receive(api_print_upload_t *upload, const char *name, const char *gcode)
{
    char body[256];
    snprintf(body, sizeof(body), "--body\r\nContent-Disposition: form-data; name=\"file\"; "
             "filename=\"%s\"\r\n\r\n%s\r\n--body--\r\n", name, gcode);
    /* stdio stays clear of the wrapped write. */
    FILE *file = fopen("multipart", "wb");
    assert(file && fputs(body, file) >= 0 && !fclose(file));
    *upload = (api_print_upload_t){ .volume_fd = storage_fd, .spool_fd = -1 };
    atomic_bool cancelled = false;
    http_response_t resp;
    api_http_response_init(&resp);
    int rc = api_print_job_prepare_upload("body", "multipart", upload, &resp, &cancelled);
    int status = rc ? resp.status_code : 0;
    free(resp.body);
    assert(!unlink("multipart"));
    return status;
}

static void open_card(void)
{
    assert(!mkdir("card", 0700) && !mkdir(DENEB_PRINT_JOB_SPOOL_DIR, 0755));
    storage_fd = open("card", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(storage_fd >= 0);
}

#define OLD_JOB "; old\n"
#define NEW_JOB "; replacement\n"
#define NEXT DENEB_PRINT_JOB_SPOOL_DIR "/next.gcode"

static void next_upload(void)
{
    api_print_upload_t upload;
    /* The card has room only once no leftover file is on it. */
    leftovers_fill_card = true;
    assert(!receive(&upload, "next.gcode", "; next\n"));
    leftovers_fill_card = false;
    assert(api_upload_spool_publish(&upload) == UPLOAD_PUBLISHED);
    api_upload_spool_release(&upload);
    expect_file(NEXT, "; next\n");
    assert(!unlink(NEXT));
}

/* An API process dies at each step. The job keeps its old or its new
 * content, complete, and the next upload finds the leftover space free. */
static void check_interrupted(enum crash step, bool existing)
{
    open_card();
    free_blocks = RESERVE_BLOCKS + 1;
    if (existing) put(JOB, OLD_JOB);
    pid_t api = fork();
    assert(api >= 0);
    if (!api) {
        api_print_upload_t upload;
        crash = step;
        if (receive(&upload, "job.gcode", NEW_JOB)) _exit(1);
        crash_at(STAGED);
        if (api_upload_spool_publish(&upload) || api_upload_spool_rollback(&upload)) _exit(1);
        crash_at(ROLLED_BACK);
        _exit(1);
    }
    int status;
    assert(waitpid(api, &status, 0) == api && WIFEXITED(status) && !WEXITSTATUS(status));
    if (step < STAGED) assert(!unlink("multipart"));
    const char *saved = step == PUBLISHED ? NEW_JOB : existing ? OLD_JOB : NULL;
    assert(hidden_uploads(false) == (step != BEFORE_FOLDER));
    assert(hidden_uploads(true) == ((step >= PARTIAL_FILE && step <= STAGED) ||
                                    (step == PUBLISHED && existing)));
    expect_file(JOB, saved);
    next_upload();
    assert(!hidden_uploads(false));
    expect_file(JOB, saved);
    if (saved) assert(!unlink(JOB));
    assert(!close(storage_fd) && !rmdir(DENEB_PRINT_JOB_SPOOL_DIR) && !rmdir("card"));
}

/* Only an exact leftover goes. The plain ones beside these prove that the
 * cleanup ran and did not stop at one of them, in any directory order. */
static void check_foreign_kept(void)
{
#define IN_SPOOL(name) DENEB_PRINT_JOB_SPOOL_DIR "/" name
    static const char *const names[] = {
        IN_SPOOL(".upload-abcde"), IN_SPOOL(".upload-abcdefg"), IN_SPOOL(".upload-abc_ef"),
        IN_SPOOL(".Upload-abcdef"), IN_SPOOL("upload-abcdef"), IN_SPOOL(".upload-"),
        "card/.upload-abcdef", "outside"
    };
    enum { NAMES = sizeof(names) / sizeof(names[0]) };
    char path[128];
    open_card();
    for (size_t i = 0; i < NAMES; ++i) {
        assert(!mkdir(names[i], 0700));
        snprintf(path, sizeof(path), "%s/job", names[i]);
        put(path, "keep");
    }
    assert(!symlink("../.upload-abcdef", IN_SPOOL(".upload-linked")));
    put(IN_SPOOL(".upload-isfile"), "keep");
    static const char *const folders[] = {
        IN_SPOOL(".upload-extra1"), IN_SPOOL(".upload-other1"), IN_SPOOL(".upload-joblnk"),
        IN_SPOOL(".upload-jobdir"), IN_SPOOL(".upload-hardln"), IN_SPOOL(".upload-shared")
    };
    enum { FOLDERS = sizeof(folders) / sizeof(folders[0]) };
    for (size_t i = 0; i < FOLDERS; ++i)
        assert(!mkdir(folders[i], 0700));
    put(IN_SPOOL(".upload-extra1/job"), "keep");
    put(IN_SPOOL(".upload-extra1/notes"), "keep");
    put(IN_SPOOL(".upload-other1/previous"), "keep");
    put("outside/one", "keep");
    assert(!symlink("../../../outside/one", IN_SPOOL(".upload-joblnk/job")));
    assert(!mkdir(IN_SPOOL(".upload-jobdir/job"), 0700));
    assert(!link("outside/job", IN_SPOOL(".upload-hardln/job")));
    put(IN_SPOOL(".upload-shared/job"), "keep");
    assert(!chmod(IN_SPOOL(".upload-shared"), 0755));

    unsigned kept = hidden_uploads(false);
    enum { LEFTOVERS = 6 };
    for (int i = 0; i < LEFTOVERS; ++i) {
        snprintf(path, sizeof(path), IN_SPOOL(".upload-Zz018%d"), i);
        assert(!mkdir(path, 0700));
        strcat(path, "/job");
        put(path, "partial");
    }
    /* A held lock means the folder may be in use. Without a candidate the
     * cleanup must not take the lock from an upload. */
    int holder = open(DENEB_PRINT_JOB_SPOOL_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    int spool = open(DENEB_PRINT_JOB_SPOOL_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(holder >= 0 && spool >= 0 && !flock(holder, LOCK_EX | LOCK_NB));
    api_print_upload_t upload = { .volume_fd = storage_fd, .spool_fd = -1 };
    assert(api_upload_spool_stage(&upload) < 0);
    api_upload_spool_release(&upload);
    api_upload_spool_reclaim(spool);
    assert(hidden_uploads(false) == kept + LEFTOVERS);
    assert(!close(holder));
    /* A leftover on FAT can share its data with a saved print. */
    fat_card = true;
    api_upload_spool_reclaim(spool);
    assert(hidden_uploads(false) == kept + LEFTOVERS);
    fat_card = false;

    upload = (api_print_upload_t){ .volume_fd = storage_fd, .spool_fd = -1 };
    assert(!api_upload_spool_stage(&upload));
    assert(hidden_uploads(false) == kept + 1); /* The new upload's own folder. */
    api_upload_spool_release(&upload);
    assert(hidden_uploads(false) == kept);
    for (size_t i = 0; i < NAMES; ++i) {
        snprintf(path, sizeof(path), "%s/job", names[i]);
        expect_file(path, "keep");
        assert(i + 1 == NAMES || (!unlink(path) && !rmdir(names[i])));
    }
    char target[32];
    assert(readlink(IN_SPOOL(".upload-linked"), target, sizeof(target)) == 17);
    assert(readlink(IN_SPOOL(".upload-joblnk/job"), target, sizeof(target)) == 20);
    expect_file(IN_SPOOL(".upload-isfile"), "keep");
    expect_file(IN_SPOOL(".upload-extra1/job"), "keep");
    expect_file(IN_SPOOL(".upload-extra1/notes"), "keep");
    expect_file(IN_SPOOL(".upload-other1/previous"), "keep");
    expect_file(IN_SPOOL(".upload-hardln/job"), "keep");
    expect_file(IN_SPOOL(".upload-shared/job"), "keep");
    assert(!unlink(IN_SPOOL(".upload-linked")) && !unlink(IN_SPOOL(".upload-isfile")));
    assert(!unlink(IN_SPOOL(".upload-extra1/job")) && !unlink(IN_SPOOL(".upload-extra1/notes")));
    assert(!unlink(IN_SPOOL(".upload-other1/previous")) && !unlink(IN_SPOOL(".upload-joblnk/job")));
    assert(!rmdir(IN_SPOOL(".upload-jobdir/job")) && !unlink(IN_SPOOL(".upload-hardln/job")));
    assert(!unlink(IN_SPOOL(".upload-shared/job")));
    for (size_t i = 0; i < FOLDERS; ++i)
        assert(!rmdir(folders[i]));
    api_upload_spool_reclaim(spool);
    holder = open(DENEB_PRINT_JOB_SPOOL_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(holder >= 0 && !flock(holder, LOCK_EX | LOCK_NB) && !close(holder) && !close(spool));
    expect_file("outside/one", "keep");
    assert(!unlink("outside/one") && !unlink("outside/job") && !rmdir("outside") && !close(storage_fd));
    assert(!rmdir(DENEB_PRINT_JOB_SPOOL_DIR) && !rmdir("card"));
#undef IN_SPOOL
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
    /* Printing a saved file again never accepts a first card either. */
    const http_request_t reprint = {.method = "POST", .path = "/api/v1/deneb/admin/reprint"};
    unsigned before = ready_attempts;
    assert(start_upload(-1, &reprint, NULL, 0) == -2);
    assert(!enroll_attempts && ready_attempts == before + 1);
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
    /* The worker of a reprint may not accept a first card either. */
    http_request_t again = reprint;
    memset(again.body, 'a', UPLOAD_KEY_LEN + 66);
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair) && !watch_fd(pair[0]));
    assert(!start_upload(pair[0], &again, NULL, 0));
    storage = DENEB_SD_FIRST_USE;
    confirmed_enroll = true;
    start_print_preparation();
    assert(!pthread_join(preparation.thread, NULL) && !confirmed_enroll);
    collect();
    expect_status(pair[1], "503 Service Unavailable");
    storage = DENEB_SD_READY;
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
    for (enum crash step = BEFORE_FOLDER; step < CRASHES; ++step) {
        check_interrupted(step, false);
        check_interrupted(step, true);
    }
    check_foreign_kept();
    assert(!unlink("lock") && !chdir("..") && !rmdir(tmp));
    return 0;
}
