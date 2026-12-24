/* SPDX-License-Identifier: MPL-2.0 */
/* One upload through the API's own path to a print service in a second
 * process, both with the real card checks, on a card that answers late.
 * Only the kernel's view of the card is simulated, its device numbers and
 * the marker read, and a socket pair replaces ZeroMQ. */
#undef NDEBUG
#define main deneb_api_main
#include "../src/main.c"
#undef main
#include "command_format.h"
#include "ipc_zmq.h"
#include "pending_job_file.h"
#include "service.h"
#include "status_state.h"
#include <assert.h>
#include <sys/mman.h>
#include <sys/sysmacros.h>

/* A late answer comes after the 25 ms of a repeated check, but within the
 * second for an action. A stuck card answers when the test lets it. */
enum { LATE_MS = 200, BUSY_MS = 600, STUCK_MS = 60000 };

/* Shared by the API, the print service and the readers of both. */
static struct {
    atomic_int reads, delay_ms;
    atomic_int first_ms; /* for the next read only, instead of delay_ms */
    atomic_int job; /* 0 until the print service has decided */
    atomic_int startable; /* what its status then says about another start */
    char error[128];
} *shared;
enum { JOB_STARTED = 1, JOB_REFUSED };

static ssize_t card_read(int fd, void *buf, size_t size)
{
    if (size == 8) {
        int first = atomic_exchange(&shared->first_ms, 0);
        atomic_fetch_add(&shared->reads, 1);
        for (int ms = 0; ms < (first ? first : atomic_load(&shared->delay_ms)); ++ms)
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

static void put(const char *path, const char *text)
{
    FILE *file = fopen(path, "w");
    assert(file && fputs(text, file) >= 0 && !fclose(file));
}

#define SYS "./sys/class/block/mmcblk0"
#define JOB DENEB_PRINT_JOB_SPOOL_DIR "/job.gcode"

static int published_start_allowed(const deneb_status_t *status)
{
    char json[1536], name[128] = "";
    deneb_backend_status_state_t state;
    deneb_status_state_init(&state);
    assert(deneb_status_serialize_payload(status, json, sizeof(json)) > 0);
    assert(!deneb_status_state_apply_json(&state, NULL, json, name, sizeof(name), NULL, 1));
    return deneb_status_state_print_start_allowed(&state);
}

/* The print service: its command handler and its poll, up to the decision
 * about the job. The first preparation step would need a controller. */
static void run_service(int commands)
{
    deneb_print_service_t svc;
    char frame[1024], reply[256];
    ssize_t size;
    deneb_print_service_init(&svc);
    while ((size = recv(commands, frame, sizeof(frame) - 1, 0)) > 0) {
        frame[size] = '\0';
        deneb_printsvc_ipc_handle_frame(&svc, frame, reply, sizeof(reply));
        assert(send(commands, reply, strlen(reply), 0) > 0);
        while (svc.job_check || (!svc.job_active && svc.upload.attempt.high)) {
            deneb_print_service_poll_job(&svc);
            usleep(1000);
        }
        int job = svc.job_active ? JOB_STARTED : JOB_REFUSED;
        snprintf(shared->error, sizeof(shared->error), "%s", svc.status.error.detail);
        if (job == JOB_STARTED) {
            deneb_print_service_close(&svc);
            deneb_print_service_init(&svc);
        }
        atomic_store(&shared->startable, published_start_allowed(&svc.status));
        atomic_store(&shared->job, job);
    }
    _exit(0);
}

static int service;
static int job_delay_ms;     /* of a marker read after the file was published */
static const char *job_card; /* identity of the card in the slot then */

int backend_zmq_send_job(const deneb_print_job_start_plan_t *plan)
{
    char frame[1024], reply[256];
    int len = deneb_command_format_job(plan, frame, sizeof(frame));
    assert(len > 0 && !access(JOB, F_OK));
    if (job_card) put(SYS "/device/cid", job_card);
    atomic_store(&shared->delay_ms, job_delay_ms);
    assert(send(service, frame, (size_t)len, 0) == len);
    ssize_t size = recv(service, reply, sizeof(reply), 0);
    return size < 0 ? DENEB_COMMAND_UNCONFIRMED : deneb_command_reply_result(reply, (size_t)size);
}

int backend_zmq_print_start_allowed(void) { return atomic_load(&shared->startable); }
int backend_zmq_has_active_job(void) { return 0; }
void backend_zmq_set_job_observer(void (*observer)(const printer_state_t *)) { (void)observer; }
int api_cluster_material_session(const http_request_t *req) { (void)req; return 0; }
bool backend_zmq_poll(void) { return false; }
int backend_zmq_init(void) { return 0; }
void backend_zmq_deinit(void) {}
int backend_zmq_get_fd(void) { return -1; }
const printer_state_t *backend_zmq_get_state(void) { assert(0); return NULL; }
const char *backend_zmq_get_status_event(size_t *len, uint64_t *revision)
{
    (void)len; (void)revision;
    return NULL;
}
int api_auth_take_session_reset(void) { return 0; }
int web_pair_create(char *code) { (void)code; return -1; }
int deneb_df_bridge_run(const char *action, int timeout, char *result, size_t size)
{
    (void)action; (void)timeout; (void)result; (void)size;
    return -1;
}
void __wrap_api_http_init(void) {}
void __wrap_api_http_route(const http_request_t *req, http_response_t *resp)
{
    /* Every other route here answers from memory, as status and Cancel do. */
    if (!strcmp(req->method, "POST"))
        resp->prepare_print_upload = 1;
    else
        api_http_set_body_str(resp, req->path);
}

static const char body[] = "--fixture\r\nContent-Disposition: form-data; name=\"file\"; "
    "filename=\"job.gcode\"\r\n\r\n; fixture\nG1 X1\n\r\n--fixture--\r\n";
static const http_request_t request = { .method = "POST", .path = "/api/v1/print_job",
    .is_multipart = 1, .multipart_boundary = "fixture", .content_length = sizeof(body) - 1 };

static void expect_reply(int fd, const char *status)
{
    char reply[256] = {0};
    assert(recv(fd, reply, sizeof(reply) - 1, 0) > 0 && !strncmp(reply, "HTTP/1.1 ", 9));
    assert(!status || !strncmp(reply + 9, status, strlen(status)));
    assert(!close(fd));
}

/* Let the card answer at once, and wait until no read is left in it. */
static void settle_card(void)
{
    atomic_store(&shared->delay_ms, 0);
    int lock = open(SD_MARKER_LOCK, O_RDONLY | O_CLOEXEC);
    assert(lock >= 0 && !flock(lock, LOCK_EX) && !close(lock));
}

/* Send one job and return the print service's decision, 0 if it was not
 * asked. The card's first answer comes late or never, and it gives the API
 * no further one after that. The request loop itself reads nothing. */
static int upload(bool answers, const char *status, const char *next_card)
{
    int pair[2];
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair) && !watch_fd(pair[0]));
    atomic_store(&shared->job, 0);
    atomic_store(&shared->first_ms, answers ? LATE_MS : 0);
    atomic_store(&shared->delay_ms, STUCK_MS);
    int reads = atomic_load(&shared->reads);
    assert(!start_upload(pair[0], &request, body, sizeof(body) - 1));
    assert(atomic_load(&shared->reads) == reads);
    start_print_preparation();
    assert(!pthread_join(preparation.thread, NULL));
    assert(atomic_load(&shared->reads) == reads + 1);
    bool prepared = preparation.prepared;
    if (next_card) put(SYS "/diskseq", next_card);
    assert(!collect_print_upload(false) && !preparation.upload);

    expect_reply(pair[1], status);
    while (prepared && !next_card && !atomic_load(&shared->job))
        usleep(1000);
    assert(!deneb_background_action_running(SD_LOCK));
    settle_card();
    return atomic_load(&shared->job);
}

static int send_request(const char *head, const char *content)
{
    struct sockaddr_un addr = {.sun_family = AF_UNIX, .sun_path = DENEB_API_SOCKET_PATH};
    char text[1024];
    int len = snprintf(text, sizeof(text), "%s HTTP/1.1\r\nContent-Length: %zu\r\n%s\r\n%s", head,
                       strlen(content), *content == '-' ?
                       "Content-Type: multipart/form-data; boundary=fixture\r\n" : "", content);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    assert(fd >= 0 && len > 0 && (size_t)len < sizeof(text));
    while (connect(fd, (struct sockaddr *)&addr, sizeof(addr)))
        usleep(1000);
    assert(send(fd, text, (size_t)len, 0) == len);
    return fd;
}

/* Status and Cancel get their answers while that read waits for the card. */
static void expect_no_wait(int read)
{
    while (atomic_load(&shared->reads) < read)
        usleep(1000);
    uint64_t start = monotonic_ms();
    int status = send_request("GET /api/v1/printer/status", "");
    int cancel = send_request("PUT /api/v1/print_job/state", "\"abort\"");
    expect_reply(status, "200");
    expect_reply(cancel, "200");
    assert(monotonic_ms() - start < 100);
}

static void *run_api(void *unused)
{
    char *args[] = {"deneb-api", NULL};
    assert(!deneb_api_main(1, args));
    return unused;
}

/* The API's own loop, with a card that is busy for the upload's worker and
 * again for the print service. Neither may hold up another connection. The
 * job starts although the service still reports the last refusal. */
static void check_other_requests(void)
{
    pthread_t api;
    int reads = atomic_load(&shared->reads);
    atomic_store(&shared->job, 0);
    atomic_store(&shared->delay_ms, BUSY_MS);
    job_delay_ms = BUSY_MS;
    assert(!pthread_create(&api, NULL, run_api, NULL));
    int job = send_request("POST /api/v1/print_job", body);
    expect_no_wait(reads + 1);
    expect_no_wait(reads + 2);
    expect_reply(job, "201");
    while (!atomic_load(&shared->job))
        usleep(1000);
    assert(atomic_load(&shared->job) == JOB_STARTED && !access(JOB, F_OK));
    signal_handler(SIGTERM);
    assert(!pthread_join(api, NULL) && !deneb_background_action_running(SD_LOCK));
    assert(!unlink(DENEB_API_SOCKET_PATH ".lock"));
    settle_card();
}

static void forget_job(void)
{
    assert(!unlink(DENEB_PENDING_JOB_PATH) || errno == ENOENT);
    assert(!unlink(JOB) || errno == ENOENT);
}

int main(void)
{
    char tmp[] = "./marker-XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp));
    shared = mmap(NULL, sizeof(*shared), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    assert(shared != MAP_FAILED);
    atomic_store(&shared->startable, 1);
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
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i)
        put(files[i][0], files[i][1]);
    int commands[2], result;
    assert(!socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, commands));
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        close(commands[0]);
        run_service(commands[1]);
    }
    /* As in backend_zmq.c. */
    struct timeval second = {.tv_sec = 1};
    service = commands[0];
    assert(!close(commands[1]) &&
           !setsockopt(service, SOL_SOCKET, SO_RCVTIMEO, &second, sizeof(second)));
    epoll_fd = epoll_create1(EPOLL_CLOEXEC);
    assert(epoll_fd >= 0);
    alarm(20);

    /* The card is still busy with the upload when the service first reads it. */
    job_delay_ms = LATE_MS;
    assert(upload(true, "201", NULL) == JOB_STARTED && !access(JOB, F_OK));
    forget_job();

    /* It does not answer in time at all. The service refuses the job, but
     * the finished upload stays on the card for another start. */
    job_delay_ms = STUCK_MS;
    assert(upload(true, "201", NULL) == JOB_REFUSED && !access(JOB, F_OK));
    assert(!strcmp(shared->error, "storage unavailable or maintenance active"));
    assert(atomic_load(&shared->startable));
    assert(deneb_pending_job_file_state_default() == DENEB_PENDING_JOB_ABSENT);
    forget_job();

    /* Another card in the slot after publication starts nothing. */
    job_delay_ms = 0;
    job_card = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
    assert(upload(true, NULL, NULL) == JOB_REFUSED);
    put(SYS "/device/cid", cid);
    forget_job();

    /* The card in the slot was exchanged during the upload. Its marker is
     * unread, so nothing of the job may be published on it. */
    assert(!upload(true, "503", "6"));
    assert(access(JOB, F_OK) && errno == ENOENT);

    /* Nor on a card that never answered the API. */
    assert(!upload(false, "503", NULL));
    assert(access(JOB, F_OK) && errno == ENOENT);

    job_card = NULL;
    assert(!close(epoll_fd));
    check_other_requests();
    forget_job();

    assert(!close(service) && waitpid(child, &result, 0) == child && !result);
    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); ++i)
        assert(!unlink(files[i][0]));
    assert(!unlink(SYS "p1") && !unlink(SD_LOCK) && !unlink(SD_MARKER_LOCK));
    assert(!unlink(DENEB_PENDING_JOB_PATH ".lock"));
    for (size_t i = sizeof(dirs) / sizeof(dirs[0]); i--;)
        assert(!rmdir(dirs[i]));
    assert(!chdir("..") && !rmdir(tmp));
    return 0;
}
