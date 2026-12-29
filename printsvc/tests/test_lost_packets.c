/* SPDX-License-Identifier: MPL-2.0 */
/* A packet to the controller gets lost or damaged, and so may its resends. The
 * controller still takes every command once and in order, or the work ends. */
#define FAKE_EMPTY_QUEUE
#define FAKE_WORK_FILE "lost.gcode"
#define UNTIL(condition) \
    POLL_UNTIL(100000, condition, (stop_at_fault(), turn()), fail(__FILE__, __LINE__, "timeout: " #condition))
#include "fake_connect.h"
#include "../../common/tests/fixture_fd.h"

static fake_log_t expected; /* every command of the work without any trouble */
static size_t expected_count;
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
/* All three commands of the heater shutdown and the request for its proof, and all
 * their repeats, under new numbers and as the same packets */
#define SHUTDOWN_PACKETS (4 * (1 + 2 * DENEB_FLOW_RESEND_ATTEMPT_LIMIT))
static long long full_until; /* the planner takes nothing before that, or 0 */
static size_t most;          /* packets that waited for an answer at once */
static unsigned unheard;     /* packets while the link was down */
static char waited[DENEB_PRINTSVC_MAX_GCODE_LINE]; /* the first command that had no answer meanwhile */
static long long cut_ms;     /* when that began, or 0 */

static void fail(const char *file, int line, const char *what)
{
    fprintf(stderr, "%s:%d: %s (%s, packet %u, %u copies, byte %zu, bits %02x, flushed %zu, "
            "takes %lld, mute %u/%d, gap %lld/%d, turn %d), state %d, %s\n", file, line, what, trouble.work,
            trouble.packet, trouble.copies, trouble.byte, trouble.bits, trouble.flushed,
            trouble.takes, trouble.mute, trouble.part, trouble.gap, trouble.one_way, trouble.when,
            (int)svc.status.state, svc.status.error.detail);
    abort();
}

FIXTURE_SEQUENCE(void turn(void), step > 0 && fake_link_open(),
    fake_heat(&f),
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
        fixture_format(waited, "%s", oldest ? oldest->command : "");
    fake_turn(fake_now_ms + 1000 < until ? 250 : step);
    ADVANCE_WHEN(fake_now_ms < f.down_until, unheard, f.packets - packets);
    SAMPLE_WHEN(deneb_flow_inflight(&svc.flow) > most, most, deneb_flow_inflight(&svc.flow)))

/* A muted reply or a timed interruption can end the work. */
static void stop_at_fault(void)
{
    PAIR_WHEN(svc.status.state == DENEB_PRINT_STATE_ERROR, CHECK(trouble.mute || trouble.happens), longjmp(ended, 1));
}

FIXTURE_SEQUENCE(void request(const char *frame), fake_link_open() && frame,
    stop_at_fault(),
    CHECK(!send_ipc_frame(&svc, frame)))

FIXTURE_SEQUENCE(void damage_packets(unsigned copies, size_t byte, unsigned char bits), fake_link_open(),
    f.copies = copies,
    SAMPLE_FIELDS(f, hit_byte, byte, hit_bits, bits))

/* As main() starts it. The one before it has left the heaters on. */
FIXTURE_SEQUENCE(void begin(void), !fake_link_open(),
    fake_start(),
    f.next = first;
    SAMPLE_FIELDS(f, target[FAKE_NOZZLE], 210, target[FAKE_BED], 60);
    DRIVE_VALUE(f.hit, trouble.packet, damage_packets(trouble.copies, trouble.byte, trouble.bits));
    SAMPLE_FIELDS(f, flushed, trouble.flushed, takes, trouble.takes);
    SAMPLE_FIELDS(f, mute, trouble.mute, mute_part, trouble.part);
    SAMPLE_FIELDS(svc, startup_heat_off, true, flow.unsynced, 1);
    svc.startup_status_probe_pending = svc.firmware_probe_pending = 1;
    turns = trouble.when; /* it only happens during the work */
    most = unheard = 0;
    cut_ms = 0)

FIXTURE_SEQUENCE(void start(void), !fake_link_open(),
    begin(),
    UNTIL(!svc.startup_heat_off);
    turns = 0)

FIXTURE_SEQUENCE(void pause_print(void), fake_link_open(),
    pause_at_move(false),
    RUN_STEPS(20, turn());
    CHECK(trouble.mute || trouble.happens || (f.at[FAKE_X] == 5 && f.at[FAKE_Y] == 10 && !f.target[FAKE_NOZZLE]));
    resume_print())

FIXTURE_SEQUENCE(void stop_print(void), fake_link_open(),
    print_to_move(),
    request("ABORT<{}");
    UNTIL(svc.status.state == DENEB_PRINT_STATE_IDLE);
    CHECK(!f.target[FAKE_NOZZLE] && !f.target[FAKE_BED]))

FIXTURE_SEQUENCE(void move_by_hand(void), fake_link_open(),
    request("GCODE<[\"G91\",\"G1 Z-20 F600\",\"G1 X10 F6000\",\"G90\"]"),
    UNTIL(!svc.gcode_queue_active))

static const struct {
    const char *name;
    void (*run)(void);
} works[] = {
    {"print", print}, {"pause", pause_print}, {"stop", stop_print}, {"manual move", move_by_hand},
};
enum { WORKS = sizeof(works) / sizeof(works[0]) };
_Static_assert(WORKS == 4, "incomplete controller workload");

/* Each run starts with zeroed rows, written once in packet order. */
FIXTURE_PROBE(bool same_prefix(size_t count),
    count <= expected_count && count <= f.count && !memcmp(expected, f.log, count * sizeof(*expected)))

FIXTURE_PROBE(bool same_work(void), f.count == expected_count && same_prefix(f.count))

/* Replay the same work through its last answer or until a fault ends it.
 * An interrupted run has no completion time. */
static long long run_work(size_t work)
{
    if (setjmp(ended))
        return -1;
    start();
    long long began = fake_now_ms;
    works[work].run();
    UNTIL(!deneb_flow_inflight(&svc.flow));
    return fake_now_ms - began;
}

/* The last answers are in, and both sides have counted the same packets. */
FIXTURE_MEASUREMENT(long long complete_work(size_t work),
    FIXTURE_RESULT(long long elapsed, run_work(work), elapsed >= 0),
    CHECK(!svc.status.fault && svc.flow.next_sequence == f.next && !svc.flow.handling_resend),
    elapsed)

/* Learn what the work does without any trouble. Only the first request is refused. */
FIXTURE_MEASUREMENT(unsigned learn(size_t work),
    trouble.work = works[work].name,
    DRIVE_PAIR(trouble.packet, trouble.copies = 0, trouble.flushed, 127, duration = complete_work(work));
    CHECK(!svc.flow.resend_count && svc.flow.reject_count == 1);
    DRIVE_VALUE(expected_count, f.count, memcpy(expected, f.log, f.count * sizeof(*expected)));
    fake_stop(),
    f.packets)

/* The same work with the same result: one resend for each copy that did not
 * arrive, and no long wait. Returns the size of the packet that was hit. */
static size_t check_work(size_t work)
{
    FAKE_SESSION(long long elapsed = complete_work(work));
    CHECK(same_work());
    /* The very first request has a wrong number, so it goes out only once. */
    CHECK(!f.copies || trouble.packet == 1);
    CHECK(svc.flow.resend_count <= trouble.copies);
    CHECK(elapsed <= duration + (trouble.copies + 1) * 500 + trouble.takes);
    return f.hit_size;
}

/* Bytes flushed by the controller after a bad packet, including during shutdown. */
static const size_t flushed[] = {127, 0, 9};

/* Lose or damage every packet. During long commands, lose every third one. */
FIXTURE_ACTION(void test_packets(size_t work, unsigned packets), work < WORKS && packets,
    for (trouble.packet = 1; trouble.packet <= packets; trouble.packet += trouble.takes ? 3 : 1) {
        SAMPLE_FIELDS(trouble, bits, 0, copies, 1 + trouble.packet % 2);
        size_t size = check_work(work);
        if (trouble.takes)
            continue;
        for (trouble.byte = 0; trouble.byte < size; ++trouble.byte) {
            size_t mix = trouble.packet + trouble.byte;
            trouble.bits = mix % 2 ? 0x01 : 0x80;
            SAMPLE_FIELDS(trouble, copies, 1 + mix / 2 % 2, flushed, flushed[mix % 3]);
            (void)check_work(work);
        }
    }
    trouble.packet = trouble.copies = trouble.bits = 0;
    SAMPLE_FIELDS(trouble, byte, 0, flushed, 127))

/* A long command is no loss: the controller gets a few requests, but nothing
 * again. What gets lost meanwhile is still found when it ends. */
static void test_long_commands(void)
{
    DRIVE_PAIR(step, 50, trouble.takes, 25000, RUN_TABLE(work, works, test_packets(work, learn(work))));
    /* For 20 minutes its receive buffer cannot even hold the requests. Only a
     * print waits that long. */
    SAMPLE_PAIR(step, 250, trouble.takes, 1200000);
    trouble.packet = trouble.copies = 0;
    trouble.work = works[0].name;
    duration = complete_work(0);
    fake_stop();
    SAMPLE_PAIR(trouble.takes, 0, step, 10);
}

static const fake_command_t shutdown_lines[] = {"M401", "M104 S0", "M140 S0"};

FIXTURE_PROBE(bool ends_with_shutdown(void),
    f.count >= 3 && !memcmp(f.log + f.count - 3, shutdown_lines, sizeof(shutdown_lines)))

/* The controller has taken a part of the work, the whole shutdown, and no more. If
 * some of the shutdown went out again, it has taken parts of it before as well. */
static bool shut_down(void)
{
    if (!ends_with_shutdown())
        return false;
    size_t rest = f.count - 3;
    /* M401 goes out alone at first if the number is not known. */
    for (int more = 3 * svc.fault_shutdown_again + 1; more && rest; --more, --rest)
        if (strcmp(f.log[rest - 1], shutdown_lines[0]) && (more == 1 ||
            (strcmp(f.log[rest - 1], shutdown_lines[1]) && strcmp(f.log[rest - 1], shutdown_lines[2]))))
            break;
    return same_prefix(rest) && !f.target[FAKE_NOZZLE] && !f.target[FAKE_BED];
}

FIXTURE_ACTION(void check_ended(const char *reason), fake_link_open(),
    if (reason && strcmp(svc.status.error.detail, reason))
        fail(__FILE__, __LINE__, reason);
    CHECK(svc.status.state == DENEB_PRINT_STATE_ERROR);
    RUN_STEPS(250, turn());
    CHECK(shut_down()))

static const char interrupted_move[] = "G1 X40 Y40 E2";

FIXTURE_SEQUENCE(void interrupt_move(unsigned copies, size_t byte, unsigned char bits), !fake_link_open(),
    start(),
    start_print();
    f.bad = interrupted_move;
    damage_packets(copies, byte, bits))

/* A packet that never gets through ends the print after eight resends. */
static void test_limit(void)
{
    enum { limit = DENEB_FLOW_RESEND_ATTEMPT_LIMIT };
    FOR_FIXTURE_ROWS(i, loss, (static const struct { unsigned copies; unsigned char bits; bool completes; }),
        {limit, 0, true}, {limit, 0x04, true}, {limit + 1, 0, false}, {limit + 1, 0x04, false}) {
        FAKE_SESSION(interrupt_move(loss[i].copies, 6, loss[i].bits));
        STEP_WHILE(1000, svc.status.state != DENEB_PRINT_STATE_ERROR, turn());
        CHECK(!f.copies && fake_sent(&f, f.bad) == loss[i].completes);
        CHECK((svc.status.state == DENEB_PRINT_STATE_COMPLETE) == loss[i].completes);
        if (!loss[i].completes)
            check_ended("flow control sequence desync");
    }
}

/* Stop while a line of the print has not arrived. It may never go out again, so
 * nothing tells whether the controller took it, unless only the answer is lost. */
static void test_stop_after_loss(void)
{
    enum { LOST, REFUSED, UNHEARD };
    for (int what = LOST; what <= UNHEARD; ++what) {
        FAKE_SESSION(interrupt_move(what != UNHEARD, 6, what == REFUSED ? 0x04 : 0));
        DRIVE_VALUE(f.unheard, what == UNHEARD, UNTIL(!f.copies && !f.unheard));
        if (what == REFUSED)
            turn(); /* the service knows it, and is about to send the line again */
        CHECK(svc.flow.handling_resend == (what == REFUSED));
        request("ABORT<{}");
        ADVANCE_WHILE(fake_now_ms, svc.status.state == DENEB_PRINT_STATE_ABORTING, turn());
        CHECK(fake_sent(&f, interrupted_move) == (what == UNHEARD));
        if (what == UNHEARD) {
            CHECK(svc.status.state == DENEB_PRINT_STATE_IDLE);
            CHECK(!f.target[FAKE_NOZZLE] && !f.target[FAKE_BED]);
        } else {
            check_ended("cancelled motion resend refused");
        }
    }
}

/* A line of the print is lost, and the controller has refused the fan command
 * behind it. The service ends the work before it can send the line again. The
 * shutdown takes the place of the lost line, which may not run any more. */
static void test_shutdown_after_loss(void)
{
    /* The line is lost, and the refusal is damaged as well. Or its size or a character
     * is damaged, and the refusal of it. If that character is not allowed, the reason
     * does not name the number either. The shutdown then has the next one, which is
     * wrong, and only its own refusal tells the right one. */
    enum { STOP, FAULT, UNREADABLE, SIZE, CHARACTER, NOT_ALLOWED, ENDS };
    for (int how = STOP; how < ENDS; ++how) {
        FAKE_SESSION(interrupt_move(1, how == SIZE ? 3 : 6,
                                    how == SIZE || how == NOT_ALLOWED ? 0x80 : how == CHARACTER ? 0x04 : 0));
        DRIVE_VALUE(f.bent, how >= SIZE, UNTIL(!f.copies));
        if (how >= SIZE) {
            CHECK(!f.bent && f.target[FAKE_NOZZLE] == 210 && f.target[FAKE_BED] == 60);
            turn();
            check_ended("flow control rejected response");
            CHECK(!fake_sent(&f, interrupted_move) && svc.fault_shutdown_again == (how == NOT_ALLOWED));
            continue;
        }
        DRIVE_VALUE(f.bent, how == UNREADABLE, request("GCODE<[\"M106 S128\"]"));
        fake_serve(&f);
        CHECK(!svc.flow.handling_resend && !f.bent);
        if (how == STOP)
            request("ABORT<{}");
        if (how == FAULT)
            fake_write(&f, "Error:HEATER_ERROR:0\n");
        ADVANCE_WHILE(fake_now_ms, svc.status.state != DENEB_PRINT_STATE_ERROR, turn());
        check_ended(how == STOP ? "cancelled motion resend refused" :
                       how == FAULT ? "Error:HEATER_ERROR:0" :
                                      "flow control rejected response");
        CHECK(!fake_sent(&f, interrupted_move) && !fake_sent(&f, "M106 S128"));
    }
}

/* The controller reports a fault during a long command. The shutdown waits in its
 * receive buffer behind the requests, and it takes all of them when it is done. */
static void test_fault_in_long_command(void)
{
    FOR_FIXTURE_ROWS(i, seconds, (static const int), 1, 3, 10, 30, 60, 90, 200) {
        FAKE_SESSION(DRIVE_VALUE(trouble.takes, seconds[i] * 1000, start()));
        start_print();
        UNTIL(f.busy_until);
        ADVANCE_WHILE(fake_now_ms, fake_now_ms < f.busy_until - 200, turn());
        fake_write(&f, "Error:HEATER_ERROR:0\n");
        ADVANCE_WHILE(fake_now_ms, f.busy_until, turn());
        check_ended(NULL);
    }
    trouble.takes = 0;
}

/* The controller reports a fault. One command after the other from then on is
 * lost, or damaged in each of its bytes, and so may be the next copies of it. */
FIXTURE_ACTION(void check_fault(void (*reach)(int), int phase), reach && phase >= 0,
    FOR_FIXTURE_ROWS(i, commands, (static const char *const), "M401", "M104 S0", "M140 S0", "M105") {
        size_t size = 1;
        for (size_t hit = 0; hit <= size; ++hit) {
            size_t mix = i + hit;
            FAKE_SESSION(DRIVE_VALUE(trouble.copies, 0, reach(phase)));
            trouble.work = f.bad = commands[i];
            f.copies = trouble.copies = 1 + (unsigned)(mix % 3);
            f.hit_byte = trouble.byte = hit ? hit - 1 : 0;
            f.hit_bits = trouble.bits = !hit ? 0 : mix % 2 ? 0x01 : 0x80;
            DRIVE_VALUE(f.flushed, trouble.flushed = flushed[mix / 2 % 3], fake_write(&f, "Error:HEATER_ERROR:0\n"));
            turn();
            check_ended(NULL);
            CHECK(!f.copies && !strcmp(svc.status.error.detail, "Error:HEATER_ERROR:0"));
            CHECK(svc.status.head_report_count && svc.status.bed_report_count);
            size = f.hit_size;
        }
    }
    trouble.byte = trouble.bits = trouble.copies = 0;
    trouble.flushed = 127)

/* What the print has sent before the fault: all of it has arrived, or the last
 * line is lost or damaged. */
FIXTURE_SEQUENCE(void reach_line(int missing), missing >= 0 && missing <= 2,
    interrupt_move(missing != 0, 6, missing == 2 ? 0x04 : 0),
    UNTIL(missing ? !f.copies : fake_sent(&f, interrupted_move)))

/* The service has just started. It may not know the controller's number yet. */
FIXTURE_SEQUENCE(void reach_start(int early), early >= 0 && early < 4,
    begin(),
    RUN_STEPS(early, turn()))

static void test_fault(void)
{
    step = 50;
    for (int missing = 0; missing < 3; ++missing)
        check_fault(reach_line, missing);
    FOR_FIXTURE_ROWS(i, numbers, (static const unsigned), 0, 1, 2, 3, 230) {
        first = numbers[i];
        for (int early = 0; early < 4; ++early)
            check_fault(reach_start, early);
    }
    SAMPLE_PAIR(first, 230, step, 10);
}

/* The controller is busy when the fault comes. It gets the shutdown a few times,
 * and then nothing that could restart its own timeout. */
static void test_fault_while_busy(void)
{
    for (int missing = 0; missing < 3; ++missing) {
        for (int minutes = 0; minutes <= 10; ++minutes) {
            FAKE_SESSION(DRIVE_VALUE(step, 10, reach_line(missing)));
            fake_write(&f, "Error:HEATER_ERROR:0\n");
            f.busy_until = fake_now_ms + 100 + minutes * 60000;
            unsigned before = f.packets, sent = 0;
            turn();
            step = 50;
            for (int i = 0; i < minutes * 1200; ++i) {
                turn();
                SAMPLE_WHEN(i == 1300, sent, f.packets);
            }
            CHECK(f.packets <= before + SHUTDOWN_PACKETS);
            CHECK(!sent || f.packets == sent);
            check_ended(NULL);
            CHECK(svc.status.head_report_count && svc.status.bed_report_count);
        }
    }
    step = 10;
}

FIXTURE_ACTION(void run_for(int duration_ms), step > 0 && duration_ms >= 0,
    for (int ms = 0; ms < duration_ms; ms += step)
        turn())

/* The answers take a while, and a line of the print is lost. At any moment of its
 * repeat the service ends the work. Late answers to older commands then have the
 * numbers of the shutdown. Only what the controller has taken counts. If the planner
 * is full and another command waits behind the line, the last answer can say that
 * there is no room, and no other one takes that back. */
static void test_shutdown_with_late_answers(void)
{
    static const int late[] = {30, 90, 200, 400, 1000};
    for (int kind = 0; kind < 4; ++kind) {
        for (size_t i = 0; i < sizeof(late) / sizeof(late[0]); ++i) {
            /* One moment in each wait before a repeat is enough. */
            for (int when = 0; when < 3 * late[i] + 700; when += DENEB_FLOW_RESEND_QUIET_MS) {
                FAKE_SESSION(DRIVE_VALUE(trouble.when, 0, reach_line(1 + kind % 2)));
                f.late = late[i];
                if (kind >= 2) {
                    DRIVE_PAIR(f.moves, 15, f.flushed, 0, request("GCODE<[\"M106 S128\"]"));
                }
                run_for(when);
                CHECK(svc.status.state != DENEB_PRINT_STATE_COMPLETE);
                svc.status.state = DENEB_PRINT_STATE_ERROR;
                run_for(4000 + 8 * late[i]);
                /* After a second M401 can be skipped, but not the other two. */
                CHECK(late[i] == 1000 || (kind < 2 ? shut_down() : !f.moves));
                CHECK(!f.target[FAKE_NOZZLE] && !f.target[FAKE_BED] && !f.stopped);
                CHECK(fake_now_ms - svc.status.head_report_ms < 2000);
            }
        }
    }
}

/* The shutdown never arrives, or its proof, or the heater goes on again. After a few
 * repeats the service sends nothing more. The controller then stops itself. */
static void test_shutdown_gives_up(void)
{
    static const char *const never[] = {"M401", "M104 S0", "M140 S0", "M105", NULL};
    for (size_t i = 0; i < 2 * sizeof(never) / sizeof(never[0]); ++i) {
        FAKE_SESSION(DRIVE_VALUE(step, 50, reach_line(0)));
        unsigned before = f.packets;
        f.bad = never[i / 2];
        damage_packets(f.bad ? 1000000 : 0, i % 2 ? 5 : 0, i % 2 ? 0x04 : 0);
        svc.status.state = DENEB_PRINT_STATE_ERROR;
        long long began = fake_now_ms, last_one = 0;
        while (!f.stopped) {
            SNAPSHOT_BEFORE(packets, f.packets, turn());
            SAMPLE_WHEN(f.packets != packets, last_one, fake_now_ms);
            SAMPLE_WHEN(!f.bad && !f.stopped, f.target[FAKE_NOZZLE], 210);
            CHECK(fake_now_ms < began + 480000);
        }
        CHECK(last_one < began + 150000 && f.packets <= before + SHUTDOWN_PACKETS);
        CHECK(!f.target[FAKE_NOZZLE] && !f.target[FAKE_BED]);
        RUN_STEPS(2000, turn());
        CHECK(f.packets <= before + SHUTDOWN_PACKETS);
    }
    step = 10;
}

FIXTURE_ACTION(void lose_count(void), fake_link_open() && f.next < 255,
    f.next = (f.next + 100) % 255)

/* One more command goes out, but the controller starts again before it reads
 * that. The numbers begin so that it then expects just this one. */
static int waiting;
FIXTURE_SEQUENCE(void restart(void), step > 0,
    fake_poll(step),
    waiting = deneb_flow_inflight(&svc.flow) ? (svc.flow.next_sequence + 254) % 255 : -1;
    fake_restart(&f))

/* The answer to each command gets lost, or only the report in it, or only the
 * acknowledgement. The controller has taken the command already. Three reports are
 * needed and not asked for again, and without them the print ends: the position
 * before Pause moves the head, after it, and before Resume moves it back. Without
 * the last temperature the finish does not pull the filament back, and without the
 * last position it does not leave the part sideways. */
static void test_every_answer(size_t work, unsigned answers)
{
    static const fake_command_t heaters_off[] = {"M400", "M104 S0", "M140 S0"};
    static const unsigned reports[WORKS][2] = {{0, 2}, {3, 2}};
    size_t finish = 3;
    while (finish <= expected_count && memcmp(expected + finish - 3, heaters_off, sizeof(heaters_off)))
        ++finish;
    CHECK(!trouble.when && !trouble.happens);
    for (int part = FAKE_ALL; part <= FAKE_ACK; ++part) {
        unsigned faults = 0, careful = 0;
        trouble.part = part;
        for (trouble.mute = 1; trouble.mute <= answers; ++trouble.mute) {
            long long began = fake_now_ms;
            FAKE_SESSION(bool end = run_work(work) < 0);
            if (end) {
                CHECK(strstr(svc.status.error.detail, "timed out"));
                check_ended(NULL);
                faults++;
            } else {
                CHECK(fake_now_ms - began <= duration + 1500);
                if (!same_work()) {
                    CHECK(same_prefix(finish));
                    careful++;
                }
            }
        }
        trouble.mute = 0;
        CHECK(faults == (part == FAKE_ACK ? 0 : reports[work][0]));
        CHECK(careful == (part == FAKE_ACK ? 0 : reports[work][1]));
    }
    trouble.part = FAKE_ALL;
}

FIXTURE_SEQUENCE(void cut(void), trouble.gap > 0 && fake_now_ms <= LLONG_MAX - trouble.gap,
    cut_ms = fake_now_ms,
    *(trouble.one_way ? &f.quiet_until : &f.down_until) = fake_now_ms + trouble.gap)

FIXTURE_SEQUENCE(void end_interruptions(void), trouble.happens && !fake_link_open(),
    trouble.when = 0,
    trouble.happens = NULL)

/* The link is down for a while. After a short gap the work goes on. The controller
 * stops after five minutes, and without a word nobody can tell. So the work ends
 * shortly before that, and nothing heats any more. Only a command that waits for
 * moves can take longer, so its limit is an hour. The service asks all the time, but
 * ever more seldom, and the requests leave places for other packets. */
FIXTURE_SEQUENCE(void test_silence(size_t work), work < WORKS,
    trouble.happens = cut,
    FOR_FIXTURE_ROWS(i, gaps, (static const struct { long long gap; size_t works; bool goes_on, one_way; }),
        {5000, WORKS, true, false}, {100000, 1, true, false}, {299000, 1, false, false},
        {400000, WORKS, false, false}, {3600000, WORKS, false, false},
        {36000000, 1, false, false}, {4000000, WORKS, false, true},
    ) {
        if (work >= gaps[i].works)
            continue;
        SAMPLE_FIELDS(trouble, gap, gaps[i].gap, one_way, gaps[i].one_way);
        unsigned ends = 0, modes = 0;
        for (trouble.when = 1;; ++trouble.when) {
            FAKE_SESSION(bool end = run_work(work) < 0);
            bool all = turns < trouble.when;
            long long gone = fake_now_ms - cut_ms;
            if (end) {
                CHECK(!gaps[i].goes_on);
                CHECK(gone <= (fake_waits(waited) ? 3600000 : 290000) + 1000);
                ends++;
                modes += !strcmp(waited, "G90") || !strcmp(waited, "M82");
                ADVANCE_WHILE(fake_now_ms, fake_now_ms < cut_ms + 700000, turn());
                CHECK(!f.target[FAKE_NOZZLE] && !f.target[FAKE_BED]);
            }
            CHECK(unheard <= 20 + trouble.gap / 32000 + (end ? SHUTDOWN_PACKETS : 0));
            CHECK(most <= DENEB_PRINTSVC_STREAM_WINDOW + 3 + DENEB_FLOW_REQUEST_LIMIT);
            CHECK(end ? same_prefix(ends_with_shutdown() ? f.count - 3 : f.count) :
                        same_work() && !f.stopped);
            if (all)
                break;
        }
        CHECK(gaps[i].goes_on ? !ends : ends > 5 && (work || modes));
    }
    trouble.one_way = false;
    end_interruptions())

/* No answer arrives after a start, or only refusals. The controller does not take a
 * copy of the first request, so its five minutes still end. A refusal tells the
 * service the number, and it switches the heaters off itself. */
static void test_start_without_answers(void)
{
    static const unsigned numbers[] = {0, 1, 230};
    step = 100;
    for (size_t i = 0; i < 2 * sizeof(numbers) / sizeof(numbers[0]); ++i) {
        bool refusals = i % 2;
        FAKE_SESSION(DRIVE_VALUE(first, numbers[i / 2], begin()));
        SAMPLE_FIELDS(f, unheard, refusals ? 1000000 : 0, quiet_until, refusals ? 0 : fake_now_ms + 36000000);
        long long began = fake_now_ms;
        while (f.target[FAKE_NOZZLE] || f.target[FAKE_BED]) {
            CHECK(fake_now_ms <= began + (refusals ? 2000 : 302000));
            turn();
        }
        CHECK(f.stopped == !refusals && (refusals || f.taken <= 1));
    }
    SAMPLE_PAIR(first, 230, step, 10);
}

FIXTURE_SEQUENCE(void check_print_after_recovery(void), fake_link_open(),
    print(),
    CHECK(same_work()))

FIXTURE_SEQUENCE(void start_idle(void), !fake_link_open(),
    start(),
    UNTIL(!deneb_flow_inflight(&svc.flow)))

/* The controller is busy and takes a request late. It refuses the copy of it, and
 * that refusal is damaged. Nothing waits any more, so nothing has to go out again. */
static void test_damaged_refusal_of_copy(void)
{
    for (int idle = 0; idle < 2; ++idle) {
        if (idle)
            start_idle();
        else
            DRIVE_VALUE(first, 0, begin());
        SAMPLE_FIELDS(f, busy_until, fake_now_ms + (idle ? 150000 : 400), bent, 1);
        ADVANCE_WHILE(fake_now_ms, f.busy_until || f.bent, turn());
        turn();
        UNTIL(!svc.startup_heat_off);
        check_print_after_recovery();
        fake_stop();
        first = 230;
    }
}

/* The same without any work. It starts again as soon as the link is back, and a
 * print that began meanwhile ends. */
static void test_silence_when_idle(void)
{
    for (int early_print = 0; early_print < 2; ++early_print) {
        FAKE_SESSION(start_idle());
        DRIVE_PAIR(f.current[FAKE_NOZZLE], f.current[FAKE_BED] = 24, trouble.gap, 36000000, cut());
        if (early_print) {
            start_print();
            ADVANCE_WHILE(fake_now_ms, svc.status.state != DENEB_PRINT_STATE_ERROR, turn());
            CHECK(fake_now_ms - cut_ms < 300000);
            continue;
        }
        ADVANCE_WHILE(fake_now_ms, fake_now_ms < f.down_until + 33000, turn());
        CHECK(svc.status.state == DENEB_PRINT_STATE_IDLE);
        CHECK(svc.status.head_report_ms > f.down_until && unheard <= 1200);
        CHECK(most <= DENEB_PRINTSVC_STREAM_WINDOW + 3 + DENEB_FLOW_REQUEST_LIMIT);
        check_print_after_recovery();
    }
}

/* The planner is full for two seconds. The controller says only once that it has
 * room again, and that gets lost. */
FIXTURE_ACTION(void fill(void), fake_link_open(),
    SAMPLE_PAIR(f.moves, 15, full_until, fake_now_ms + 2000))

FIXTURE_SEQUENCE(void test_full_planner(size_t work), work < WORKS && !trouble.happens,
    trouble.happens = fill,
    do {
        FAKE_SESSION(COUNT_EVENT(trouble.when, CHECK(run_work(work) >= 0)));
        CHECK(same_work());
    } while (turns >= trouble.when);
    end_interruptions())

/* The controller does not take the first request after a start of the service or
 * its own, or it does not answer. No work may begin that would wait for it. */
static void test_unknown_number(void)
{
    static const char *const works_[] = {"JOB<{\"file\":\"lost.gcode\"}", "GCODE<[\"G28\"]",
                                         "GCODE<[\"G91\",\"G1 X10 F6000\"]",
                                         "GCODE<[\"M104 S200\"]"};
    for (int i = 0; i < 4; ++i) {
        bool silent = i % 2, controller = i / 2;
        char reply[256];
        trouble.work = silent ? "silent" : "refused";
        FAKE_SESSION(begin());
        if (controller) {
            UNTIL(!svc.startup_heat_off && !deneb_flow_inflight(&svc.flow));
            fake_restart(&f);
        }
        f.current[FAKE_NOZZLE] = f.current[FAKE_BED] = 24;
        f.target[FAKE_NOZZLE] = f.target[FAKE_BED] = 0;
        f.bad = "M105";
        damage_packets(silent ? 0 : 1000000, 6, 0x04);
        f.down_until = silent ? fake_now_ms + 600000 : 0;
        for (long long end = fake_now_ms + 599000; fake_now_ms < end;) {
            turn();
            for (size_t k = 0; k < sizeof(works_) / sizeof(works_[0]); ++k) {
                CHECK(IPC_REPLY(&svc, works_[k], reply) == -1);
                CHECK(strstr(reply, controller ? "controller is starting, try again" :
                                                 "switching off heaters after a restart"));
            }
            CHECK(!deneb_print_service_has_active_work(&svc));
            CHECK(svc.status.state != DENEB_PRINT_STATE_ERROR);
        }
        f.copies = 0;
        long long recovered = fake_now_ms + 6000;
        ADVANCE_WHILE(fake_now_ms, fake_now_ms < recovered, turn());
        check_print_after_recovery();
    }
}

/* The controller expects a number that no command has, or starts again. No
 * command of the work may follow. */
static void test_lost_count(size_t work)
{
    void (*const happens[])(void) = {lose_count, restart};
    for (size_t i = 0; i < 2; ++i) {
        trouble.happens = happens[i];
        int early = 0, zero = 0;
        for (trouble.when = 1;; ++trouble.when) {
            waiting = -1;
            bool end = run_work(work) < 0;
            if (waiting > 0) {
                fake_stop();
                first = (first + 255 - (unsigned)waiting) % 255;
                DRIVE_VALUE(end, run_work(work) < 0, CHECK(!waiting));
                first = 230;
                zero++;
            }
            bool all = turns < trouble.when;
            if (end)
                check_ended(NULL);
            else
                CHECK(all || !svc.job_active);
            ADVANCE_THEN(early, end, fake_stop());
            if (all)
                break;
        }
        CHECK(early > 5 && (i == 0 || zero > 5));
    }
    end_interruptions();
}

static void test_interrupted_print(void)
{
    CHECK_FD_CASES(test_limit, test_shutdown_after_loss, test_fault_in_long_command, test_silence_when_idle,
                   test_start_without_answers, test_damaged_refusal_of_copy, test_unknown_number);
    trouble.work = works[0].name;
    test_fault();
    trouble.work = works[0].name;
    CHECK_FD_CASES(test_fault_while_busy, test_shutdown_with_late_answers, test_shutdown_gives_up);
}

int main(void)
{
    install_job(
        "M190 S60\nM109 S210\nM82\nG92 E0\nG0 X20 Y20 Z0.3 F9000\nG1 X40 Y20 E1 F1500\n"
        "G1 X40 Y40 E2\nG1 X20 Y40 E3\nG1 X20 Y20 E4\nG0 X30 Y30 Z0.6 F9000\nG1 X50 Y30 E5\n");
    /* Each fault starts a new controller. The same clean command log,
     * duration and packet counts apply to all faults on that work. */
    for (size_t work = 0; work < WORKS; ++work) {
        unsigned packets = learn(work);
        SNAPSHOT_BEFORE(answers, f.taken, test_packets(work, packets));
        test_every_answer(work, answers);
        test_silence(work);
        test_full_planner(work);
        test_lost_count(work);
        if (works[work].run == stop_print)
            test_stop_after_loss();
        if (works[work].run == print)
            test_interrupted_print();
    }
    test_long_commands();
    assert(!unlink(FAKE_WORK_FILE));
}
