/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "../../common/tests/fixture_host.h"
#include <linux/gpio.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdint.h>
#include <sys/ioctl.h>

static int setting, startup, boards, chips, claims, highs, releases, closed;
static bool claimed, measuring;
static bool pause_on_high;
static int drop, notes;
static int64_t onset[4], interval[4], width[4], last_edge;
static bool other_board, other_bank, busy, late, interrupted, high, pause_worker;
static int64_t now, first, pulse, second;
static sem_t entered, resume;
/* Line transitions while logging: even entries rise, odd entries fall.
 * Wait number lag_wait (counted from 1) wakes lag ns after its deadline. */
static bool logging;
static int edges, waits, lag_wait;
static int64_t edge_at[1024], lag;

int deneb_touch_sound_enabled(void)
{
    if (pause_worker) {
        EXPECT_AFTER(sem_post(&entered), !sem_wait(&resume));
    }
    return setting;
}

int deneb_startup_sound_enabled(void) { return startup; }

static int fake_open(const char *path, int flags, ...)
{
    assert(flags & O_CLOEXEC);
    if (!strcmp(path, "/tmp/deneb-startup-sound")) {
        assert(flags == (O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW));
        if (claimed) return -1;
        claimed = true;
        return 5;
    }
    if (!strcmp(path, "/proc/device-tree/compatible")) {
        ++boards;
        return 1;
    }
    assert(!strncmp(path, "/dev/gpiochip", 13) && (flags & O_NOFOLLOW));
    ++chips;
    return !strcmp(path, "/dev/gpiochip1") ? 3 : 2;
}

static ssize_t fake_read(int fd, void *buf, size_t n)
{
    assert(fd == 1 && n == sizeof("ultimaker,um2-connect"));
    memcpy(buf, "ultimaker,um2-connect", n);
    if (other_board) ((char *)buf)[n - 1] = 'X';
    return n;
}

static int fake_close(int fd)
{
    if (fd == 4) {
        assert(!high && closed < releases);
        ++closed;
    }
    return 0;
}

static int fake_ioctl(int fd, unsigned long op, void *data)
{
    if (op == GPIO_GET_CHIPINFO_IOCTL) {
        struct gpiochip_info *info = data;
        info->lines = 32;
        strcpy(info->label, fd == 3 && !other_bank ? "10000600.gpio-bank0" : "10000600.gpio-bank1");
        return 0;
    }
    if (op == GPIO_V2_GET_LINE_IOCTL) {
        FIXTURE_RESULT(struct gpio_v2_line_request *req, data, fd == 3 && req->num_lines == 1 && req->offsets[0] == 18);
        assert(req->config.flags == GPIO_V2_LINE_FLAG_OUTPUT && !req->config.num_attrs);
        ++claims;
        if (busy) return -1;
        req->fd = 4;
        return 0;
    }
    assert(fd == 4);
    if (op == GPIO_V2_LINE_SET_CONFIG_IOCTL) {
        assert(!high && ((struct gpio_v2_line_config *)data)->flags == GPIO_V2_LINE_FLAG_INPUT);
        ++releases;
        return 0;
    }
    assert(op == GPIO_V2_LINE_SET_VALUES_IOCTL);
    FIXTURE_RESULT(struct gpio_v2_line_values *v, data, v->mask == 1 && v->bits <= 1);
    if (logging && v->bits != high) {
        assert(edges < (int)(sizeof(edge_at) / sizeof(edge_at[0])));
        edge_at[edges++] = now;
    }
    if (measuring && v->bits) {
        if (!notes || now - last_edge > 1000000) {
            assert(notes < 4);
            onset[notes++] = now;
        } else {
            interval[notes - 1] = now - last_edge;
        }
        last_edge = now;
    } else if (measuring && high) {
        width[notes - 1] = now - last_edge;
        if (drop == 1) setting = 0;
        if (drop == 2) startup = 0;
    }
    if (v->bits) {
        assert(!high);
        if (!highs) first = now;
        if (highs == 1) second = now;
        ++highs;
        if (pause_on_high) {
            EXPECT_AFTER(sem_post(&entered), !sem_wait(&resume));
        }
    } else if (highs == 1 && high) pulse = now - first;
    high = v->bits;
    return 0;
}

static int fake_clock(clockid_t clock, struct timespec *ts)
{
    assert(clock == CLOCK_MONOTONIC);
    *ts = (struct timespec){now / 1000000000, now % 1000000000};
    return 0;
}

static int fake_wait(clockid_t clock, int flags, const struct timespec *ts, struct timespec *left)
{
    assert(clock == CLOCK_MONOTONIC && flags == TIMER_ABSTIME && !left);
    if (interrupted) return 1;
    int64_t until = ts->tv_sec * INT64_C(1000000000) + ts->tv_nsec;
    if (until > now) now = until;
    if (++waits == lag_wait) now += lag;
    if (late) now += 100000000;
    return 0;
}

/* Replace all I/O, including the board probe. Time advances only here. */
#define DENEB_STARTUP_SOUND 1
#define open fake_open
#define read fake_read
#define close fake_close
#define ioctl fake_ioctl
#define clock_gettime fake_clock
#define clock_nanosleep fake_wait
#include "../src/drivers/touch_sound.c"

static void check(touch_sound_t gesture, int period, int duty)
{
    highs = 0;
    EXPECT_AFTER(INPUT_STEP(now, 999999990, play(gesture)), second - first == period && pulse == period / duty);
    assert(now - first <= 80000000 && now - first > 79000000);
    assert(releases == closed && !high);
}

/* A slider cycle whose second rising edge wakes delay ns late. The first
 * rise after the late wake is at rise ns from the start. Every pulse must
 * rise before it falls, and every fall stays on the original schedule. */
static void check_late_wake(int64_t delay, int64_t rise, int pulses)
{
    const int64_t start = 999999990, period = 370370, on = period / 10;
    const int released = closed;
    edges = waits = 0;
    lag = delay;
    lag_wait = 2;
    logging = true;
    now = start;
    play(SOUND_SLIDER);
    logging = false;
    lag_wait = 0;
    assert(edges == 2 * pulses && !high && closed == released + 1 && releases == closed);
    assert(now - start <= 80000000 && edge_at[0] == start && edge_at[2] == start + rise);
    for (int i = 0; i < edges; i += 2) {
        FIXTURE_RESULT(int64_t k, (edge_at[i + 1] - start - on) / period, edge_at[i + 1] == start + k * period + on);
        assert(edge_at[i] >= start + k * period && edge_at[i] < edge_at[i + 1]);
        if (i > 2) assert(edge_at[i] == edge_at[i - 1] - on + period);
    }
    releases = closed = released;
}

static void check_startup(void)
{
    assert(touch_sound_claim_startup() && !touch_sound_claim_startup());
    for (int i = -1; i <= 0; ++i) {
        setting = i;
        startup = 1;
        play(SOUND_STARTUP);
        setting = 1;
        startup = i;
        play(SOUND_STARTUP);
    }
    assert(!boards);
    measuring = true;
    for (drop = 0; drop <= 2; ++drop) {
        startup = setting = 1;
        notes = highs = 0;
        now = 999999990;
        EXPECT_AFTER(play(SOUND_STARTUP), !high && releases == closed && closed == drop + 1);
        if (drop) {
            assert(notes == 1);
            continue;
        }
        assert(notes == 4 && now - first <= 264000000 && now - first > 263000000);
        const int offsets[] = {0, 60000000, 120000000, 184000000};
        const int periods[] = {416667, 333333, 370370, 250000};
        for (int i = 0; i < 4; ++i) {
            assert(onset[i] - first == offsets[i]);
            assert(interval[i] == periods[i] && width[i] == periods[i] / (i == 2 ? 10 : 2));
        }
    }
    measuring = false;
    startup = 1;
    highs = 0;
    interrupted = true;
    EXPECT_AFTER(play(SOUND_STARTUP), highs == 1 && !high && releases == closed && closed == 4);
    interrupted = false;
    boards = chips = claims = highs = releases = closed = setting = 0;
}

int main(void)
{
    check_startup();
    play(SOUND_TAP);
    EXPECT_AFTER(INPUT_STEP(setting, -1, play(SOUND_TAP)), !boards);
    setting = 1;
    EXPECT_AFTER(INPUT_STEP(other_board, true, play(SOUND_TAP)), boards == 1 && !chips);
    other_board = false;
    EXPECT_AFTER(INPUT_STEP(other_bank, true, play(SOUND_TAP)), chips == 3 && !claims);
    other_bank = false;
    EXPECT_AFTER(INPUT_STEP(busy, true, play(SOUND_TAP)), claims == 1 && !highs && !releases);
    busy = false;
    check(SOUND_TAP, 416667, 2);
    check(SOUND_SWIPE, 333333, 2);
    check(SOUND_SLIDER, 370370, 10);
    /* 216 slider periods fit in 80 ms. A wake before the falling edge
     * shortens that pulse; at or after it, the period is skipped; a missed
     * period is skipped too. Later pulses keep the original schedule. */
    check_late_wake(0, 370370, 216);
    check_late_wake(20000, 370370 + 20000, 216);
    check_late_wake(37037, 2 * 370370, 215);
    check_late_wake(50000, 2 * 370370, 215);
    check_late_wake(370370 + 10000, 3 * 370370, 214);
    check_late_wake(370370 + 50000, 3 * 370370, 214);
    highs = 0;
    EXPECT_AFTER(INPUT_STEP(late, true, play(SOUND_TAP)), highs == 1 && !high && closed == 4);
    late = false;
    EXPECT_AFTER(INPUT_STEP(interrupted, true, play(SOUND_TAP)), !high && closed == 5);

    interrupted = false;
    highs = 0;
    pause_worker = true;
    assert(!sem_init(&entered, 0, 0) && !sem_init(&resume, 0, 0));
    EXPECT_AFTER(touch_sound_start(), running && closed == 5);
    EXPECT_AFTER(touch_sound_submit(SOUND_TAP), !sem_wait(&entered));
    for (int i = 0; i < 100; ++i) touch_sound_submit(SOUND_SWIPE);
    sem_post(&resume);
    EXPECT_AFTER(touch_sound_stop(), !running && closed == 6 && second - first == 416667);
    /* Stop during the first pulse. The line must go low and be released. */
    pause_worker = false;
    pause_on_high = true;
    highs = 0;
    touch_sound_start();
    EXPECT_AFTER(touch_sound_submit(SOUND_STARTUP), !sem_wait(&entered));
    atomic_store(&stopping, 1);
    sem_post(&resume);
    EXPECT_AFTER(touch_sound_stop(), !running && !high && highs == 1 && closed == 7 && releases == closed);
    sem_destroy(&entered);
    sem_destroy(&resume);
    return 0;
}
