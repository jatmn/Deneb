/* SPDX-License-Identifier: MPL-2.0 */
/* A packet to the controller gets lost or damaged, and so may its resends. The
 * controller still takes every command once and in order, or the work ends. */
#include "fake_connect.h"

#include <setjmp.h>

static const char path[] = "lost.gcode";
static fake_connect_t f;
static deneb_print_service_t svc;
static char expected[8192]; /* every command of the work without any trouble */
static long long duration;  /* and how long it took */

/* The trouble, which is also the message of a test that fails. */
static struct {
    const char *work;
    unsigned packet, copies; /* see fake_connect_t */
    size_t byte;
    unsigned char bits;
    size_t flushed;
    const char *unheard; /* the answer to this command gets lost */
    long long takes;     /* the time for each G28 and M400 */
    int when;            /* the turn in which "happens" is called, or 0 */
    void (*happens)(void);
} trouble;
static unsigned first = 230; /* so the numbers begin again at zero in the work */
static int step = 10, turns;
static jmp_buf ended; /* where the work goes on after a fault */

/* No job waits. */
deneb_pending_job_file_state_t __wrap_deneb_pending_job_file_state_default(void)
{
    return DENEB_PENDING_JOB_ABSENT;
}

static void fail(int line, const char *what)
{
    fprintf(stderr, "line %d: %s (%s, packet %u, %u copies, byte %zu, bits %02x, flushed %zu, "
            "unheard %s, takes %lld, turn %d), state %d, %s\n", line, what, trouble.work,
            trouble.packet, trouble.copies, trouble.byte, trouble.bits, trouble.flushed,
            trouble.unheard ? trouble.unheard : "-", trouble.takes, trouble.when,
            (int)svc.status.state, svc.status.error.detail);
    abort();
}
#define CHECK(condition) do { if (!(condition)) fail(__LINE__, #condition); } while (0)

static void turn(void)
{
    fake_heat(&f);
    if (trouble.when && ++turns == trouble.when)
        trouble.happens();
    fake_turn(&f, &svc, step);
}

/* Only trouble that ends the work may lead to a fault. */
static void stop_at_fault(void)
{
    if (svc.status.state == DENEB_PRINT_STATE_ERROR) {
        CHECK(trouble.happens);
        longjmp(ended, 1);
    }
}

#define UNTIL(condition) do { \
    for (int turns_ = 0; !(condition); ++turns_) { \
        CHECK(turns_ < 100000); \
        stop_at_fault(); \
        turn(); \
    } \
} while (0)

static void request(const char *frame)
{
    char reply[256];
    stop_at_fault();
    CHECK(!fake_send(&svc, frame, reply, sizeof(reply)));
}

/* As main() starts it. The one before it has left the heaters on. */
static void start(void)
{
    fake_start(&f, &svc);
    f.next = first;
    f.target[FAKE_NOZZLE] = 210;
    f.target[FAKE_BED] = 60;
    f.hit = trouble.packet;
    f.copies = trouble.copies;
    f.hit_byte = trouble.byte;
    f.hit_bits = trouble.bits;
    f.flushed = trouble.flushed;
    f.bad = trouble.unheard;
    f.unheard = trouble.unheard != NULL;
    f.takes = trouble.takes;
    svc.startup_heat_off = true;
    svc.flow.unsynced = 1;
    svc.startup_status_probe_pending = svc.firmware_probe_pending = 1;
    turns = trouble.when; /* it only happens during the work */
    UNTIL(!svc.startup_heat_off);
    turns = 0;
}

static bool taken(const char *command)
{
    return fake_find(&f, 0, command) < f.count;
}

static void start_print(void)
{
    FILE *file = fopen(path, "w");
    assert(file);
    fputs("M190 S60\nM109 S210\nM82\nG92 E0\nG0 X20 Y20 Z0.3 F9000\nG1 X40 Y20 E1 F1500\n"
          "G1 X40 Y40 E2\nG1 X20 Y40 E3\nG1 X20 Y20 E4\nG0 X30 Y30 Z0.6 F9000\nG1 X50 Y30 E5\n", file);
    assert(!fclose(file));
    request("JOB<{\"file\":\"lost.gcode\"}");
}

static void print(void)
{
    start_print();
    UNTIL(svc.status.state == DENEB_PRINT_STATE_COMPLETE);
}

static void pause_print(void)
{
    start_print();
    UNTIL(taken("G1 X40 Y40 E2"));
    request("PAUSE<{}");
    UNTIL(svc.status.state == DENEB_PRINT_STATE_PAUSED);
    for (int i = 0; i < 20; ++i)
        turn();
    CHECK(trouble.happens || (f.at[FAKE_X] == 5 && f.at[FAKE_Y] == 10 && !f.target[FAKE_NOZZLE]));
    request("RESUME<{}");
    UNTIL(svc.status.state == DENEB_PRINT_STATE_COMPLETE);
}

static void stop_print(void)
{
    start_print();
    UNTIL(taken("G1 X40 Y40 E2"));
    request("ABORT<{}");
    UNTIL(svc.status.state == DENEB_PRINT_STATE_IDLE);
    CHECK(!f.target[FAKE_NOZZLE] && !f.target[FAKE_BED]);
}

static void move_by_hand(void)
{
    request("GCODE<[\"G91\",\"G1 Z-20 F600\",\"G1 X10 F6000\",\"G90\"]");
    UNTIL(!svc.gcode_queue_active);
}

static const struct {
    const char *name;
    void (*run)(void);
} works[] = {
    {"print", print}, {"pause", pause_print}, {"stop", stop_print}, {"manual move", move_by_hand},
};
enum { WORKS = sizeof(works) / sizeof(works[0]) };

static void write_log(char text[static sizeof(expected)])
{
    size_t used = 0;
    *text = '\0';
    for (size_t i = 0; i < f.count; ++i) {
        assert(used + strlen(f.log[i]) + 2 < sizeof(expected));
        used += (size_t)sprintf(text + used, "%s\n", f.log[i]);
    }
}

/* The last answers are in, and both sides have counted the same packets. */
static void run_work(size_t work)
{
    start();
    long long began = fake_now_ms;
    works[work].run();
    UNTIL(!deneb_flow_inflight(&svc.flow));
    CHECK(!svc.status.fault && svc.flow.next_sequence == f.next && !svc.flow.handling_resend);
    duration = fake_now_ms - began;
}

/* Learn what the work does without any trouble. */
static void learn(size_t work, unsigned *packets)
{
    const char *unheard = trouble.unheard;
    trouble.work = works[work].name;
    trouble.packet = trouble.copies = 0;
    trouble.flushed = 127;
    trouble.unheard = NULL;
    run_work(work);
    trouble.unheard = unheard;
    CHECK(!svc.flow.resend_count);
    write_log(expected);
    if (packets)
        *packets = f.packets;
    fake_stop(&f, &svc);
}

/* The same work with the same result: one resend for each copy that did not
 * arrive, and no long wait. Returns the size of the packet that was hit. */
static size_t check_work(size_t work)
{
    char text[sizeof(expected)];
    long long usual = duration;
    run_work(work);
    write_log(text);
    CHECK(!strcmp(text, expected) && !f.unheard);
    /* The very first request has a wrong number, so it goes out only once. */
    CHECK(!f.copies || trouble.packet == 1);
    CHECK(svc.flow.resend_count <= trouble.copies);
    CHECK(duration <= usual + (trouble.copies + 1) * 500 + trouble.takes);
    duration = usual;
    size_t size = f.hit_size;
    fake_stop(&f, &svc);
    return size;
}

/* One packet after the other is lost, or damaged in each of its bytes. */
static void test_every_packet(void)
{
    static const size_t flushed[] = {127, 0, 9};
    for (size_t work = 0; work < WORKS; ++work) {
        unsigned packets;
        learn(work, &packets);
        for (trouble.packet = 1; trouble.packet <= packets; ++trouble.packet) {
            trouble.bits = 0;
            trouble.copies = 1 + trouble.packet % 2;
            size_t size = check_work(work);
            for (trouble.byte = 0; trouble.byte < size; ++trouble.byte) {
                size_t mix = trouble.packet + trouble.byte;
                trouble.bits = mix % 2 ? 0x01 : 0x80;
                trouble.copies = 1 + mix / 2 % 2;
                trouble.flushed = flushed[mix % 3];
                (void)check_work(work);
            }
        }
    }
    trouble.packet = trouble.copies = 0;
    trouble.flushed = 127;
}

/* The answer gets lost. The controller has taken the command already. */
static void test_every_answer(void)
{
    static fake_connect_t usual;
    for (size_t work = 0; work < WORKS; ++work) {
        learn(work, NULL);
        usual = f;
        static const char *const polls[] = {"M105", "M114", "M115"};
        for (size_t i = 0; i < usual.count + 3; ++i) {
            trouble.unheard = i < 3 ? polls[i] : usual.log[i - 3];
            (void)check_work(work);
        }
        trouble.unheard = NULL;
    }
}

/* A long command is no loss: the controller gets a few requests, but nothing
 * again. What gets lost meanwhile is still found when it ends. */
static void test_long_commands(void)
{
    step = 50;
    trouble.takes = 25000;
    for (size_t work = 0; work < WORKS; ++work) {
        unsigned packets;
        learn(work, &packets);
        for (trouble.packet = 1; trouble.packet <= packets; trouble.packet += 3) {
            trouble.copies = 1 + trouble.packet % 2;
            (void)check_work(work);
        }
    }
    /* For 20 minutes its receive buffer cannot even hold the requests. Only a
     * print waits that long. */
    step = 250;
    trouble.takes = 1200000;
    trouble.packet = trouble.copies = 0;
    trouble.work = works[0].name;
    run_work(0);
    fake_stop(&f, &svc);
    trouble.takes = 0;
    step = 10;
}

/* The controller has taken a part of the work, the shutdown, and no more. */
static void check_ended(void)
{
    static const char shutdown[] = "M401\nM104 S0\nM140 S0\n";
    char text[sizeof(expected)];
    CHECK(svc.status.state == DENEB_PRINT_STATE_ERROR);
    for (int i = 0; i < 100; ++i)
        turn();
    write_log(text);
    size_t end = strlen(text), tail = sizeof(shutdown) - 1;
    CHECK(end >= tail && !strcmp(text + end - tail, shutdown));
    CHECK(!strncmp(text, expected, end - tail));
    CHECK(!f.target[FAKE_NOZZLE] && !f.target[FAKE_BED]);
}

/* A packet that never gets through ends the print after eight resends. */
static void test_limit(void)
{
    learn(0, NULL);
    trouble.happens = NULL;
    for (unsigned i = 0; i < 4; ++i) {
        const unsigned limit = DENEB_FLOW_RESEND_ATTEMPT_LIMIT;
        start();
        start_print();
        f.bad = "G1 X40 Y40 E2";
        f.copies = i < 2 ? limit : limit + 1;
        f.hit_byte = 6;
        f.hit_bits = i % 2 ? 0x04 : 0;
        for (int n = 0; n < 1000 && svc.status.state != DENEB_PRINT_STATE_ERROR; ++n)
            turn();
        CHECK(!f.copies && taken(f.bad) == (i < 2));
        CHECK((svc.status.state == DENEB_PRINT_STATE_COMPLETE) == (i < 2));
        if (i >= 2) {
            CHECK(!strcmp(svc.status.error.detail, "flow control sequence desync"));
            check_ended();
        }
        fake_stop(&f, &svc);
    }
}

/* Stop while a line of the print has not arrived. It may never go out again, so
 * nothing tells whether the controller took it, unless only the answer is lost. */
static void test_stop_after_loss(void)
{
    static const char line[] = "G1 X40 Y40 E2";
    enum { LOST, REFUSED, UNHEARD };
    learn(2, NULL);
    for (int what = LOST; what <= UNHEARD; ++what) {
        start();
        start_print();
        f.bad = line;
        f.copies = what != UNHEARD;
        f.hit_byte = 6;
        f.hit_bits = what == REFUSED ? 0x04 : 0;
        f.unheard = what == UNHEARD;
        UNTIL(!f.copies && !f.unheard);
        if (what == REFUSED)
            turn(); /* the service knows it, and is about to send the line again */
        CHECK(svc.flow.handling_resend == (what == REFUSED));
        request("ABORT<{}");
        while (svc.status.state == DENEB_PRINT_STATE_ABORTING)
            turn();
        CHECK(taken(line) == (what == UNHEARD));
        if (what == UNHEARD) {
            CHECK(svc.status.state == DENEB_PRINT_STATE_IDLE);
            CHECK(!f.target[FAKE_NOZZLE] && !f.target[FAKE_BED]);
        } else {
            CHECK(!strcmp(svc.status.error.detail, "cancelled motion resend refused"));
        }
        fake_stop(&f, &svc);
    }
}

static void lose_count(void)
{
    f.next = (f.next + 100) % 255;
}

/* One more command goes out, but the controller starts again before it reads
 * that. The numbers begin so that it then expects just this one. */
static int waiting;
static void restart(void)
{
    fake_now_ms += step;
    (void)deneb_print_service_poll_motion(&svc);
    (void)deneb_print_service_poll_job(&svc);
    waiting = deneb_flow_inflight(&svc.flow) ? (svc.flow.next_sequence + 254) % 255 : -1;
    fake_restart(&f);
}

/* The work goes until its end, or until the trouble that ends it. */
static bool ends_early(size_t work)
{
    volatile bool early = true;
    if (!setjmp(ended)) {
        start();
        works[work].run();
        UNTIL(!deneb_flow_inflight(&svc.flow));
        early = false;
    }
    return early;
}

/* The controller expects a number that no command has, or starts again. No
 * command of the work may follow. */
static void test_lost_count(void)
{
    void (*const happens[])(void) = {lose_count, restart};
    for (size_t i = 0; i < 2; ++i) {
        for (size_t work = 0; work < WORKS; ++work) {
            trouble.happens = NULL;
            trouble.when = 0;
            learn(work, NULL);
            trouble.happens = happens[i];
            int early = 0, zero = 0;
            for (trouble.when = 1;; ++trouble.when) {
                waiting = -1;
                bool end = ends_early(work);
                if (waiting > 0) {
                    fake_stop(&f, &svc);
                    first = (first + 255 - (unsigned)waiting) % 255;
                    end = ends_early(work);
                    CHECK(!waiting);
                    first = 230;
                    zero++;
                }
                bool all = turns < trouble.when;
                if (end)
                    check_ended();
                else
                    CHECK(all || !svc.job_active);
                early += end;
                fake_stop(&f, &svc);
                if (all)
                    break;
            }
            CHECK(early > 5 && (i == 0 || zero > 5));
        }
    }
    trouble.happens = NULL;
    trouble.when = 0;
}

int main(void)
{
    trouble.flushed = 127;
    test_every_packet();
    test_every_answer();
    test_long_commands();
    test_limit();
    test_stop_after_loss();
    test_lost_count();
    (void)remove(path);
    return 0;
}
