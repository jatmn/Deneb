/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include <assert.h>
#include <stdarg.h>

/* Exercise the production loop, including conflict handling, with a fake clock. */
#undef BACKEND_COMM_STUB
#define clock_gettime test_clock_gettime
#define fopen test_fopen
#define sysconf test_sysconf
/* Static musl ships syslog with openlog and closelog in the same object. */
#define syslog test_syslog
#define usleep test_usleep
#define DENEB_TOUCH_SOUND 1
#define main deneb_main
#include "../src/main.c"
#undef main
#undef usleep
#undef syslog
#undef sysconf
#undef fopen
#undef clock_gettime

static char *statm;
static unsigned samples, warnings;
static char last_warning[80];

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

void test_syslog(int level, const char *format, ...)
{
    assert(level == LOG_WARNING);
    va_list args;
    va_start(args, format);
    vsnprintf(last_warning, sizeof(last_warning), format, args);
    va_end(args);
    warnings++;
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
static int test_touch_fd = -1;
static int test_zmq_fd = -1;
static unsigned touch_services;

const screen_ops_t screen_status = {.name = "status.title"};
static printer_state_t panel;
static int chimes;
const printer_state_t *backend_get_state(void) { return &panel; }
int backend_print_start_allowed(void) { return panel.connected && !panel.has_error; }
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

const screen_ops_t screen_print_conflict = {0};
const screen_ops_t screen_notice = {.name = "notice.title"};
bool plate_screen_poll(const char *current) { (void)current; return false; }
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

int test_usleep(useconds_t usec)
{
    assert(usec > 0 && usec % 1000 == 0);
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
    return conflict_prompts ? "print_conflict.title" :
           notice_prompts ? "notice.title" : "status.title";
}

int print_conflict_has_pending(void)
{
    if (conflict_checks++ == 0) {
        assert(now_ms - start_ms == first_frame_ms + first_poll_cost_ms);
        return 0;
    }
    if (test_zmq_fd >= 0) {
        assert(now_ms - start_ms == 50);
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
    notice_waiting = false;
    prompt_evaluated = false;
}

int main(void)
{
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
     * Interrupted print, pending conflict, then a normal report. */
    test_touch_fd = pfd[1]; /* Idle while the status pipe is readable. */
    const char *reports[] = {"iz", "cz", "rz"};
    for (int i = 0; i < 3; ++i) {
        reset_fixture(6000, 1000, LV_NO_TIMER_READY, 0);
        panel.connected = false;
        startup_sound = true;
        chimes = 0;
        assert(write(pfd[1], reports[i], 2) == 2);
        run_main_loop();
        assert(!startup_sound && chimes == (i == 2));
        assert(notice_prompts == (i == 0) && conflict_prompts == (i == 1));
    }
    test_zmq_fd = -1;

    close(pfd[0]);
    close(pfd[1]);

    /* A completed poll can cross the tick wrap. Repeated calls inside a
     * minute do not log again or reread process memory. */
    assert(!warnings);
    samples = 0;
    uint64_t start = UINT32_MAX - 100;
    statm = "4096 1024 0 0 0 0 0\n";
    reset_fixture(start, 251, 1, 250);
    run_main_loop();
    assert(samples == 1 && warnings == 1 && !strcmp(last_warning, "slow status 250 ms"));
    reset_fixture(start + 300, 251, 1, 250);
    run_main_loop();
    assert(samples == 1 && warnings == 1);
    statm = "4096 1152 0 0 0 0 0\n";
    reset_fixture(start + 60000, 251, 1, 250);
    run_main_loop();
    assert(samples == 2 && warnings == 2 && !strcmp(last_warning, "slow status 250 ms"));

    /* Small increases accumulate. A bad sample or a dip must not reset
     * the baseline and turn a return to the previous level into growth. */
    char *values[] = {NULL, "invalid", "4096 1280", "4096 512", "4096 1280"};
    for (unsigned i = 0; i < 5; ++i) {
        statm = values[i];
        reset_fixture(start + (2 + i) * 60000, 1, 1, 0);
        run_main_loop();
        assert(samples == i + 3 && warnings == (i < 2 ? 2 : 3));
    }
    assert(!strcmp(last_warning, "RSS grew 1024 KiB to 5120 KiB"));
    return 0;
}
