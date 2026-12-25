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
    long long takes;     /* the time for each G28, G92, M400 and M84 */
    unsigned mute;       /* the answer to this one, or a part of it, gets lost */
    int part;
    long long gap;       /* nothing gets through for so long */
    bool one_way;        /* or only no answer */
    int when;            /* the turn in which "happens" is called, or 0 */
    void (*happens)(void);
} trouble;
static unsigned first = 230; /* so the numbers begin again at zero in the work */
static int step = 10, turns;
static jmp_buf ended; /* where the work goes on after a fault */
/* All three commands of the heater shutdown and the request for its proof, and all
 * their repeats, under new numbers and as the same packets */
#define SHUTDOWN_PACKETS (4 * (1 + 2 * DENEB_FLOW_RESEND_ATTEMPT_LIMIT))
static long long full_until; /* the planner takes nothing before that, or 0 */
static size_t most;          /* packets that waited for an answer at once */
static unsigned unheard;     /* packets while the link was down */
static char waited[64];      /* the first command that had no answer meanwhile */
static long long cut_ms;     /* when that began, or 0 */

/* No job waits. */
deneb_pending_job_file_state_t __wrap_deneb_pending_job_file_state_default(void)
{
    return DENEB_PENDING_JOB_ABSENT;
}

static void fail(int line, const char *what)
{
    fprintf(stderr, "line %d: %s (%s, packet %u, %u copies, byte %zu, bits %02x, flushed %zu, "
            "takes %lld, mute %u/%d, gap %lld/%d, turn %d), state %d, %s\n", line, what, trouble.work,
            trouble.packet, trouble.copies, trouble.byte, trouble.bits, trouble.flushed,
            trouble.takes, trouble.mute, trouble.part, trouble.gap, trouble.one_way, trouble.when,
            (int)svc.status.state, svc.status.error.detail);
    abort();
}
#define CHECK(condition) do { if (!(condition)) fail(__LINE__, #condition); } while (0)

static void turn(void)
{
    fake_heat(&f);
    if (trouble.when && ++turns == trouble.when)
        trouble.happens();
    if (full_until && fake_now_ms >= full_until)
        f.moves = full_until = 0;
    unsigned packets = f.packets;
    const deneb_flow_slot_t *oldest = deneb_flow_oldest(&svc.flow);
    long long until = trouble.one_way ? f.quiet_until : f.down_until;
    /* The requests do not keep a controller hot when only its answers are lost. */
    CHECK(!trouble.one_way || !cut_ms || fake_now_ms < cut_ms + 370000 ||
          (!f.target[FAKE_NOZZLE] && !f.target[FAKE_BED]));
    if (fake_now_ms < until)
        snprintf(waited, sizeof(waited), "%s", oldest ? oldest->command : "");
    fake_turn(&f, &svc, fake_now_ms + 1000 < until ? 250 : step);
    if (fake_now_ms < f.down_until)
        unheard += f.packets - packets;
    if (deneb_flow_inflight(&svc.flow) > most)
        most = deneb_flow_inflight(&svc.flow);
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
static void begin(void)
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
    f.takes = trouble.takes;
    f.mute = trouble.mute;
    f.mute_part = trouble.part;
    svc.startup_heat_off = true;
    svc.flow.unsynced = 1;
    svc.startup_status_probe_pending = svc.firmware_probe_pending = 1;
    turns = trouble.when; /* it only happens during the work */
    most = unheard = 0;
    cut_ms = 0;
}

static void start(void)
{
    begin();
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

/* Learn what the work does without any trouble. Only the first request is refused. */
static void learn(size_t work, unsigned *packets)
{
    trouble.work = works[work].name;
    trouble.packet = trouble.copies = 0;
    trouble.flushed = 127;
    run_work(work);
    CHECK(!svc.flow.resend_count && svc.flow.reject_count == 1);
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
    CHECK(!strcmp(text, expected));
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
    trouble.packet = trouble.copies = trouble.bits = 0;
    trouble.byte = 0;
    trouble.flushed = 127;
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

/* The controller has taken a part of the work, the whole shutdown, and no more. If
 * some of the shutdown went out again, it has taken parts of it before as well. */
static bool shut_down(void)
{
    static const char *const shutdown[] = {"M401", "M104 S0", "M140 S0"};
    char text[sizeof(expected)];
    size_t rest = f.count, used = 0;
    for (int i = 2; i >= 0; --i)
        if (!rest || strcmp(f.log[--rest], shutdown[i]))
            return false;
    /* M401 goes out alone at first if the number is not known. */
    for (int more = 3 * svc.fault_shutdown_again + 1; more && rest; --more, --rest)
        if (strcmp(f.log[rest - 1], shutdown[0]) && (more == 1 ||
            (strcmp(f.log[rest - 1], shutdown[1]) && strcmp(f.log[rest - 1], shutdown[2]))))
            break;
    write_log(text);
    for (size_t i = 0; i < rest; ++i)
        used += strlen(f.log[i]) + 1;
    return !strncmp(text, expected, used) && !f.target[FAKE_NOZZLE] && !f.target[FAKE_BED];
}

static void check_ended(void)
{
    CHECK(svc.status.state == DENEB_PRINT_STATE_ERROR);
    for (int i = 0; i < 250; ++i)
        turn();
    CHECK(shut_down());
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
            check_ended();
        }
        fake_stop(&f, &svc);
    }
}

/* A line of the print is lost, and the controller has refused the fan command
 * behind it. The service ends the work before it can send the line again. The
 * shutdown takes the place of the lost line, which may not run any more. */
static void test_shutdown_after_loss(void)
{
    static const char line[] = "G1 X40 Y40 E2";
    /* The line is lost, and the refusal is damaged as well. Or its size or a character
     * is damaged, and the refusal of it. If that character is not allowed, the reason
     * does not name the number either. The shutdown then has the next one, which is
     * wrong, and only its own refusal tells the right one. */
    enum { STOP, FAULT, UNREADABLE, SIZE, CHARACTER, NOT_ALLOWED, ENDS };
    learn(0, NULL);
    for (int how = STOP; how < ENDS; ++how) {
        start();
        start_print();
        f.bad = line;
        f.copies = 1;
        f.hit_byte = how == SIZE ? 3 : 6;
        f.hit_bits = how == SIZE || how == NOT_ALLOWED ? 0x80 : how == CHARACTER ? 0x04 : 0;
        f.bent = how >= SIZE;
        UNTIL(!f.copies);
        if (how >= SIZE) {
            CHECK(!f.bent && f.target[FAKE_NOZZLE] == 210 && f.target[FAKE_BED] == 60);
            turn();
            CHECK(!strcmp(svc.status.error.detail, "flow control rejected response"));
            check_ended();
            CHECK(!taken(line) && svc.fault_shutdown_again == (how == NOT_ALLOWED));
            fake_stop(&f, &svc);
            continue;
        }
        f.bent = how == UNREADABLE;
        request("GCODE<[\"M106 S128\"]");
        fake_serve(&f);
        CHECK(!svc.flow.handling_resend && !f.bent);
        if (how == STOP)
            request("ABORT<{}");
        if (how == FAULT)
            fake_write(&f, "Error:HEATER_ERROR:0\n");
        while (svc.status.state != DENEB_PRINT_STATE_ERROR)
            turn();
        CHECK(!strcmp(svc.status.error.detail, how == STOP ? "cancelled motion resend refused" :
                                               how == FAULT ? "Error:HEATER_ERROR:0" :
                                                              "flow control rejected response"));
        check_ended();
        CHECK(!taken(line) && !taken("M106 S128"));
        fake_stop(&f, &svc);
    }
}

/* The controller reports a fault during a long command. The shutdown waits in its
 * receive buffer behind the requests, and it takes all of them when it is done. */
static void test_fault_in_long_command(void)
{
    static const int seconds[] = {1, 3, 10, 30, 60, 90, 200};
    learn(0, NULL);
    for (size_t i = 0; i < sizeof(seconds) / sizeof(seconds[0]); ++i) {
        trouble.takes = seconds[i] * 1000;
        start();
        start_print();
        UNTIL(f.busy_until);
        while (fake_now_ms < f.busy_until - 200)
            turn();
        fake_write(&f, "Error:HEATER_ERROR:0\n");
        while (f.busy_until)
            turn();
        check_ended();
        fake_stop(&f, &svc);
    }
    trouble.takes = 0;
}

/* The controller reports a fault. One command after the other from then on is
 * lost, or damaged in each of its bytes, and so may be the next copies of it. */
static void check_fault(void (*reach)(void))
{
    static const size_t flushed[] = {127, 0, 9};
    static const char *const commands[] = {"M401", "M104 S0", "M140 S0", "M105"};
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) {
        size_t size = 1;
        for (size_t hit = 0; hit <= size; ++hit) {
            size_t mix = i + hit;
            trouble.copies = 0;
            reach();
            trouble.work = f.bad = commands[i];
            f.copies = trouble.copies = 1 + (unsigned)(mix % 3);
            f.hit_byte = trouble.byte = hit ? hit - 1 : 0;
            f.hit_bits = trouble.bits = !hit ? 0 : mix % 2 ? 0x01 : 0x80;
            f.flushed = trouble.flushed = flushed[mix / 2 % 3];
            fake_write(&f, "Error:HEATER_ERROR:0\n");
            turn();
            check_ended();
            CHECK(!f.copies && !strcmp(svc.status.error.detail, "Error:HEATER_ERROR:0"));
            CHECK(svc.status.head_report_count && svc.status.bed_report_count);
            size = f.hit_size;
            fake_stop(&f, &svc);
        }
    }
    trouble.byte = trouble.bits = trouble.copies = 0;
    trouble.flushed = 127;
}

/* What the print has sent before the fault: all of it has arrived, or the last
 * line is lost or damaged. */
static const char last[] = "G1 X40 Y40 E2";
static int missing;
static void reach_line(void)
{
    start();
    start_print();
    f.bad = last;
    f.copies = missing != 0;
    f.hit_byte = 6;
    f.hit_bits = missing == 2 ? 0x04 : 0;
    UNTIL(missing ? !f.copies : taken(last));
}

/* The service has just started. It may not know the controller's number yet. */
static int early;
static void reach_start(void)
{
    begin();
    for (int i = 0; i < early; ++i)
        turn();
}

static void test_fault(void)
{
    learn(0, NULL);
    step = 50;
    for (missing = 0; missing < 3; ++missing)
        check_fault(reach_line);
    static const unsigned numbers[] = {0, 1, 2, 3, 230};
    for (size_t i = 0; i < sizeof(numbers) / sizeof(numbers[0]); ++i) {
        first = numbers[i];
        for (early = 0; early < 4; ++early)
            check_fault(reach_start);
    }
    first = 230;
    step = 10;
}

/* The controller is busy when the fault comes. It gets the shutdown a few times,
 * and then nothing that could restart its own timeout. */
static void test_fault_while_busy(void)
{
    learn(0, NULL);
    for (missing = 0; missing < 3; ++missing) {
        for (int minutes = 0; minutes <= 10; ++minutes) {
            step = 10;
            reach_line();
            fake_write(&f, "Error:HEATER_ERROR:0\n");
            f.busy_until = fake_now_ms + 100 + minutes * 60000;
            unsigned before = f.packets, sent = 0;
            turn();
            step = 50;
            for (int i = 0; i < minutes * 1200; ++i) {
                turn();
                if (i == 1300)
                    sent = f.packets;
            }
            CHECK(f.packets <= before + SHUTDOWN_PACKETS);
            CHECK(!sent || f.packets == sent);
            check_ended();
            CHECK(svc.status.head_report_count && svc.status.bed_report_count);
            fake_stop(&f, &svc);
        }
    }
    step = 10;
}

/* The answers take a while, and a line of the print is lost. At any moment of its
 * repeat the service ends the work. Late answers to older commands then have the
 * numbers of the shutdown. Only what the controller has taken counts. If the planner
 * is full and another command waits behind the line, the last answer can say that
 * there is no room, and no other one takes that back. */
static void test_shutdown_with_late_answers(void)
{
    static const int late[] = {30, 90, 200, 400, 1000};
    learn(0, NULL);
    for (int kind = 0; kind < 4; ++kind) {
        missing = 1 + kind % 2;
        for (size_t i = 0; i < sizeof(late) / sizeof(late[0]); ++i) {
            /* One moment in each wait before a repeat is enough. */
            for (int when = 0; when < 3 * late[i] + 700; when += DENEB_FLOW_RESEND_QUIET_MS) {
                trouble.when = 0;
                reach_line();
                f.late = late[i];
                if (kind >= 2) {
                    f.moves = 15;
                    f.flushed = 0;
                    request("GCODE<[\"M106 S128\"]");
                }
                for (int ms = 0; ms < when; ms += step)
                    turn();
                CHECK(svc.status.state != DENEB_PRINT_STATE_COMPLETE);
                svc.status.state = DENEB_PRINT_STATE_ERROR;
                for (int ms = 0; ms < 4000 + 8 * late[i]; ms += step)
                    turn();
                /* After a second M401 can be skipped, but not the other two. */
                CHECK(late[i] == 1000 || (kind < 2 ? shut_down() : !f.moves));
                CHECK(!f.target[FAKE_NOZZLE] && !f.target[FAKE_BED] && !f.stopped);
                CHECK(fake_now_ms - svc.status.head_report_ms < 2000);
                fake_stop(&f, &svc);
            }
        }
    }
}

/* The shutdown never arrives, or its proof, or the heater goes on again. After a few
 * repeats the service sends nothing more. The controller then stops itself. */
static void test_shutdown_gives_up(void)
{
    static const char *const never[] = {"M401", "M104 S0", "M140 S0", "M105", NULL};
    learn(0, NULL);
    for (size_t i = 0; i < 2 * sizeof(never) / sizeof(never[0]); ++i) {
        missing = 0;
        step = 50;
        reach_line();
        unsigned before = f.packets;
        f.bad = never[i / 2];
        f.copies = f.bad ? 1000000 : 0;
        f.hit_byte = i % 2 ? 5 : 0;
        f.hit_bits = i % 2 ? 0x04 : 0;
        svc.status.state = DENEB_PRINT_STATE_ERROR;
        long long began = fake_now_ms, last_one = 0;
        while (!f.stopped) {
            unsigned packets = f.packets;
            turn();
            if (f.packets != packets)
                last_one = fake_now_ms;
            if (!f.bad && !f.stopped)
                f.target[FAKE_NOZZLE] = 210;
            CHECK(fake_now_ms < began + 480000);
        }
        CHECK(last_one < began + 150000 && f.packets <= before + SHUTDOWN_PACKETS);
        CHECK(!f.target[FAKE_NOZZLE] && !f.target[FAKE_BED]);
        for (int k = 0; k < 2000; ++k)
            turn();
        CHECK(f.packets <= before + SHUTDOWN_PACKETS);
        fake_stop(&f, &svc);
    }
    step = 10;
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

static void nothing(void)
{
}

/* The answer to each command gets lost, or only the report in it, or only the
 * acknowledgement. The controller has taken the command already. Three reports are
 * needed and not asked for again, and without them the print ends: the position
 * before Pause moves the head, after it, and before Resume moves it back. Without
 * the last temperature the finish does not pull the filament back, and without the
 * last position it does not leave the part sideways. */
static void test_every_answer(void)
{
    static const char heaters_off[] = "M400\nM104 S0\nM140 S0\n";
    static const unsigned reports[WORKS][2] = {{0, 2}, {3, 2}};
    char text[sizeof(expected)];
    for (size_t work = 0; work < WORKS; ++work) {
        learn(work, NULL);
        const char *finish = strstr(expected, heaters_off);
        unsigned answers = f.taken;
        trouble.happens = nothing;
        for (int part = FAKE_ALL; part <= FAKE_ACK; ++part) {
            unsigned faults = 0, careful = 0;
            trouble.part = part;
            for (trouble.mute = 1; trouble.mute <= answers; ++trouble.mute) {
                long long began = fake_now_ms;
                bool end = ends_early(work);
                write_log(text);
                if (end) {
                    CHECK(strstr(svc.status.error.detail, "timed out"));
                    check_ended();
                    faults++;
                } else {
                    CHECK(fake_now_ms - began <= duration + 1500);
                    if (strcmp(text, expected)) {
                        CHECK(finish && !strncmp(text, expected, (size_t)(finish - expected) +
                                                                 sizeof(heaters_off) - 1));
                        careful++;
                    }
                }
                fake_stop(&f, &svc);
            }
            trouble.mute = 0;
            CHECK(faults == (part == FAKE_ACK ? 0 : reports[work][0]));
            CHECK(careful == (part == FAKE_ACK ? 0 : reports[work][1]));
        }
        trouble.part = FAKE_ALL;
        trouble.happens = NULL;
    }
}

static void cut(void)
{
    cut_ms = fake_now_ms;
    *(trouble.one_way ? &f.quiet_until : &f.down_until) = fake_now_ms + trouble.gap;
}

/* The link is down for a while. After a short gap the work goes on. The controller
 * stops after five minutes, and without a word nobody can tell. So the work ends
 * shortly before that, and nothing heats any more. Only a command that waits for
 * moves can take longer, so its limit is an hour. The service asks all the time, but
 * ever more seldom, and the requests leave places for other packets. */
static void test_silence(void)
{
    static const struct { long long gap; size_t works; bool goes_on, one_way; } gaps[] = {
        {5000, WORKS, true, false}, {100000, 1, true, false}, {299000, 1, false, false},
        {400000, WORKS, false, false}, {3600000, WORKS, false, false},
        {36000000, 1, false, false}, {4000000, WORKS, false, true},
    };
    char text[sizeof(expected)];
    for (size_t i = 0; i < sizeof(gaps) / sizeof(gaps[0]); ++i) {
        for (size_t work = 0; work < gaps[i].works; ++work) {
            trouble.happens = NULL;
            trouble.when = 0;
            learn(work, NULL);
            trouble.happens = cut;
            trouble.gap = gaps[i].gap;
            trouble.one_way = gaps[i].one_way;
            unsigned ends = 0, modes = 0;
            for (trouble.when = 1;; ++trouble.when) {
                bool end = ends_early(work), all = turns < trouble.when;
                long long gone = fake_now_ms - cut_ms;
                if (end) {
                    CHECK(!gaps[i].goes_on);
                    CHECK(gone <= (fake_waits(waited) ? 3600000 : 290000) + 1000);
                    ends++;
                    modes += !strcmp(waited, "G90") || !strcmp(waited, "M82");
                    while (fake_now_ms < cut_ms + 700000)
                        turn();
                    CHECK(!f.target[FAKE_NOZZLE] && !f.target[FAKE_BED]);
                }
                CHECK(unheard <= 20 + trouble.gap / 32000 + (end ? SHUTDOWN_PACKETS : 0));
                CHECK(most <= DENEB_PRINTSVC_STREAM_WINDOW + 3 + DENEB_FLOW_REQUEST_LIMIT);
                write_log(text);
                size_t size = strlen(text);
                if (end && size >= 21 && !strcmp(text + size - 21, "M401\nM104 S0\nM140 S0\n"))
                    text[size - 21] = '\0';
                CHECK(end ? !strncmp(text, expected, strlen(text)) :
                            !strcmp(text, expected) && !f.stopped);
                fake_stop(&f, &svc);
                if (all)
                    break;
            }
            CHECK(gaps[i].goes_on ? !ends : ends > 5 && (work || modes));
        }
    }
    trouble.one_way = false;
    trouble.happens = NULL;
    trouble.when = 0;
}

/* No answer arrives after a start, or only refusals. The controller does not take a
 * copy of the first request, so its five minutes still end. A refusal tells the
 * service the number, and it switches the heaters off itself. */
static void test_start_without_answers(void)
{
    static const unsigned numbers[] = {0, 1, 230};
    step = 100;
    for (size_t i = 0; i < 2 * sizeof(numbers) / sizeof(numbers[0]); ++i) {
        bool refusals = i % 2;
        first = numbers[i / 2];
        begin();
        f.unheard = refusals ? 1000000 : 0;
        f.quiet_until = refusals ? 0 : fake_now_ms + 36000000;
        long long began = fake_now_ms;
        while (f.target[FAKE_NOZZLE] || f.target[FAKE_BED]) {
            CHECK(fake_now_ms <= began + (refusals ? 2000 : 302000));
            turn();
        }
        CHECK(f.stopped == !refusals && (refusals || f.taken <= 1));
        fake_stop(&f, &svc);
    }
    first = 230;
    step = 10;
}

/* The controller is busy and takes a request late. It refuses the copy of it, and
 * that refusal is damaged. Nothing waits any more, so nothing has to go out again. */
static void test_damaged_refusal_of_copy(void)
{
    learn(0, NULL);
    for (int idle = 0; idle < 2; ++idle) {
        char text[sizeof(expected)];
        if (idle) {
            start();
            UNTIL(!deneb_flow_inflight(&svc.flow));
        } else {
            first = 0;
            begin();
        }
        f.busy_until = fake_now_ms + (idle ? 150000 : 400);
        f.bent = 1;
        while (f.busy_until || f.bent)
            turn();
        turn();
        UNTIL(!svc.startup_heat_off);
        print();
        write_log(text);
        CHECK(!strcmp(text, expected));
        fake_stop(&f, &svc);
        first = 230;
    }
}

/* The same without any work. It starts again as soon as the link is back, and a
 * print that began meanwhile ends. */
static void test_silence_when_idle(void)
{
    learn(0, NULL);
    for (int early_print = 0; early_print < 2; ++early_print) {
        char text[sizeof(expected)];
        start();
        UNTIL(!deneb_flow_inflight(&svc.flow));
        f.current[FAKE_NOZZLE] = f.current[FAKE_BED] = 24;
        trouble.gap = 36000000;
        cut();
        if (early_print) {
            start_print();
            while (svc.status.state != DENEB_PRINT_STATE_ERROR)
                turn();
            CHECK(fake_now_ms - cut_ms < 300000);
            fake_stop(&f, &svc);
            continue;
        }
        while (fake_now_ms < f.down_until + 33000)
            turn();
        CHECK(svc.status.state == DENEB_PRINT_STATE_IDLE);
        CHECK(svc.status.head_report_ms > f.down_until && unheard <= 1200);
        CHECK(most <= DENEB_PRINTSVC_STREAM_WINDOW + 3 + DENEB_FLOW_REQUEST_LIMIT);
        print();
        write_log(text);
        CHECK(!strcmp(text, expected));
        fake_stop(&f, &svc);
    }
}

/* The planner is full for two seconds. The controller says only once that it has
 * room again, and that gets lost. */
static void fill(void)
{
    f.moves = 15;
    full_until = fake_now_ms + 2000;
}

static void test_full_planner(void)
{
    char text[sizeof(expected)];
    for (size_t work = 0; work < WORKS; ++work) {
        trouble.happens = NULL;
        trouble.when = 0;
        learn(work, NULL);
        trouble.happens = fill;
        do {
            trouble.when++;
            CHECK(!ends_early(work));
            write_log(text);
            CHECK(!strcmp(text, expected));
            fake_stop(&f, &svc);
        } while (turns >= trouble.when);
    }
    trouble.happens = NULL;
    trouble.when = 0;
}

/* The controller does not take the first request after a start of the service or
 * its own, or it does not answer. No work may begin that would wait for it. */
static void test_unknown_number(void)
{
    static const char *const works_[] = {"JOB<{\"file\":\"lost.gcode\"}", "GCODE<[\"G28\"]",
                                         "GCODE<[\"G91\",\"G1 X10 F6000\"]",
                                         "GCODE<[\"M104 S200\"]"};
    learn(0, NULL);
    for (int i = 0; i < 4; ++i) {
        bool silent = i % 2, controller = i / 2;
        char reply[256], text[sizeof(expected)];
        trouble.work = silent ? "silent" : "refused";
        begin();
        if (controller) {
            UNTIL(!svc.startup_heat_off && !deneb_flow_inflight(&svc.flow));
            fake_restart(&f);
        }
        f.current[FAKE_NOZZLE] = f.current[FAKE_BED] = 24;
        f.target[FAKE_NOZZLE] = f.target[FAKE_BED] = 0;
        f.bad = "M105";
        f.copies = silent ? 0 : 1000000;
        f.hit_byte = 6;
        f.hit_bits = 0x04;
        f.down_until = silent ? fake_now_ms + 600000 : 0;
        for (long long end = fake_now_ms + 599000; fake_now_ms < end;) {
            turn();
            for (size_t k = 0; k < sizeof(works_) / sizeof(works_[0]); ++k) {
                CHECK(fake_send(&svc, works_[k], reply, sizeof(reply)) == -1);
                CHECK(strstr(reply, controller ? "controller is starting, try again" :
                                                 "switching off heaters after a restart"));
            }
            CHECK(!deneb_print_service_has_active_work(&svc));
            CHECK(svc.status.state != DENEB_PRINT_STATE_ERROR);
        }
        f.copies = 0;
        for (long long end = fake_now_ms + 6000; fake_now_ms < end;)
            turn();
        print();
        write_log(text);
        CHECK(!strcmp(text, expected));
        fake_stop(&f, &svc);
    }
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
    test_long_commands();
    test_limit();
    test_stop_after_loss();
    test_shutdown_after_loss();
    test_fault_in_long_command();
    test_every_answer();
    test_silence();
    test_silence_when_idle();
    test_start_without_answers();
    test_damaged_refusal_of_copy();
    test_full_planner();
    test_unknown_number();
    test_fault();
    test_fault_while_busy();
    test_shutdown_with_late_answers();
    test_shutdown_gives_up();
    test_lost_count();
    (void)remove(path);
    return 0;
}
