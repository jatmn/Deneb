/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "touch_sound.h"
#include "admin_settings.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/gpio.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

/* The MT7628 GPIO banks have independent character devices. Never use
 * a global sysfs pin number or assume chip enumeration order. */
static int request_buzzer(void)
{
    static const char compatible[] = "ultimaker,um2-connect";
    char board[sizeof(compatible)];
    int fd = open("/proc/device-tree/compatible", O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    ssize_t n = read(fd, board, sizeof(board));
    close(fd);
    if (n != sizeof(board) || memcmp(board, compatible, sizeof(board))) return -1;

    char path[] = "/dev/gpiochip0";
    for (char i = '0'; i <= '2'; ++i) {
        path[sizeof(path) - 2] = i;
        int chip = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
        if (chip < 0) continue;
        struct gpiochip_info info = {0};
        if (!ioctl(chip, GPIO_GET_CHIPINFO_IOCTL, &info) && info.lines == 32 &&
            !strcmp(info.label, "10000600.gpio-bank0")) {
            /* Exclusive request, initially low. No PWM or pinmux changes. */
            struct gpio_v2_line_request req = {
                .offsets = {18}, .num_lines = 1, .consumer = "deneb-touch",
                .config.flags = GPIO_V2_LINE_FLAG_OUTPUT
            };
            int rc = ioctl(chip, GPIO_V2_GET_LINE_IOCTL, &req);
            close(chip);
            return rc ? -1 : req.fd;
        }
        close(chip);
    }
    return -1;
}

static int64_t now_ns(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts)) return -1;
    return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static int wait_until(int64_t ns)
{
    struct timespec ts = {.tv_sec = ns / 1000000000, .tv_nsec = ns % 1000000000};
    return clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
}

static int drive(int fd, int high)
{
    struct gpio_v2_line_values v = {.mask = 1, .bits = high};
    return ioctl(fd, GPIO_V2_LINE_SET_VALUES_IOCTL, &v);
}

static pthread_t worker;
static sem_t ready;
static bool running;
static atomic_int pending, stopping;

bool touch_sound_claim_startup(void)
{
#ifdef DENEB_STARTUP_SOUND
    /* procd reuses argv on respawn. /tmp lasts for this boot only. */
    int fd = open("/tmp/deneb-startup-sound", O_CREAT | O_EXCL | O_WRONLY |
                  O_NOFOLLOW | O_CLOEXEC, 0600);
    return fd >= 0 && !close(fd);
#else
    return false;
#endif
}

static bool startup_enabled(void)
{
#ifdef DENEB_STARTUP_SOUND
    return !atomic_load(&stopping) && deneb_startup_sound_enabled() == 1;
#else
    return false;
#endif
}

/* Absolute times keep delays out of later pulses and notes. A late wake
 * at or past a pulse's falling edge skips to the next period start. */
static int note(int fd, int64_t start, int period, int duty, int ms, bool startup)
{
    int high = period / duty;
    int64_t end = start + ms * 1000000;
    for (int64_t at = start; at + high <= end; at += period) {
        if ((startup && atomic_load(&stopping)) || (at != start && wait_until(at))) return -1;
        int64_t now = now_ns();
        if (now < 0 || now >= end) return -1;
        if (now >= at + high) {
            at += (now - at) / period * period;
            continue;
        }
        if (drive(fd, 1) || wait_until(at + high) || drive(fd, 0)) return -1;
    }
    return 0;
}

static void play(touch_sound_t gesture)
{
    bool startup = gesture == SOUND_STARTUP;
    if (deneb_touch_sound_enabled() != 1 || (startup && !startup_enabled())) return;
    int fd = request_buzzer();
    if (fd < 0) return;
    int64_t start = now_ns();
    if (start >= 0 && startup) {
        /* A rising third, a softer passing note and a high answer. */
        static const struct { int offset_ms, period, duty, length_ms; } tune[] = {
            {0, 416667, 2, 48}, {60, 333333, 2, 48},
            {120, 370370, 10, 40}, {184, 250000, 2, 80}
        };
        for (size_t i = 0; i < sizeof(tune) / sizeof(tune[0]); ++i) {
            int64_t at = start + tune[i].offset_ms * 1000000;
            if (i && (wait_until(at) || !startup_enabled() || deneb_touch_sound_enabled() != 1))
                break;
            if (note(fd, at, tune[i].period, tune[i].duty, tune[i].length_ms, true))
                break;
        }
    } else if (start >= 0) {
        /* Preferred variants 4, 5 and 6 from the board test. */
        int period = gesture == SOUND_TAP ? 416667 : gesture == SOUND_SWIPE ? 333333 : 370370;
        note(fd, start, period, gesture == SOUND_SLIDER ? 10 : 2, 80, false);
    }
    drive(fd, 0);
    struct gpio_v2_line_config input = {.flags = GPIO_V2_LINE_FLAG_INPUT};
    ioctl(fd, GPIO_V2_LINE_SET_CONFIG_IOCTL, &input);
    close(fd);
}

static void *sound_worker(void *unused)
{
    (void)unused;
    for (;;) {
        if (sem_wait(&ready)) {
            if (errno == EINTR) continue;
            break;
        }
        if (atomic_load(&stopping)) break;
        play(atomic_load(&pending));
        atomic_store(&pending, 0);
    }
    return NULL;
}

void touch_sound_start(void)
{
    if (running || sem_init(&ready, 0, 0)) return;
    atomic_store(&stopping, 0);
    atomic_store(&pending, 0);
    running = !pthread_create(&worker, NULL, sound_worker, NULL);
    if (!running) sem_destroy(&ready);
}

void touch_sound_submit(touch_sound_t gesture)
{
    int empty = 0;
    if (running && atomic_compare_exchange_strong(&pending, &empty, gesture))
        sem_post(&ready);
}

void touch_sound_stop(void)
{
    if (!running) return;
    atomic_store(&stopping, 1);
    sem_post(&ready);
    pthread_join(worker, NULL);
    sem_destroy(&ready);
    running = false;
}
