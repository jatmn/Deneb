/* SPDX-License-Identifier: MPL-2.0 */
/* A stand-in for the Connect controller at the other end of the service's
 * serial link. It follows the modes, the position, the fed filament and the
 * heater targets that its commands set. It reads the wire byte by byte, and
 * answers and refuses packets like the published firmware.
 * The test owns the clock: link with -Wl,--wrap=clock_gettime. */
#ifndef DENEB_TESTS_FAKE_CONNECT_H
#define DENEB_TESTS_FAKE_CONNECT_H

#include "../../common/tests/fixture_file.h"
#include "service_fixture.h"

#include <ctype.h>
#include <math.h>

enum { FAKE_X, FAKE_Y, FAKE_Z, FAKE_E, FAKE_NOZZLE = 0, FAKE_BED };

typedef fake_command_t fake_log_t[1024];

typedef struct {
    int fd;
    unsigned char wire[2048]; /* from the service, until a packet is complete */
    size_t wired;
    unsigned char in[2048]; /* what has arrived and is not read yet */
    size_t len, read;
    unsigned char packet[128];
    size_t got;
    fake_log_t log; /* every command except the periodic probes */
    size_t count;
    double pos[4];                    /* logical, as M114 reports it */
    double goal[3], steps[3];         /* where the motors go, and what they have counted */
    double slack;     /* so much of X and Y is left out as too short a move */
    long long travel, arrives; /* how long each move takes, and when the last one ends */
    bool moving;
    bool no_count;    /* M114 does not report the steps */
    unsigned reports, bad_report; /* this one and the next but one have wrong steps, or 0 */
    unsigned lose_report, lose_reports; /* so many get lost from this one on, but not their "ok" */
    size_t cut_report; /* only so many characters of each, or 0 */
    char damaged;      /* the steps of this axis are not a number in any of them, or 0 */
    double offset[3];                 /* M206, added at each homing */
    unsigned swept; /* homings that moved the head before the plate was down */
    double at[3], least[3], most[3];  /* where the head and the plate are */
    double fed;                       /* filament pushed through the feeder */
    double feeder_limit; /* last M203 E accepted on this link */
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
    size_t flushed;   /* so many bytes behind each refused one are gone */
    long long takes, busy_until; /* how long each command waits for the moves */
    long long each; /* and how long every other one takes */
    char held[160];   /* the answer that waits for that */
    const char *bad;  /* the only command that the trouble is about, or NULL */
    unsigned lost;    /* so many packets never arrive */
    unsigned packets; /* so many were on the wire, each resend included */
    unsigned hit;     /* the one that gets damaged, by that count, or 0 for "bad" */
    unsigned copies;  /* so many of it, the resends included */
    unsigned hit_number;
    size_t hit_byte, hit_size;
    unsigned char hit_bits; /* these change, or without any the packet is lost */
    unsigned unheard; /* so many answers never arrive */
    unsigned moves;   /* so many of the 15 places in the planner are taken */
    unsigned garbled; /* so many reasons for a refusal are unreadable */
    unsigned bent;    /* and so many refusals themselves */
    unsigned taken;   /* so many commands, the periodic probes included */
    unsigned mute;    /* the answer to this one gets lost, by that count */
    enum { FAKE_ALL, FAKE_REPORT, FAKE_ACK } mute_part; /* or only a part of it */
    long long down_until; /* until then nothing arrives on either side */
    long long quiet_until; /* and until then none of its answers */
    long long late;        /* so long do its answers take */
    struct { long long due; char text[160]; } way[128]; /* those that are on their way */
    size_t on_way;
    long long heard_ms;   /* when it had the last command */
    bool stopped;         /* itself, as when it had none for too long while it was hot */
} fake_connect_t;

static long long fake_now_ms = 100000;

WRAP_RESPONSE(int, clock_gettime, (clockid_t clock, struct timespec *now),
    clock == CLOCK_MONOTONIC ? reply_clock_ms(now, fake_now_ms) : __real_clock_gettime(clock, now))

/* Connect reads exponents too, but no hexadecimal numbers. */
FIXTURE_PROBE(double fake_number(const char *text),
    strtod(fixture_text(256, "%.*s", (int)strcspn(text, "xX"), text), NULL))

static bool fake_word(const char *line, char letter, double *value)
{
    const char *p = strchr(line + 1, letter);
    if (!p)
        return false;
    DRIVE_VALUE(*value, fake_number(p + 1), return true);
}

FIXTURE_SEQUENCE(void fake_arrive(fake_connect_t *f), f && isfinite(f->slack),
    f->moving = false,
    for (int i = FAKE_X; i <= FAKE_Z; ++i)
        f->steps[i] = f->goal[i] + (i == FAKE_X ? f->slack : i == FAKE_Y ? -f->slack : 0))

/* It stops itself. The moves in the planner still end. */
FIXTURE_ACTION(void fake_halt(fake_connect_t *f), f,
    STEP_WHEN(f->moving, fake_arrive(f));
    f->stopped = true;
    f->target[FAKE_NOZZLE] = f->target[FAKE_BED] = 0)

/* From then on it moves nothing and does not say so. Only the position follows the
 * commands. G28 does not find the end of an axis, and leaves it at 0. */
FIXTURE_SEQUENCE(void fake_ignore(fake_connect_t *f, const char *line, long code), f && f->stopped && line && *line,
    double value,
    for (int i = FAKE_X; i <= FAKE_E; ++i) {
        if (code == 28 && i < FAKE_E && (!strpbrk(line, "XYZ") || strchr(line, "XYZ"[i])))
            f->pos[i] = f->steps[i] = 0;
        else if (code <= 1 && fake_word(line, "XYZE"[i], &value))
            f->pos[i] = value + (f->relative || (i == FAKE_E && f->relative_e) ? f->pos[i] : 0);
    })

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
    SAMPLE_WHEN(letter == 'M' && value < 0x1p31, code, (long)value & 0xffff);
    *report = '\0';
    if ((!strncmp(line, "G28", 3) || !strcmp(line, "M400")) && !f->target[FAKE_NOZZLE] &&
        f->current[FAKE_NOZZLE] > 100)
        f->current[FAKE_NOZZLE] -= f->idle_loss;
    if (f->stopped && letter == 'G' && (code <= 1 || code == 28)) {
        fake_ignore(f, line, code);
        return;
    }
    SAMPLE_WHEN((letter == 'M' && code == 400) || (letter == 'G' && (code == 28 || code == 92)), f->last_e, 0); /* they wait until the moves have ended */
    if (letter == 'G' && code <= 1) {
        double from[4];
        memcpy(from, f->pos, sizeof(from));
        SAMPLE_WHEN(fake_word(line, 'F', &value) && value > 0, f->feed, value);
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
                SAMPLE_FIELDS(*f, least[i], fmin(f->least[i], f->at[i]), most[i], fmax(f->most[i], f->at[i]));
            }
            f->pos[i] = value;
        }
        /* The feed rate counts along the axes, or for the filament alone. */
        double way = hypot(hypot(f->pos[0] - from[0], f->pos[1] - from[1]), f->pos[2] - from[2]);
        f->seconds += (way > 0 ? way : fabs(f->pos[3] - from[3])) * 60 / f->feed;
        if (way > 0) {
            SAMPLE_FIELDS(*f, arrives, (f->moving ? f->arrives : fake_now_ms) + f->travel, moving, true);
            memcpy(f->goal, f->pos, sizeof(f->goal));
        }
    } else if (letter == 'G' && (code == 2 || code == 3) && !strpbrk(line, "IJ")) {
        for (int i = FAKE_X; i <= FAKE_Y; ++i) /* it skips this arc, but reports its end */
            (void)fake_word(line, "XY"[i], &f->pos[i]);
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
        memcpy(f->goal, f->pos, sizeof(f->goal));
    } else if (letter == 'G' && code == 92) {
        for (int i = FAKE_X; i <= FAKE_E; ++i)
            SAMPLE_WHEN(fake_word(line, "XYZE"[i], &value), f->pos[i], value);
        SAMPLE_WHEN(fake_word(line, 'E', &value), f->motor_e, value);
        if (strpbrk(line, "XYZ"))
            memcpy(f->goal, f->pos, sizeof(f->goal));
    } else if (letter == 'G' && (code == 90 || code == 91)) {
        f->relative = code == 91;
    } else if (letter == 'M' && (code == 82 || code == 83)) {
        f->relative_e = code == 83;
    } else if (letter == 'M' && code == 206) {
        RUN_SLICE(int, i, f->offset, FAKE_X, FAKE_Z + 1, (void)fake_word(line, "XYZ"[i], &f->offset[i]));
    } else if (letter == 'M' && (code == 104 || code == 140)) {
        /* There is one nozzle. */
        if (code == 140 || !fake_word(line, 'T', &value) || value < 1)
            (void)fake_word(line, 'S', &f->target[code == 140]);
    } else if (letter == 'M' && (code == 220 || code == 221)) {
        SAMPLE_WHEN(fake_word(line, 'S', &value), *(code == 220 ? &f->speed : &f->flow), value - 100);
    } else if (letter == 'M' && code == 401) {
        /* Moves end where they are, and E is then what the motor has done. */
        double cut = copysign(fmin(f->cut, fabs(f->last_e)), f->last_e);
        f->fed -= cut;
        f->pos[FAKE_E] = f->motor_e -= cut;
        f->moves = 0;
        if (f->stopped)
            memcpy(f->pos, f->steps, sizeof(f->steps));
        memcpy(f->goal, f->pos, sizeof(f->goal));
        fake_arrive(f);
    } else if (letter == 'M' && (code == 18 || code == 84)) {
        for (int i = FAKE_X; i <= FAKE_Z; ++i)
            SAMPLE_WHEN(!strpbrk(line + 1, "XYZE") || strchr(line + 1, "XYZ"[i]), f->homed[i], false);
    } else if (letter == 'M' && code == 105) {
        checked_text(report, size, "T0:%.1f/%.1f@%d B%.1f/%.1f@%d\n", f->current[0],
                 f->target[0], f->target[0] > 0, f->current[1], f->target[1],
                 f->target[1] > 0);
    } else if (letter == 'M' && code == 114 && !f->hide_position) {
        unsigned this = ++f->reports;
        if (this >= f->lose_report && this - f->lose_report < f->lose_reports)
            return;
        bool wrong = f->bad_report && (this == f->bad_report || this == f->bad_report + 2);
        char count[128] = "";
        if (!f->no_count)
            fixture_format(count, " count X:%.2fY:%.2fZ:%.2f",
                           f->damaged == 'X' ? NAN : f->steps[0] + (wrong ? 10 : 0),
                           f->damaged == 'Y' ? NAN : f->steps[1],
                           f->damaged == 'Z' ? NAN : f->steps[2]);
        checked_text(report, size, "X:%.2fY:%.2fZ:%.2fE:%.2f%s\n", f->pos[0], f->pos[1], f->pos[2], f->pos[3], count);
        if (f->cut_report && f->cut_report < strlen(report) - 1)
            memcpy(report + f->cut_report, "\n", 2);
    }
}

FIXTURE_MEASUREMENT(bool fake_loses(const fake_connect_t *f, unsigned *count, const char *line),
    bool lost = *count && (!f->bad || !strcmp(line, f->bad)),
    ADVANCE_WHEN(lost, *count, -1),
    lost)

FIXTURE_ACTION(void fake_write(fake_connect_t *f, const char *text), f && text && f->fd >= 0,
    if (fake_now_ms < f->down_until || fake_now_ms < f->quiet_until)
        return;
    if (f->late) {
        CHECK_THEN(f->on_way < sizeof(f->way) / sizeof(f->way[0]), f->way[f->on_way].due = fake_now_ms + f->late);
        DRIVE_TEXT(f->way[f->on_way++].text, text, return);
    }
    controller_report(f->fd, text))

FIXTURE_SEQUENCE(void fake_answer(fake_connect_t *f, const char *report, char code, unsigned number),
    f && report && number <= 255 && f->moves <= 15,
    char reply[8],
    char line[160];
    fixture_format(reply, "%c%02X%02X", code, number,
                          15 - (f->moves ? f->moves : f->moving));
    unsigned check = deneb_crc8((const unsigned char *)reply, 5);
    STEP_WHEN(code == 'r' && f->bent, ADVANCE_THEN(f->bent, -1, check ^= 1));
    fixture_format(line, "%s\n%s%02X\n", report, reply, check);
    if (code == 'o' && f->mute && f->taken == f->mute) {
        char *ack = line + strlen(report);
        if (f->mute_part == FAKE_REPORT)
            memmove(line, ack, strlen(ack) + 1);
        else
            *(f->mute_part == FAKE_ACK ? ack : line) = '\0';
    }
    if (f->busy_until)
        memcpy(f->held, line, sizeof(line));
    else
        fake_write(f, line))

/* It refuses a packet as soon as it can, and with it all that has arrived. */
FIXTURE_SEQUENCE(void fake_refuse(fake_connect_t *f, const char *reason, unsigned a, unsigned b),
    f && reason && f->read <= f->len,
    char report[128],
    fixture_format(report, "\nProtoError:%s%u%s\n", reason, a, b < 256 ? fixture_text(5, ",%u", b) : "");
    STEP_WHEN(f->garbled, ADVANCE_THEN(f->garbled, -1, *strchr(report, ':') = '?'));
    f->got = 0;
    f->read += f->flushed < f->len - f->read ? f->flushed : f->len - f->read;
    fake_answer(f, report, 'r', f->next))

/* These are only done when all moves before them are. */
FIXTURE_PROBE(bool fake_waits(const char *line),
    !strncmp(line, "G28", 3) || !strncmp(line, "G92", 3) || !strcmp(line, "M400") ||
    !strcmp(line, "M84"))

FIXTURE_SEQUENCE(void fake_take(fake_connect_t *f, const char *line), f && line && *line && f->next < 255,
    char report[128],
    unsigned number = f->next;
    f->next = (f->next + 1) % 255;
    COUNT_EVENT(f->taken, f->heard_ms = fake_now_ms);
    REQUIRE_BEFORE_IF(strcmp(line, "M105") && strcmp(line, "M114") && strcmp(line, "M115"),
        f->count < sizeof(f->log) / sizeof(f->log[0]), fixture_format(f->log[f->count++], "%s", line));
    if (!strncmp(line, "M203", 4))
        (void)fake_word(line, 'E', &f->feeder_limit);
    bool slow = fake_waits(line);
    STEP_WHEN(slow && f->moving, fake_arrive(f));
    fake_run(f, line, TEXT_BUFFER(report));
    STEP_WHEN(slow && !f->stopped, fake_arrive(f));
    SAMPLE_WHEN(slow ? f->takes : f->each, f->busy_until, fake_now_ms + (slow ? f->takes : f->each));
    *f->held = '\0';
    STEP_WHEN(!fake_loses(f, &f->unheard, line), fake_answer(f, report, 'o', number)))

FIXTURE_SEQUENCE(void fake_byte(fake_connect_t *f, unsigned char byte), f && f->got < sizeof(f->packet),
    size_t size = f->got > 3 ? f->packet[3] : 0,
    if (f->got < 2) {
        f->got = byte == 0xff ? f->got + 1 : 0;
        return;
    }
    if (f->got == 2) {
        if (byte == 0xff)
            return; /* a resend starts with more of them */
        if (byte != f->next) {
            fake_refuse(f, "Sequence number is unexpected (received, expected): ", byte, f->next);
            return;
        }
    } else if (f->got < 4 + size && byte == 0xff) {
        f->got = 1; /* the next packet starts here */
        return;
    } else if (f->got == 3 && (!byte || byte > FAKE_MAX_PAYLOAD)) {
        fake_refuse(f, "Payload size is too big for packet with sequence number: ", f->next, 256);
        return;
    } else if (f->got > 3 && f->got < 4 + size && (byte < 32 || byte > 126)) {
        fake_refuse(f, "Payload byte not in acceptable (ASCII) range at position #",
                    (unsigned)f->got - 4, 256);
        return;
    }
    f->packet[f->got++] = byte;
    if (f->got < 5 || f->got < f->packet[3] + 6u)
        return;
    size = f->packet[3];
    unsigned check = f->packet[size + 4] << 8 | f->packet[size + 5];
    if (deneb_crc16_ccitt(f->packet + 2, size + 2) != check) {
        fake_refuse(f, "Checksum mismatch for packet with sequence number: ", f->next, 256);
        return;
    }
    SAMPLE_FIELDS(*f, packet[size + 4], '\0', got, 0);
    fake_take(f, (const char *)f->packet + 4))

/* Carry the packets of the service to it, except for what gets lost. */
FIXTURE_SEQUENCE(void fake_carry(fake_connect_t *f), f && f->fd >= 0 && f->wired < sizeof(f->wire),
    size_t n,
    while ((n = controller_read(f->fd, f->wire + f->wired, sizeof(f->wire) - f->wired))) {
        f->wired += n;
        for (;;) {
            size_t start = 0;
            while (start < f->wired && f->wire[start] == 0xff)
                start++;
            if (f->wired < start + 2 || f->wired < start + f->wire[start + 1] + 4u)
                break;
            size_t size = f->wire[start + 1], all = start + size + 4;
            unsigned char *packet = FIXTURE_REPLY(start >= 2, f->wire + start - 2);
            char line[256];
            COPY_RECORD(line, packet + 4, size, '\0');
            bool lost = fake_loses(f, &f->lost, line);
            f->packets++;
            bool hit = !f->hit ? f->bad && !strcmp(line, f->bad) :
                f->packets == f->hit || (f->packets > f->hit && packet[2] == f->hit_number);
            if (hit && f->copies) {
                ADVANCE_THEN(f->copies, -1, SAMPLE_FIELDS(*f, hit_number, packet[2], hit_size, size + 6));
                lost |= !f->hit_bits;
                packet[f->hit_byte % (size + 6)] ^= f->hit_bits;
            }
            size_t kept = fake_now_ms < f->down_until ? 0 : lost ? start - 2 : all;
            CHECK_THEN(f->len + kept <= sizeof(f->in), memcpy(f->in + f->len, f->wire, kept));
            f->len += kept;
            f->wired -= all;
            memmove(f->wire, f->wire + all, f->wired);
        }
    })

/* Like the published firmware: with a hot nozzle or plate and no command for five
 * minutes it switches both heaters off and moves nothing any more. It reports that
 * only once, and still acknowledges every command. */
FIXTURE_ACTION(void fake_watch(fake_connect_t *f), f && f->fd >= 0,
    if (f->stopped || fake_now_ms - f->heard_ms < 300000 ||
        (f->current[FAKE_NOZZLE] <= 50 && f->current[FAKE_BED] <= 50))
        return;
    fake_halt(f);
    fake_write(f, "\nError:SERIAL_INPUT_TIMEOUT: No commands received over time. Safety shutdown\n"))

/* It reads and acts on one packet after the other. While a command keeps it
 * busy, its receive buffer takes 127 bytes and drops the rest. */
FIXTURE_SEQUENCE(void fake_serve(fake_connect_t *f), f && f->read <= f->len && f->len <= sizeof(f->in),
    STEP_WHEN(f->moving && fake_now_ms >= f->arrives, fake_arrive(f)),
    while (f->on_way && fake_now_ms >= f->way[0].due) {
        CHECK_THEN(*f->way[0].text, controller_report(f->fd, f->way[0].text));
        memmove(f->way, f->way + 1, --f->on_way * sizeof(f->way[0]));
    }
    fake_carry(f);
    for (;;) {
        if (f->busy_until && fake_now_ms < f->busy_until)
            break;
        DRIVE_WHEN(f->busy_until, f->busy_until, 0, DRIVE_VALUE(f->heard_ms, fake_now_ms, fake_write(f, f->held)));
        if (f->read == f->len)
            break;
        fake_byte(f, f->in[f->read++]);
    }
    f->len -= f->read;
    memmove(f->in, f->in + f->read, f->len);
    DRIVE_VALUE(f->read, 0, SAMPLE_WHEN(f->busy_until && f->len > 127, f->len, 127));
    STEP_WHEN(!f->busy_until, fake_watch(f)))

/* It starts again, which it reports, and calls the place where it stands 0. What
 * was on its way is gone, and the numbers begin again. */
FIXTURE_SEQUENCE(void fake_restart(fake_connect_t *f), f && f->fd >= 0,
    static const char started[] = "echo:Marlin started\n",
    while (controller_read(f->fd, f->wire, sizeof(f->wire))) {
    }
    DRIVE_VALUE(f->wired, 0, memset(f->pos, 0, sizeof(f->pos)));
    memset(f->goal, 0, sizeof(f->goal));
    memset(f->steps, 0, sizeof(f->steps));
    memset(f->offset, 0, sizeof(f->offset));
    memset(f->homed, 0, sizeof(f->homed));
    f->relative = f->relative_e = f->stopped = f->moving = false;
    f->heard_ms = fake_now_ms;
    f->len = f->got = f->next = f->moves = 0;
    f->busy_until = 0;
    DRIVE_VALUE(f->target[FAKE_NOZZLE], f->target[FAKE_BED] = 0, fake_write(f, started)))

/* Heaters that work: the readings reach their targets at once. */
FIXTURE_ACTION(void fake_heat(fake_connect_t *f), f,
    for (int i = 0; i < 2; ++i)
        SAMPLE_WHEN(f->target[i] > 0 && !f->stopped, f->current[i], f->target[i]))

/* A single service and peer own the link for each scenario. Never replace
 * a running pair, even when a simulated fault interrupted the last turn. */
static fake_connect_t f = {.fd = -1};
static deneb_print_service_t svc;

FIXTURE_PROBE(bool fake_link_open(void), f.fd >= 0 && f.fd != svc.serial.fd)

FIXTURE_ACTION(void fake_send_ok(const char *frame), fake_link_open() && frame,
    assert(!send_ipc_frame(&svc, frame)))

/* Use the same payload and transition code that the touchscreen reads. */
FIXTURE_SEQUENCE(void fake_observe(deneb_backend_status_state_t *state, deneb_status_transition_t *change),
    fake_link_open() && state,
    deneb_backend_status_state_t before = *state,
    FIXTURE_OUTPUT(char frame[2048], STATUS_PAYLOAD(&svc.status, frame) > 0);
    assert(!deneb_status_state_apply_json(state, &before, frame, NULL, 0, NULL, 1));
    EXPECT_WHEN(change, !deneb_status_state_transition_from_pair(change, &before, state)))

/* What UCI reports about material left in the nozzle. Empty means the
 * selected material counts as loaded. */
#define FAKE_UNREADABLE "unreadable"
FIXTURE_SEQUENCE(void fake_settings(const char *older), older,
    put_format("uci", "w", "#!/bin/sh\n[ \"$2\" != show ] || echo \""
                           DENEB_PROFILE_NOZZLE_MATERIAL_KEY "='%s'\"\nexit %d\n",
               older, !strcmp(older, FAKE_UNREADABLE)),
    assert(!chmod("uci", 0700)))

FIXTURE_MEASUREMENT(size_t fake_find(size_t from, const char *command),
    assert(command && from <= f.count && f.count <= sizeof(f.log) / sizeof(*f.log)),
    while (from < f.count && strcmp(f.log[from], command))
        ++from,
    from)

FIXTURE_PROBE(bool fake_sent(const char *command), fake_find(0, command) < f.count)

FIXTURE_PROBE(inline bool fake_heaters_off(void), !f.target[FAKE_NOZZLE] && !f.target[FAKE_BED])

FIXTURE_READING(inline const char *fake_last(void),
    assert(f.count && f.count <= sizeof(f.log) / sizeof(*f.log)),
    f.log[f.count - 1])

FIXTURE_SEQUENCE(void fake_start(void), f.fd == -1,
    int fd,
    f = (fake_connect_t){.current = {24, 24}, .feed = 1500, .feeder_limit = 45,
                         .flushed = 127, .heard_ms = fake_now_ms};
    deneb_print_service_init(&svc);
    f.fd = open_controller_peer(&fd);
    attach_controller(&svc, fd))

/* Keep the material command format and its payload bound in one place. */
FIXTURE_READING(inline const char *material_frame(char frame[static 176], const char *action, int target, int previous),
    FIXTURE_OUTPUT(char payload[160], !deneb_material_payload(TEXT_BUFFER(payload), action, target, previous,
                                                            deneb_manual_request_now())),
    checked_text(frame, 176, "MACRO<%s", payload))

/* A restart or a broken wire can interrupt a turn between the service
 * polls and the controller reading the next packet. */
FIXTURE_SEQUENCE(void fake_poll(long long ms), ms >= 0,
    AFTER_DELAY(fake_now_ms, ms, (void)deneb_print_service_poll_motion(&svc)),
    (void)deneb_print_service_poll_job(&svc))

FIXTURE_SEQUENCE(void fake_turn(long long ms), fake_link_open(),
    fake_poll(ms),
    fake_serve(&f))

FIXTURE_ACTION(void fake_stop(void), fake_link_open(), close_controller_pair(&svc, &f.fd))

/* A replay owns one service and peer until its block ends, including on
 * continue. Keep explicit stops when switching peers within one replay. */
FIXTURE_ACTION(inline void release_fake_peer(const int *peer), *peer == f.fd, fake_stop())

#define FAKE_SESSION(setup) \
    setup; \
    const int fake_peer __attribute__((cleanup(release_fake_peer))) = FIXTURE_REPLY(fake_link_open(), f.fd)

#ifdef FAKE_WORK_FILE
/* Packet loss and silent stops interrupt the same job controls. Each test
 * supplies its own requests, fault boundary, turn and UNTIL policy. */
#include <setjmp.h>
static const char *job;
static jmp_buf ended; /* where the work goes on after a fault */

static void turn(void);
static void request(const char *frame);
static void stop_at_fault(void);
static void fail(const char *file, int line, const char *what);
#define CHECK(condition) do { if (!(condition)) fail(__FILE__, __LINE__, #condition); } while (0)

static fake_log_t expected; /* every command of the work without any trouble */
static size_t expected_count;

/* Each run starts with zeroed rows, written once in packet order. */
FIXTURE_PROBE(bool same_prefix(size_t count),
    count <= expected_count && count <= f.count && !memcmp(expected, f.log, count * sizeof(*expected)))

FIXTURE_PROBE(bool same_work(void), f.count == expected_count && same_prefix(f.count))

#define PREHEAT "M190 S60\nM109 S210\n"
#define APPROACH "G0 X20 Y20 Z0.3 F9000\n"
#define WORK_OPENING PREHEAT "M82\nG92 E0\n" APPROACH "G1 X40 Y20 E1 F1500\nG1 X40 Y40 E2\nG1 X20 Y40 E3\n"

/* Keep the installed job for every replay and for failure reports. */
FIXTURE_SEQUENCE(void install_job(const char *text), text && *text,
    put(FAKE_WORK_FILE, text),
    job = text)

FIXTURE_ACTION(void start_print(void), job, request(fixture_text(64, "JOB<{\"file\":\"%s\"}", FAKE_WORK_FILE)))

FIXTURE_SEQUENCE(void print(void), fake_link_open(),
    start_print(),
    UNTIL(svc.status.state == DENEB_PRINT_STATE_COMPLETE))

FIXTURE_SEQUENCE(void print_to_move(void), fake_link_open(),
    start_print(),
    UNTIL(fake_sent("G1 X40 Y40 E2")))

static void pause_at_move(bool stop_before_park)
{
    print_to_move();
    STEP_WHEN(stop_before_park, fake_halt(&f));
    request("PAUSE<{}");
    UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
}

FIXTURE_SEQUENCE(void resume_print(void), fake_link_open(),
    request("RESUME<{}"),
    UNTIL(svc.status.state == DENEB_PRINT_STATE_COMPLETE))
#endif

#if defined(FAKE_EMPTY_QUEUE) || defined(FAKE_WORK_FILE)
/* No pending job can interfere with CHECK_COLD in these scenarios. */
WRAP_RESPONSE(deneb_pending_job_file_state_t, deneb_pending_job_file_state_default,
              (void), DENEB_PENDING_JOB_ABSENT)
#endif

#endif
