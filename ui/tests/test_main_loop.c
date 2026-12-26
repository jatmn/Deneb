/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>

int test_clock_gettime(clockid_t id, struct timespec *ts);

/* Exercise the production loop, including conflict handling, with a fake clock. */
#undef BACKEND_COMM_STUB
#define clock_gettime test_clock_gettime
#define fopen test_fopen
#define sysconf test_sysconf
/* Static musl ships syslog with openlog and closelog in the same object. */
#define syslog test_syslog
/* Warnings go to a test logger, relative to a private directory. */
#define DENEB_UI_LOG_SOCKET "log"
#define usleep test_usleep
#define DENEB_TOUCH_SOUND 1
#define DENEB_IMAGE_STORAGE
#define pthread_create test_pthread_create
#define pthread_detach test_pthread_detach
#define main deneb_main
#include "../src/main.c"
#undef main
#undef pthread_detach
#undef pthread_create
#undef usleep
#undef syslog
#undef sysconf
#undef fopen
#undef clock_gettime

static char *statm;
static unsigned samples;
static int log_fd = -1;

FILE *test_fopen(const char *path, const char *mode)
{
    assert(!strcmp(path, "/proc/self/statm") && mode[0] == 'r');
    samples++;
    return statm ? fmemopen(statm, strlen(statm), "r") : NULL;
}

long test_sysconf(int key)
{
    assert(key == _SC_PAGESIZE);
    return 4096;
}

/* syslog() waits for its lock and for room in the log socket. */
void test_syslog(int level, const char *format, ...)
{
    (void)level;
    (void)format;
    assert(!"the panel loop called syslog()");
}

/* Take the next queued warning, or with NULL check that none is left.
 * Each one carries the deneb-ui identity, PID and daemon.warning. */
static bool logged(const char *expected)
{
    char tag[32], line[160];
    int size = snprintf(tag, sizeof(tag), "deneb-ui[%d]: ", (int)getpid());
    ssize_t n = recv(log_fd, line, sizeof(line) - 1, MSG_DONTWAIT);
    if (!expected)
        return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
    if (n < 20 + size)
        return false;
    line[n] = '\0';
    /* logd keeps what follows the priority and the 16-byte timestamp. */
    return !memcmp(line, "<28>", 4) && line[19] == ' ' &&
           !memcmp(line + 20, tag, (size_t)size) && !strcmp(line + 20 + size, expected);
}

/* What OpenWrt logd stores as the message: after the priority it drops a
 * 16-byte timestamp when the 16th byte is a space. */
static const char *logd_message(const char *line)
{
    const char *p = strchr(line, '>');
    assert(p);
    p++;
    return strlen(p) > 16 && p[15] == ' ' ? p + 16 : p;
}

/* A four-digit PID put the space after "deneb-ui[1234]:" exactly where
 * logd looks for the end of a timestamp, so the tag itself was dropped. */
static void check_log_header(void)
{
    char header[64];
    assert(ui_watch_log_header(header, sizeof(header), 1234, 0) == 36);
    assert(!strcmp(header, "<28>Jan  1 00:00:00 deneb-ui[1234]: "));
    assert(!strcmp(logd_message(header), "deneb-ui[1234]: "));
    assert(ui_watch_log_header(header, sizeof(header), 12, 1767225599) > 0);
    assert(!strcmp(header, "<28>Dec 31 23:59:59 deneb-ui[12]: "));
    assert(!strcmp(logd_message(header), "deneb-ui[12]: "));
    assert(strcmp(logd_message("<28>deneb-ui[1234]: slow page 300 ms"), "deneb-ui[1234]: slow page 300 ms"));
}

/* Another process filling the log, one socket per line like the panel. */
static bool queue_other_line(void)
{
    static const struct sockaddr_un addr = {.sun_family = AF_UNIX, .sun_path = "log"};
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    assert(fd >= 0);
    ssize_t n = sendto(fd, "x", 1, 0, (const struct sockaddr *)&addr, sizeof(addr));
    int error = errno;
    close(fd);
    assert(n == 1 || error == EAGAIN || error == EWOULDBLOCK);
    return n == 1;
}

static double real_ms(void)
{
    struct timespec ts;
    assert(!clock_gettime(CLOCK_MONOTONIC, &ts));
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

static uint64_t start_ms;
static uint64_t now_ms;
static uint64_t stop_ms;
static uint32_t lvgl_delay_ms;
static uint32_t first_poll_cost_ms;
static uint32_t first_frame_ms;
static unsigned status_polls;
static uint64_t last_status_ms;
static unsigned conflict_checks;
static unsigned conflict_prompts;
static bool conflict_waiting;
static uint64_t prompt_time_ms;
static bool prompt_evaluated;
static unsigned sleeps;
static unsigned iterations;
static deneb_sd_state_t card;
static unsigned card_attempts;
static bool card_slow;
static void *(*card_worker)(void *);
static int test_touch_fd = -1;
static int test_zmq_fd = -1;
static unsigned touch_services;

const screen_ops_t screen_status = {.name = "status.title"};
static printer_state_t panel;
static int chimes;
const printer_state_t *backend_get_state(void) { return &panel; }
int backend_print_start_allowed(void)
{
    return panel.connected && !panel.has_error && !panel.is_printing &&
           !panel.current_req[0];
}
void touch_sound_submit(touch_sound_t sound)
{
    assert(sound == SOUND_STARTUP && !startup_sound);
    ++chimes;
}

int touch_driver_get_fd(void) { return test_touch_fd; }
void touch_driver_service_events(void)
{
    char b;
    if (test_touch_fd >= 0)
        (void)read(test_touch_fd, &b, 1);
    touch_services++;
    signal_handler(SIGTERM);
}
int backend_get_status_fd(void) { return test_zmq_fd; }
bool backend_status_readable(void) { return false; }
uint32_t backend_status_expiry_wait_ms(uint32_t now)
{
    (void)now;
    return DENEB_STATUS_STALE_MS;
}

/* A slow card keeps its worker until the test runs it. */
int test_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                        void *(*start)(void *), void *arg)
{
    *thread = pthread_self();
    (void)attr;
    assert(!card_worker && !arg);
    if (card_slow)
        card_worker = start;
    else
        start(arg);
    return 0;
}

int test_pthread_detach(pthread_t thread)
{
    (void)thread;
    return 0;
}

/* The second attempt gets the answer in `card`. */
deneb_sd_state_t deneb_sd_prepare(void)
{
    return card_attempts++ ? card : DENEB_SD_UNKNOWN;
}

const screen_ops_t screen_print_conflict = {0};
const screen_ops_t screen_notice = {.name = "notice.title"};
const screen_ops_t screen_factory_reset = {.name = "settings.factory_reset"};
static const char *page;
static bool setup_active;
bool deneb_setup_active(void) { return setup_active; }

/* The fault page comes before every other prompt and keeps them waiting. */
static bool fault_open;
static unsigned fault_checks, plate_checks;
bool fault_screen_poll(const char *current)
{
    assert(!strcmp(current, screen_mgr_current_name()));
    fault_checks++;
    return fault_open;
}
bool plate_screen_poll(const char *current)
{
    (void)current;
    assert(!fault_open && ++plate_checks == fault_checks);
    return false;
}
static unsigned stop_checks;
bool stop_screen_close_if_over(void)
{
    assert(!strcmp(page, "stop.title") && !fault_checks);
    stop_checks++;
    page = NULL;
    return true;
}

static unsigned answered_checks;
bool print_conflict_close_if_answered(void)
{
    assert(!strcmp(screen_mgr_current_name(), "print_conflict.title"));
    answered_checks++;
    if (!page)
        return false;
    assert(!fault_checks);
    page = NULL;
    return true;
}

static bool notice_waiting;
static unsigned notice_checks;
static unsigned notice_prompts;
static bool cleared;

bool notice_screen_close_if_cleared(void)
{
    assert(notice_prompts == 1 && !conflict_prompts);
    cleared = true;
    return true;
}

bool notice_screen_pending(void)
{
    notice_checks++;
    return notice_waiting;
}

int test_clock_gettime(clockid_t id, struct timespec *ts)
{
    assert(id == CLOCK_MONOTONIC);
    ts->tv_sec = (time_t)(now_ms / 1000);
    ts->tv_nsec = (long)(now_ms % 1000) * 1000000;
    return 0;
}

/* The stall observer. The loop reports to it only while it runs. */
static bool watching;

void ui_watchdog_start(void)
{
    assert(!watching);
    watching = true;
}

void ui_watchdog_expect(uint32_t tick)
{
    (void)tick;
    assert(watching);
}

void ui_watchdog_stop(void)
{
    assert(watching);
    watching = false;
}

int test_usleep(useconds_t usec)
{
    assert(usec > 0 && usec % 1000 == 0);
    if (!running) {
        /* The loop has ended and waits for the slow card. This is no stall. */
        void *(*worker)(void *) = card_worker;
        assert(worker && !card_attempts && !watching);
        card_worker = NULL;
        worker(NULL);
        return 0;
    }
    sleeps++;
    now_ms += usec / 1000;
    assert(now_ms <= stop_ms);
    if (now_ms == stop_ms)
        signal_handler(SIGTERM);
    return 0;
}

uint32_t lv_timer_handler(void)
{
    assert(++iterations < 50);
    if (iterations == 1) now_ms += first_frame_ms;
    if (conflict_prompts && !prompt_evaluated) {
        assert(now_ms == prompt_time_ms);
        prompt_evaluated = true;
        return 3;
    }
    if (first_poll_cost_ms > 50 && status_polls == 1) {
        assert(now_ms - start_ms == first_poll_cost_ms);
        assert(sleeps == 0);
    }
    return lvgl_delay_ms;
}

void backend_poll(void)
{
    if (test_zmq_fd >= 0 && status_polls > 0) {
        char b;
        assert(read(test_zmq_fd, &b, 1) == 1);
        status_polls++;
        if (b == 'z') {
            signal_handler(SIGTERM);
            return;
        }
        now_ms += 50;
        panel.connected = true;
        panel.is_printing = b == 'b';
        strcpy(panel.current_req, b == 's' ? DENEB_PRINT_REQ_STARTING : "");
        panel.print_interrupted = b == 'i';
        notice_waiting = panel.print_interrupted;
        conflict_waiting = b == 'c';
        return;
    }
    assert(status_polls == 0 || now_ms - last_status_ms >= 50);
    last_status_ms = now_ms;
    if (status_polls++ == 0)
        now_ms += first_poll_cost_ms;
}

const char *screen_mgr_current_name(void)
{
    return page ? page : conflict_prompts ? "print_conflict.title" :
           notice_prompts ? "notice.title" : "status.title";
}

int print_conflict_has_pending(void)
{
    if (conflict_checks++ == 0) {
        assert(now_ms - start_ms == first_frame_ms + first_poll_cost_ms);
        return 0;
    }
    if (test_zmq_fd >= 0) {
        assert(now_ms - start_ms == 50 * (status_polls - 1)); /* 50 ms per report */
        return conflict_waiting;
    }
    assert(now_ms - start_ms == first_poll_cost_ms + 1000);
    return 1;
}

void screen_mgr_push(const screen_ops_t *ops)
{
    if (ops == &screen_notice) {
        assert(notice_waiting && notice_prompts == 0 && conflict_prompts == 0);
        notice_prompts++;
        return;
    }
    assert(ops == &screen_print_conflict && conflict_prompts == 0);
    conflict_prompts++;
    prompt_time_ms = now_ms;
}

static void reset_fixture(uint64_t start, uint32_t duration,
                          uint32_t delay, uint32_t poll_cost)
{
    running = 1;
    start_ms = now_ms = start;
    stop_ms = start + duration;
    lvgl_delay_ms = delay;
    first_poll_cost_ms = poll_cost;
    first_frame_ms = 0;
    status_polls = conflict_checks = conflict_prompts = sleeps = iterations = 0;
    notice_checks = notice_prompts = 0;
    fault_checks = plate_checks = 0;
    notice_waiting = false;
    prompt_evaluated = false;
}

int main(void)
{
    check_log_header();

    /* Six 8 ms waits before the backend deadline shortens the next wait. */
    reset_fixture(UINT32_MAX - 4, 50, 8, 0);
    run_main_loop();
    assert(sleeps == 7 && status_polls == 1 && conflict_checks == 1);

    /* A 5 ms poll leaves 3 ms until the 8 ms LVGL deadline. */
    reset_fixture(2000, 8, 8, 5);
    run_main_loop();
    assert(sleeps == 1 && status_polls == 1 && conflict_checks == 1);

    /* A slow poll passes both the LVGL and backend deadlines. */
    reset_fixture(2000, 81, 8, 73);
    run_main_loop();
    assert(sleeps == 1 && status_polls == 2 && conflict_checks == 1);

    /* Without a ready LVGL timer, the conflict deadline can beat the backend. */
    reset_fixture(4000, 1008, LV_NO_TIMER_READY, 5);
    run_main_loop();
    assert(status_polls == 21 && conflict_checks == 2 && conflict_prompts == 1);
    assert(prompt_evaluated);
    assert(notice_checks == 1 && notice_prompts == 0);

    /* A pending notice opens once. A later conflict still takes precedence. */
    reset_fixture(4000, 1008, LV_NO_TIMER_READY, 5);
    notice_waiting = true;
    run_main_loop();
    assert(notice_checks == 1 && notice_prompts == 1 && conflict_prompts == 1 && !cleared);

    /* A visible notice gets a dismissal check when no conflict takes priority. */
    reset_fixture(4000, 50, LV_NO_TIMER_READY, 0);
    notice_prompts = 1;
    run_main_loop();
    assert(cleared && !notice_checks && !conflict_prompts);

    /* A busy card at startup is tried again a second later, until there is
     * an answer or no attempt is left. */
    const struct { unsigned left; deneb_sd_state_t answer; unsigned attempts, after; } cards[] = {
        {5, DENEB_SD_READY, 2, 0}, {5, DENEB_SD_CHANGED, 2, 0}, {5, DENEB_SD_UNKNOWN, 2, 3},
        {1, DENEB_SD_READY, 1, 0}, {0, DENEB_SD_READY, 0, 0}
    };
    for (size_t i = 0; i < sizeof(cards) / sizeof(cards[0]); i++) {
        reset_fixture(4000, 1008, LV_NO_TIMER_READY, 5);
        card_retries = cards[i].left;
        card = cards[i].answer;
        card_attempts = 0;
        run_main_loop();
        assert(conflict_checks == 2 && card_attempts == cards[i].attempts);
        assert(card_retries == cards[i].after);
    }

    /* The panel keeps running while a card is slow to mount, and starts no
     * other attempt until that one ends. It does not exit before that. */
    reset_fixture(4000, 1008, LV_NO_TIMER_READY, 5);
    card_retries = 5;
    card = DENEB_SD_UNKNOWN;
    card_attempts = 0;
    card_slow = true;
    run_main_loop();
    assert(status_polls == 21 && conflict_checks == 2);
    assert(!card_worker && card_attempts == 1 && card_retries == 4);
    card_slow = false;
    reset_fixture(4000, 50, LV_NO_TIMER_READY, 0);
    run_main_loop();
    assert(card_attempts == 2 && card_retries == 3);
    card_retries = 0;

    /* An open fault page holds back the plate, conflict and notice pages. */
    reset_fixture(4000, 1050, LV_NO_TIMER_READY, 0);
    fault_open = notice_waiting = true;
    run_main_loop();
    assert(fault_checks == 2 && !plate_checks && !conflict_checks && !notice_checks);
    fault_open = false;

    /* Setup, factory reset and a running installation keep the screen. */
    static const char *const kept[] = {"setup.title", "settings.factory_reset", "install.updating"};
    for (int i = 0; i < 3; ++i) {
        page = kept[i];
        setup_active = i == 0;
        reset_fixture(4000, 50, LV_NO_TIMER_READY, 0);
        run_main_loop();
        assert(!fault_checks && !plate_checks);
    }
    /* The Stop question closes once its job is over, before a fault page
     * can cover it. The fault then opens at once. */
    page = "stop.title";
    fault_open = true;
    reset_fixture(4000, 50, LV_NO_TIMER_READY, 0);
    run_main_loop();
    assert(stop_checks == 1 && !page && fault_checks == 1 && !notice_checks);
    /* So does the mismatch page after an answer from another client. */
    page = "print_conflict.title";
    answered_checks = 0;
    reset_fixture(4000, 50, LV_NO_TIMER_READY, 0);
    run_main_loop();
    assert(answered_checks == 1 && !page && fault_checks == 1 && !notice_checks);
    fault_open = false;

    /* Event-driven mode wakes immediately from poll() on readable touch input. */
    int pfd[2];
    assert(pipe(pfd) == 0);
    /* Only a working status screen with a prompt service reply may chime.
     * The touch event ends each run, even if the backend never connects. */
    panel.connected = true;
    startup_sound = true;
    reset_fixture(5000, 50, LV_NO_TIMER_READY, 0);
    run_main_loop();
    assert(!startup_sound && !chimes); /* No touch device. */
    test_touch_fd = pfd[0];
    for (int i = 0; i < 5; ++i) {
        assert(write(pfd[1], "t", 1) == 1);
        reset_fixture(5000, 6000, LV_NO_TIMER_READY, 0);
        first_frame_ms = i == 3 ? 5000 : 0;
        panel.connected = i != 0;
        panel.has_error = i == 1;
        notice_waiting = i == 2;
        startup_sound = true;
        run_main_loop();
        assert(chimes == (i == 4));
    }
    assert(!startup_sound);
    assert(write(pfd[1], "t", 1) == 1);
    reset_fixture(5000, 5000, LV_NO_TIMER_READY, 0);
    test_touch_fd = pfd[0];
    test_zmq_fd = -1;
    touch_services = 0;
    run_main_loop();
    assert(touch_services == 1 && sleeps == 0);
    test_touch_fd = -1;

    /* Event-driven mode also wakes immediately from poll() on readable ZMQ status fd. */
    assert(write(pfd[1], "z", 1) == 1);
    reset_fixture(6000, 5000, LV_NO_TIMER_READY, 0);
    test_zmq_fd = pfd[0];
    run_main_loop();
    assert(status_polls == 2 && sleeps == 0);

    /* First connected report 50 ms after the initial prompt check.
     * Interrupted print, pending conflict, a busy report followed by an
     * idle one 50 ms later, then a normal report. Each byte is its own
     * poll, so the startup check sees busy before idle and stays silent.
     * It waits for a print service that has just started as well. */
    test_touch_fd = pfd[1]; /* Idle while the status pipe is readable. */
    const char *reports[] = {"iz", "cz", "brz", "rz", "ssrz", "siz"};
    for (int i = 0; i < 6; ++i) {
        reset_fixture(6000, 1000, LV_NO_TIMER_READY, 0);
        panel.connected = false;
        startup_sound = true;
        chimes = 0;
        size_t size = strlen(reports[i]);
        assert(write(pfd[1], reports[i], size) == (ssize_t)size);
        run_main_loop();
        assert(!startup_sound && chimes == (i == 3 || i == 4) && status_polls == size + 1);
        assert(!panel.is_printing && backend_print_start_allowed());
        assert(notice_prompts == (i == 0 || i == 5) && conflict_prompts == (i == 1));
    }
    test_zmq_fd = -1;
    test_touch_fd = -1; /* Its number may be reused for the log. */

    close(pfd[0]);
    close(pfd[1]);

    /* The warnings go to a datagram logger like OpenWrt logd. */
    char dir[] = "/tmp/deneb-ui-log-XXXXXX";
    int cwd = open(".", O_RDONLY | O_DIRECTORY);
    assert(cwd >= 0 && mkdtemp(dir) && !chdir(dir));
    static const struct sockaddr_un log_addr = {.sun_family = AF_UNIX, .sun_path = "log"};
    log_fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    assert(log_fd >= 0 && !bind(log_fd, (const struct sockaddr *)&log_addr, sizeof(log_addr)));

    /* A completed poll can cross the tick wrap. Repeated calls inside a
     * minute do not log again or reread process memory. */
    samples = 0;
    uint64_t start = UINT32_MAX - 100;
    statm = "4096 1024 0 0 0 0 0\n";
    reset_fixture(start, 251, 1, 250);
    run_main_loop();
    assert(samples == 1 && logged("slow status 250 ms") && logged(NULL));
    reset_fixture(start + 300, 251, 1, 250);
    run_main_loop();
    assert(samples == 1 && logged(NULL));
    statm = "4096 1152 0 0 0 0 0\n";
    reset_fixture(start + 60000, 251, 1, 250);
    run_main_loop();
    assert(samples == 2 && logged("slow status 250 ms") && logged(NULL));

    /* Small increases accumulate. A bad sample or a dip must not reset
     * the baseline and turn a return to the previous level into growth. */
    char *values[] = {NULL, "invalid", "4096 1280", "4096 512", "4096 1280"};
    for (unsigned i = 0; i < 5; ++i) {
        statm = values[i];
        reset_fixture(start + (2 + i) * 60000, 1, 1, 0);
        run_main_loop();
        assert(samples == i + 3);
        assert(i != 2 || logged("RSS grew 1024 KiB to 5120 KiB"));
        assert(logged(NULL));
    }

    /* A stalled logger: its queue is full and nobody reads it. Both
     * warnings are dropped, and the loop returns without waiting. */
    unsigned queued = 0;
    while (queue_other_line())
        assert(++queued < 100000);
    assert(queued > 0);
    statm = "4096 2048";
    double before = real_ms();
    reset_fixture(start + 7 * 60000, 251, 1, 250);
    run_main_loop();
    assert(real_ms() - before < 1000 && samples == 8);

    /* Once the logger catches up, the next warnings arrive. A dropped
     * warning still started its minute and moved the RSS baseline. */
    for (char line[2]; queued; --queued)
        assert(recv(log_fd, line, sizeof(line), MSG_DONTWAIT) == 1 && line[0] == 'x');
    assert(logged(NULL));
    statm = "4096 2560";
    reset_fixture(start + 8 * 60000, 251, 1, 250);
    run_main_loop();
    assert(samples == 9 && logged("RSS grew 2048 KiB to 10240 KiB"));
    assert(logged("slow status 250 ms") && logged(NULL));

    close(log_fd);
    assert(!unlink("log") && !fchdir(cwd) && !rmdir(dir) && !close(cwd));
    return 0;
}
