/* SPDX-License-Identifier: MPL-2.0 */
/* A stand-in for the Connect controller at the other end of the service's
 * serial link. It follows the modes, the position, the fed filament and the
 * heater targets that its commands set, and answers every packet.
 * The test owns the clock: link with -Wl,--wrap=clock_gettime. */
#ifndef DENEB_TESTS_FAKE_CONNECT_H
#define DENEB_TESTS_FAKE_CONNECT_H

#include "crc.h"
#include "ipc_zmq.h"
#include "service.h"

#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

enum { FAKE_X, FAKE_Y, FAKE_Z, FAKE_E, FAKE_NOZZLE = 0, FAKE_BED };

typedef struct {
    int fd;
    unsigned char in[2048];
    size_t len;
    char log[1024][64]; /* every command except the periodic probes */
    size_t count;
    double pos[4];                    /* logical, as M114 reports it */
    double offset[3];                 /* M206, added at each homing */
    unsigned swept; /* homings that moved the head before the plate was down */
    double at[3], least[3], most[3];  /* where the head and the plate are */
    double fed;                       /* filament pushed through the feeder */
    double feed, seconds;             /* the last F, and the time in G0 and G1 */
    bool relative, relative_e, homed[3];
    double target[2], current[2];
    double idle_loss; /* what a hot nozzle without a target cools in M400 or G28 */
    double motor_e;   /* E as the motor has counted it */
    double last_e;    /* the last E move, and how much of it M401 drops */
    double cut;
    double speed, flow; /* M220 and M221, as the difference from 100 % */
    bool hide_position;
    unsigned next;    /* the packet number that it takes */
    const char *bad;  /* the only command that the next two are about, or NULL */
    unsigned lost;    /* so many packets never arrive */
    unsigned unheard; /* so many answers never arrive */
    unsigned moves;   /* so many of the 15 places in the planner are taken */
    unsigned garbled; /* so many reports of an unexpected number are unreadable */
} fake_connect_t;

static long long fake_now_ms = 100000;

int __real_clock_gettime(clockid_t clock, struct timespec *now);
int __wrap_clock_gettime(clockid_t clock, struct timespec *now)
{
    if (clock != CLOCK_MONOTONIC)
        return __real_clock_gettime(clock, now);
    *now = (struct timespec){.tv_sec = fake_now_ms / 1000,
                             .tv_nsec = fake_now_ms % 1000 * 1000000};
    return 0;
}

/* Connect reads exponents too, but no hexadecimal numbers. */
static double fake_number(const char *text)
{
    char decimal[256];
    snprintf(decimal, sizeof(decimal), "%.*s", (int)strcspn(text, "xX"), text);
    return strtod(decimal, NULL);
}

static bool fake_word(const char *line, char letter, double *value)
{
    const char *p = strchr(line + 1, letter);
    if (!p)
        return false;
    *value = fake_number(p + 1);
    return true;
}

static void fake_run(fake_connect_t *f, const char *line, char *report, size_t size)
{
    static const double home[] = {0, 220, 207};
    /* Like Connect: the first G, or else the first M, wherever it stands. */
    const char *word = strchr(line, 'G') ? strchr(line, 'G') : strchr(line, 'M');
    char letter = word ? *word : '\0';
    /* It reads G as a whole number, and M as any number that it then cuts to
     * 16 bits. */
    long code = letter == 'G' ? strtol(word + 1, NULL, 10) : 0;
    double value = letter == 'M' ? fake_number(word + 1) : 0;
    if (letter == 'M' && value < 0x1p31)
        code = (long)value & 0xffff;
    *report = '\0';
    if ((!strncmp(line, "G28", 3) || !strcmp(line, "M400")) && !f->target[FAKE_NOZZLE] &&
        f->current[FAKE_NOZZLE] > 100)
        f->current[FAKE_NOZZLE] -= f->idle_loss;
    if ((letter == 'M' && code == 400) || (letter == 'G' && (code == 28 || code == 92)))
        f->last_e = 0; /* they wait until the moves have ended */
    if (letter == 'G' && code <= 1) {
        double from[4];
        memcpy(from, f->pos, sizeof(from));
        if (fake_word(line, 'F', &value) && value > 0)
            f->feed = value;
        for (int i = FAKE_X; i <= FAKE_E; ++i) {
            if (!fake_word(line, "XYZE"[i], &value))
                continue;
            if (f->relative || (i == FAKE_E && f->relative_e))
                value += f->pos[i];
            if (i == FAKE_E && f->current[FAKE_NOZZLE] >= 170) {
                f->last_e = (value - f->pos[i]) * (100 + f->flow) / 100;
                f->fed += f->last_e;
                f->motor_e += f->last_e;
            }
            if (i < FAKE_E) {
                f->at[i] += value - f->pos[i];
                f->least[i] = fmin(f->least[i], f->at[i]);
                f->most[i] = fmax(f->most[i], f->at[i]);
            }
            f->pos[i] = value;
        }
        /* The feed rate counts along the axes, or for the filament alone. */
        double way = hypot(hypot(f->pos[0] - from[0], f->pos[1] - from[1]), f->pos[2] - from[2]);
        f->seconds += (way > 0 ? way : fabs(f->pos[3] - from[3])) * 60 / f->feed;
    } else if (letter == 'G' && code == 28) {
        /* Z goes first if it is named. Without a letter all three start together. */
        bool all = !strpbrk(line, "XYZ");
        f->swept += !strchr(line, 'Z') && f->at[FAKE_Z] < home[FAKE_Z];
        for (int i = FAKE_X; i <= FAKE_Z; ++i)
            if (all || strchr(line, "XYZ"[i])) {
                /* A number after the letter names the end of the axis. */
                f->at[i] = home[i];
                f->pos[i] = f->offset[i] +
                    (fake_word(line, "XYZ"[i], &value) && (long)value ? value : home[i]);
                f->homed[i] = true;
            }
        f->motor_e = f->pos[FAKE_E]; /* and it counts from the planned E */
    } else if (letter == 'G' && code == 92) {
        for (int i = FAKE_X; i <= FAKE_E; ++i)
            if (fake_word(line, "XYZE"[i], &value))
                f->pos[i] = value;
        if (fake_word(line, 'E', &value))
            f->motor_e = value;
    } else if (letter == 'G' && (code == 90 || code == 91)) {
        f->relative = code == 91;
    } else if (letter == 'M' && (code == 82 || code == 83)) {
        f->relative_e = code == 83;
    } else if (letter == 'M' && code == 206) {
        for (int i = FAKE_X; i <= FAKE_Z; ++i)
            (void)fake_word(line, "XYZ"[i], &f->offset[i]);
    } else if (letter == 'M' && (code == 104 || code == 140)) {
        /* There is one nozzle. */
        if (code == 140 || !fake_word(line, 'T', &value) || value < 1)
            (void)fake_word(line, 'S', &f->target[code == 140]);
    } else if (letter == 'M' && (code == 220 || code == 221)) {
        if (fake_word(line, 'S', &value))
            *(code == 220 ? &f->speed : &f->flow) = value - 100;
    } else if (letter == 'M' && code == 401) {
        /* Moves end where they are, and E is then what the motor has done. */
        double cut = copysign(fmin(f->cut, fabs(f->last_e)), f->last_e);
        f->fed -= cut;
        f->pos[FAKE_E] = f->motor_e -= cut;
        f->moves = 0;
    } else if (letter == 'M' && (code == 18 || code == 84)) {
        for (int i = FAKE_X; i <= FAKE_Z; ++i)
            if (!strpbrk(line + 1, "XYZE") || strchr(line + 1, "XYZ"[i]))
                f->homed[i] = false;
    } else if (letter == 'M' && code == 105) {
        snprintf(report, size, "T0:%.1f/%.1f@%d B%.1f/%.1f@%d\n", f->current[0],
                 f->target[0], f->target[0] > 0, f->current[1], f->target[1],
                 f->target[1] > 0);
    } else if (letter == 'M' && code == 114 && !f->hide_position) {
        snprintf(report, size, "X:%.2fY:%.2fZ:%.2fE:%.2f\n", f->pos[0], f->pos[1],
                 f->pos[2], f->pos[3]);
    }
}

static bool fake_loses(const fake_connect_t *f, unsigned *count, const char *line)
{
    if (!*count || (f->bad && strcmp(line, f->bad)))
        return false;
    --*count;
    return true;
}

static void fake_answer(fake_connect_t *f, const char *report, char code, unsigned number)
{
    char reply[8], line[176];
    snprintf(reply, sizeof(reply), "%c%02X%02X", code, number, 15 - f->moves);
    snprintf(line, sizeof(line), "%s%s%02X\n", report, reply,
             deneb_crc8((const unsigned char *)reply, 5));
    assert(write(f->fd, line, strlen(line)) == (ssize_t)strlen(line));
}

static void fake_packet(fake_connect_t *f, unsigned number, const char *line)
{
    char report[128];
    if (fake_loses(f, &f->lost, line))
        return;
    if (number != f->next) {
        snprintf(report, sizeof(report), "ProtoError:Sequence number is unexpected "
                 "(received, expected): %u,%u\n", number, f->next);
        if (f->garbled) {
            f->garbled--;
            *strchr(report, ':') = '?';
        }
        fake_answer(f, report, 'r', f->next);
        return;
    }
    f->next = (f->next + 1) % 255;
    if (strcmp(line, "M105") && strcmp(line, "M114") && strcmp(line, "M115")) {
        assert(f->count < sizeof(f->log) / sizeof(f->log[0]));
        snprintf(f->log[f->count++], sizeof(f->log[0]), "%.63s", line);
    }
    fake_run(f, line, report, sizeof(report));
    if (!fake_loses(f, &f->unheard, line))
        fake_answer(f, report, 'o', number);
}

/* Take whole packets from the wire, act on them and answer each one. */
static void fake_serve(fake_connect_t *f)
{
    ssize_t n;
    while ((n = read(f->fd, f->in + f->len, sizeof(f->in) - f->len)) > 0) {
        f->len += (size_t)n;
        for (;;) {
            /* A resend starts with two more start bytes. */
            size_t extra = 0;
            while (f->len > extra + 2 && f->in[extra + 2] == 0xff)
                extra++;
            f->len -= extra;
            memmove(f->in, f->in + extra, f->len);
            if (f->len < 6 || f->len < (size_t)f->in[3] + 6)
                break;
            size_t size = f->in[3];
            char line[256];
            assert(f->in[0] == 0xff && f->in[1] == 0xff);
            memcpy(line, f->in + 4, size);
            line[size] = '\0';
            fake_packet(f, f->in[2], line);
            f->len -= size + 6;
            memmove(f->in, f->in + size + 6, f->len);
        }
    }
    assert(n < 0 && errno == EAGAIN);
}

static void fake_start(fake_connect_t *f, deneb_print_service_t *svc)
{
    int wire[2];
    *f = (fake_connect_t){.current = {24, 24}, .feed = 1500};
    deneb_print_service_init(svc);
    assert(!socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, wire));
    svc->serial.fd = wire[0];
    svc->serial_ready = 1;
    f->fd = wire[1];
}

static void fake_stop(fake_connect_t *f, deneb_print_service_t *svc)
{
    deneb_print_service_close(svc);
    close(f->fd);
}

/* It starts again, which it reports, and calls the place where it stands 0. */
static void fake_restart(fake_connect_t *f)
{
    static const char started[] = "echo:Marlin started\n";
    memset(f->pos, 0, sizeof(f->pos));
    memset(f->offset, 0, sizeof(f->offset));
    memset(f->homed, 0, sizeof(f->homed));
    f->relative = f->relative_e = false;
    assert(write(f->fd, started, sizeof(started) - 1) == sizeof(started) - 1);
}

/* One turn of the main loop, then the controller's answers. */
static void fake_turn(fake_connect_t *f, deneb_print_service_t *svc, long long ms)
{
    fake_now_ms += ms;
    (void)deneb_print_service_poll_motion(svc);
    (void)deneb_print_service_poll_job(svc);
    fake_serve(f);
}

/* Heaters that work: the readings reach their targets at once. */
static void fake_heat(fake_connect_t *f)
{
    for (int i = 0; i < 2; ++i)
        if (f->target[i] > 0)
            f->current[i] = f->target[i];
}

static size_t fake_find(const fake_connect_t *f, size_t from, const char *command)
{
    while (from < f->count && strcmp(f->log[from], command))
        ++from;
    return from;
}

static int fake_send(deneb_print_service_t *svc, const char *frame, char *reply, size_t size)
{
    return deneb_printsvc_ipc_handle_frame(svc, frame, reply, size);
}

#endif
