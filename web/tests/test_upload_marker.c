/* SPDX-License-Identifier: MPL-2.0 */
/* One upload through the API's own path and the real card checks, on a
 * card that stops answering once the upload has begun. Only the kernel's
 * view of the card is simulated: its device numbers and the marker read. */
#undef NDEBUG
#define main deneb_api_main
#include "../src/main.c"
#undef main
#include <assert.h>
#include <sys/mman.h>
#include <sys/sysmacros.h>

/* Shared with the process that reads the marker. */
static struct {
    atomic_int reads;
    atomic_bool stalled;
} *card;

static ssize_t card_read(int fd, void *buf, size_t size)
{
    if (size == 8) {
        atomic_fetch_add(&card->reads, 1);
        while (atomic_load(&card->stalled))
            usleep(1000);
    }
    return read(fd, buf, size);
}

static void show_card(struct stat *st)
{
    struct stat known;
    if (!stat("./dev/mmcblk0", &known) && known.st_ino == st->st_ino) {
        st->st_mode = S_IFBLK | 0600;
        st->st_rdev = makedev(179, 0);
    }
    if ((!stat("card", &known) && known.st_ino == st->st_ino) ||
        (!stat(DENEB_PRINT_JOB_SPOOL_DIR, &known) && known.st_ino == st->st_ino))
        st->st_dev = makedev(179, 1);
}

static int card_fstat(int fd, struct stat *st)
{
    int result = fstat(fd, st);
    if (!result) show_card(st);
    return result;
}

static int card_fstatat(int fd, const char *name, struct stat *st, int flags)
{
    int result = fstatat(fd, name, st, flags);
    if (!result) show_card(st);
    return result;
}

#define DENEB_SD_ROOT "./"
#define read card_read
#define fstat card_fstat
#define fstatat card_fstatat
#include "../../common/print/sd_card.c"
#undef read
#undef fstat
#undef fstatat

int api_cluster_material_session(const http_request_t *req) { (void)req; return 0; }
bool backend_zmq_poll(void) { return false; }
void __wrap_api_http_route(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    resp->prepare_print_upload = 1;
}

/* The print service answers here. Publication is the API's own. */
upload_result_t __wrap_api_print_job_commit_upload(api_print_upload_t *upload, http_response_t *resp)
{
    bool saved = api_upload_spool_publish(upload) == UPLOAD_PUBLISHED;
    resp->status_code = saved ? 200 : 503;
    return saved ? UPLOAD_REGISTERED : UPLOAD_RETRYABLE;
}

static void put(const char *path, const char *text)
{
    FILE *file = fopen(path, "w");
    assert(file && fputs(text, file) >= 0 && !fclose(file));
}

#define SYS "./sys/class/block/mmcblk0"
#define JOB DENEB_PRINT_JOB_SPOOL_DIR "/job.gcode"
static const char body[] = "--fixture\r\nContent-Disposition: form-data; name=\"file\"; "
    "filename=\"job.gcode\"\r\n\r\n; fixture\n\r\n--fixture--\r\n";
static const http_request_t request = { .method = "POST", .path = "/api/v1/print_job",
    .is_multipart = 1, .multipart_boundary = "fixture", .content_length = sizeof(body) - 1 };

/* Send one job. The card stops answering after the request is accepted. */
static void upload(const char *status, const char *next_card)
{
    int pair[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair) && !watch_fd(pair[0]));
    /* The first read can itself be late on a busy host. */
    int result;
    while ((result = start_upload(pair[0], &request, body, sizeof(body) - 1)) == -2)
        usleep(1000);
    assert(!result);
    int reads = atomic_load(&card->reads);
    atomic_store(&card->stalled, true);
    if (next_card) put(SYS "/diskseq", next_card);
    start_print_preparation();
    assert(!pthread_join(preparation.thread, NULL));
    assert(!collect_print_upload(false) && !preparation.upload);

    char reply[256] = {0};
    assert(recv(pair[1], reply, sizeof(reply) - 1, 0) > 0);
    assert(!strncmp(reply, "HTTP/1.1 ", 9) && !strncmp(reply + 9, status, strlen(status)));
    assert(next_card || atomic_load(&card->reads) == reads);
    assert(!close(pair[1]) && !deneb_background_action_running(SD_LOCK));
    atomic_store(&card->stalled, false);
}

int main(void)
{
    char tmp[] = "./marker-XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp));
    card = mmap(NULL, sizeof(*card), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    assert(card != MAP_FAILED);
    const char *dirs[] = {"card", DENEB_PRINT_JOB_SPOOL_DIR, "dev", "tmp", "etc", "etc/deneb", "sys",
                          "sys/class", "sys/class/block", SYS, SYS "/device", SYS "/mmcblk0p1"};
    umask(077);
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i)
        assert(!mkdir(dirs[i], 0700));
    const char cid[] = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    const char *files[][2] = {
        {"dev/mmcblk0", "ordinary"}, {"etc/deneb/card.cid", cid}, {SYS "/device/cid", cid},
        {SYS "/device/type", "SD"}, {SYS "/dev", "179:0"}, {SYS "/size", "7812500"},
        {SYS "/ro", "0"}, {SYS "/diskseq", "5"}, {SYS "/mmcblk0p1/partition", "1"},
        {SYS "/mmcblk0p1/dev", "179:1"}, {SYS "/mmcblk0p1/ro", "0"}
    };
    assert(!symlink("mmcblk0/mmcblk0p1", SYS "p1"));
    epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    assert(epoll_fd >= 0);
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i)
        put(files[i][0], files[i][1]);
    alarm(15);

    upload("200", NULL);
    assert(!unlink(JOB));
    /* The card in the slot was exchanged during the upload. Its marker is
     * unread, so nothing of the job may be published on it. */
    upload("503", "6");
    assert(access(JOB, F_OK) && errno == ENOENT);

    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i)
        assert(!unlink(files[i][0]));
    assert(!unlink(SYS "p1") && !unlink(SD_LOCK) && !unlink(SD_MARKER_LOCK) && !close(epoll_fd));
    for (size_t i = sizeof(dirs) / sizeof(dirs[0]); i--;)
        assert(!rmdir(dirs[i]));
    assert(!chdir("..") && !rmdir(tmp));
    return 0;
}
