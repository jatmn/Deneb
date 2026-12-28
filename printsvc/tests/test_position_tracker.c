/* SPDX-License-Identifier: MPL-2.0 */
/* Compares the position tracker with a small model of the published Connect
 * controller source: get_coordinates(), prepare_move(), mc_arc(),
 * plan_set_position(), G28, G92, M84 and M206. */
#include "../../common/tests/fixture_host.h"
#include "connect_arc.h"
#include "gcode_rewrite.h"
#include "position_tracker.h"
#include "print_profile.h"

enum { X, Y, Z, E };
#define TOP 205.0 /* of the build volume */
/* The tracker may take 0.001 mm of new filament for rounding. That is 0.0005 to
 * 0.0012 mm at a flow of 50 to 120 %. Less must not count, and more must. */
#define ROUNDING 0.0004
#define HARDLY 0.0015

typedef struct {
    float at[4];      /* current_position: what the controller reports */
    float planned[4]; /* the planner's own: where the next move starts */
    double real[3];   /* where the head is */
    float offset[3];  /* add_homing: M206 */
    int flow;         /* extrudemultiply: M221 */
    double fed;
    /* The most filament so far. In between, new filament may have counted or not. */
    double most_fed, may_fed;
    double printed;   /* the highest place with new filament */
    bool relative, relative_e, modes[2], has_feedrate;
    bool loose[3];    /* released since it was homed */
    /* The rest is what the tracker is careful about on purpose. */
    bool told[3];     /* the job has named this axis in an M206 */
    bool told_flow;   /* the job has set it */
    bool sound[3];    /* homed without an offset, and the same origin since */
    bool given[4];    /* a job line named its place since then */
    bool near[4];     /* the next move may start elsewhere, for all that it knows */
    bool vague;       /* how much filament is pulled back */
    double counted;   /* the highest place that may count as printed */
} model_t;

static model_t m;
static deneb_position_tracker_t t;
static struct {
    long commands, trusted, skipped, doubtful, hidden, back, clear, primes, cleared, close;
} seen;

static double chance(void)
{
    static unsigned long long seed = 1;
    seed = seed * 6364136223846793005ull + 1442695040888963407ull;
    return (double)(seed >> 40) / (1 << 24);
}

static int pick(int n) { return (int)(chance() * n); }

/* plan_buffer_line(): makes up for whatever a skipped arc left out. */
static void model_line(const float to[], bool arc)
{
    double from = m.real[Z], fed = ((double)to[E] - m.planned[E]) * m.flow / 100;
    bool path = arc;
    for (int i = X; i <= Z; i++) {
        path |= to[i] != m.planned[i] || m.near[i];
        m.real[i] += (double)to[i] - m.planned[i];
    }
    double top = fmin(fmax(from, m.real[Z]), TOP);
    m.fed += fed;
    bool fresh = m.fed > m.may_fed + HARDLY;
    bool some = m.fed > m.most_fed + ROUNDING;
    /* Filament that returns during a move counts too, and in one spot if
     * nothing tells how much was pulled back. */
    if (fresh || (fed > 0 && (path || m.vague || some)) || m.near[E])
        m.counted = fmax(m.counted, m.sound[Z] && m.given[Z] && !m.near[Z] ? top : TOP);
    seen.close += !path && !m.vague && fed > 0 && m.may_fed == m.most_fed &&
                  fabs(m.fed - m.most_fed - 0.001 * m.flow / 100) < 0.0002;
    if (fresh || some || m.vague || m.near[E])
        m.may_fed = fmax(m.may_fed, m.fed);
    if (fresh) {
        m.most_fed = m.fed;
        m.printed = fmax(m.printed, top);
    }
    m.vague = !fresh && (m.vague || m.near[E]);
    memcpy(m.planned, to, sizeof(m.planned));
    memset(m.near, 0, sizeof(m.near));
}

static bool moves_relative(int axis)
{
    return m.relative || (axis == E && m.relative_e);
}

/* Whether a job line has chosen between absolute and relative yet. */
static bool mode_known(int axis)
{
    return m.modes[0] && (axis != E || m.relative || m.modes[1]);
}

/* Whether rounding could decide if this arc runs. The margin is twice that of
 * the tracker, which allows for more rounding than there is. */
static bool close_call(const char *line, const float from[], const float to[], bool *lines)
{
    float i = 0, j = 0;
    (void)word(line, 'I', &i);
    (void)word(line, 'J', &j);
    double radius = hypot(i, j), rise = fabs((double)to[Z] - from[Z]);
    double x = (double)to[X] - from[X] - i, y = (double)to[Y] - from[Y] - j;
    double length = radius * atan2(j * x - i * y, -i * x - j * y) * (line[1] == '2' ? -1 : 1);
    double doubt = (0.001 + 4e-6 * radius) * fmax(1, radius / hypot(x, y));
    double whole = hypot(length < 0 ? length + 2 * M_PI * radius : length, rise);
    *lines = !(fabs(length) > doubt && fabs(whole - round(whole)) > doubt + 0.001);
    if (!(radius > 0))
        return rise > 0.0004 && rise < 0.003;
    return rise < 0.003 && length > -doubt && length < 0.001 + doubt;
}

static void model_move(const char *line)
{
    static const char axes[] = "XYZE";
    bool arc = line[1] > '1', named[4], known = true, close_lines = false;
    bool left_out = m.at[E] != m.planned[E] || m.near[E];
    float to[4], value;
    memcpy(to, m.at, sizeof(to));
    for (int i = X; i <= E; i++) {
        named[i] = word(line, axes[i], &value);
        if (!named[i])
            continue;
        to[i] = value + (moves_relative(i) ? to[i] : 0);
        if (i < E && (!mode_known(i) || (!moves_relative(i) && !m.given[i])))
            known = false;
    }
    if (word(line, 'F', &value) && value > 0)
        m.has_feedrate = true;
    unsigned count = arc ? arc_lines(line, m.at, to) : 1;
    bool near = arc && (close_call(line, m.at, to, &close_lines) || !known);
    seen.skipped += !count;
    seen.doubtful += near;
    for (int i = X; i <= E; i++) {
        bool named_place = named[i] && !(mode_known(i) && moves_relative(i));
        if ((near && to[i] != m.planned[i]) ||
            (named_place && !(mode_known(i) && m.given[i])))
            m.near[i] = true;
        if (named_place)
            m.given[i] = mode_known(i);
    }
    m.near[E] |= left_out && (near || close_lines);
    bool unsure = arc && m.near[E];
    if (unsure || (count > 1 && !left_out && to[E] > m.planned[E])) {
        /* It may have printed, and may not have. Or it feeds so little that
         * rounding leaves nothing for its last lines. */
        double top = fmin(fmax(m.real[Z], m.real[Z] + to[Z] - m.planned[Z]), TOP);
        m.counted = fmax(m.counted, m.sound[Z] && m.given[Z] && !m.near[Z] ? top : TOP);
    }
    bool unsettled[4];
    memcpy(unsettled, m.near, sizeof(unsettled));
    float end[4], before[4];
    memcpy(end, m.at, sizeof(end));
    memcpy(before, m.planned, sizeof(before));
    for (unsigned n = 1; n < count; n++) {
        arc_line(m.at, to, count, end);
        model_line(end, true);
        seen.hidden += n == 1 && end[E] > before[E] + 0.1f && end[E] > to[E] + 0.1f;
    }
    if (count)
        model_line(to, arc);
    m.vague |= unsure;
    if (near)
        memcpy(m.near, unsettled, sizeof(unsettled));
    memcpy(m.at, to, sizeof(m.at));
}

/* plan_set_position(): the reported position becomes the planner's own. */
static void model_accept(void)
{
    for (int i = X; i <= Z; i++)
        if (m.planned[i] != m.at[i] || m.near[i])
            m.sound[i] = false;
    memcpy(m.planned, m.at, sizeof(m.planned));
    memset(m.near, 0, sizeof(m.near));
}

static void model_home(const char *line)
{
    static const float home[] = {0, 220, 207};
    float value;
    bool all = !strpbrk(line, "XYZ");
    for (int i = X; i <= Z; i++) {
        if (!all && !strchr(line, "XYZ"[i]))
            continue;
        m.at[i] = m.planned[i] = home[i] + m.offset[i];
        m.real[i] = home[i];
        m.near[i] = m.loose[i] = m.given[i] = false;
        m.sound[i] = m.told[i] && m.offset[i] == 0;
        if (word(line, "XYZ"[i], &value) && (long)value) {
            m.at[i] = m.planned[i] = value + m.offset[i];
            m.sound[i] = false;
        }
    }
    model_accept();
}

static void model_set_position(const char *line)
{
    float value;
    for (int i = X; i <= E; i++) {
        if (!word(line, "XYZE"[i], &value))
            continue;
        m.at[i] = value;
        if (i == E) {
            m.planned[E] = value;
            m.near[E] = false;
        } else {
            if (!m.given[i])
                m.sound[i] = false;
            model_accept();
        }
        m.given[i] = true;
    }
}

static void model_release(const char *line)
{
    bool all = !strpbrk(line + 1, "XYZE");
    if (!all && !strpbrk(line + 1, "XYZ"))
        return;
    for (int i = X; i <= Z; i++) {
        m.loose[i] |= all || strchr(line, "XYZ"[i]);
        m.sound[i] = false; /* the tracker takes any of them for all */
    }
    memset(m.given, 0, sizeof(m.given));
    m.most_fed = m.may_fed = m.fed; /* somebody may have pushed filament in by hand */
}

/* Nothing moves, and no position changes before the next G28. */
static void model_home_offset(const char *line)
{
    for (int i = X; i <= Z; i++) {
        float before = m.offset[i];
        if (!word(line, "XYZ"[i], &m.offset[i]))
            continue;
        m.told[i] = true;
        if (m.offset[i] != 0)
            m.sound[i] = false; /* the tracker does not wait for the G28 */
        seen.cleared += before != 0 && m.offset[i] == 0;
    }
}

/* The filament returns with another length after a real change. */
static void model_flow(const char *line)
{
    float value = (float)m.flow;
    (void)word(line, 'S', &value);
    if (!m.told_flow || (int)value != m.flow) {
        m.vague = true;
        m.may_fed = fmax(m.may_fed, m.fed);
    }
    m.told_flow |= strchr(line, 'S') != NULL;
    m.flow = (int)value;
}

static void model_run(const char *line)
{
    int code = atoi(line + 1);
    if (*line == 'G' && code <= 3)
        model_move(line);
    else if (*line == 'G' && code == 28)
        model_home(line);
    else if (*line == 'G' && code == 92)
        model_set_position(line);
    else if (*line == 'G' && (code == 90 || code == 91))
        m.relative = code == 91, m.modes[0] = true;
    else if (*line == 'M' && (code == 82 || code == 83))
        m.relative_e = code == 83, m.modes[1] = true;
    else if (*line == 'M' && code == 84)
        model_release(line);
    else if (*line == 'M' && code == 206)
        model_home_offset(line);
    else if (*line == 'M' && code == 221)
        model_flow(line);
}

static char program[640][96];
static int lines;

static bool complain(const char *what)
{
    fprintf(stderr, "%s\n", what);
    for (int i = 0; i < lines; i++)
        fprintf(stderr, "  %s\n", program[i]);
    fprintf(stderr, "  reported %g %g %g %g, starts at %g %g %g %g, really %g %g %g\n",
            m.at[X], m.at[Y], m.at[Z], m.at[E], m.planned[X], m.planned[Y], m.planned[Z],
            m.planned[E], m.real[X], m.real[Y], m.real[Z]);
    fprintf(stderr, "  printed up to %g, may count %g, tracker %g\n", m.printed, m.counted,
            t.highest);
    return false;
}

/* Run one line through both and compare them in both directions. */
static bool run(const char *line)
{
    static const float limit[] = {223, 220, TOP};
    static bool before;
    assert(lines < (int)(sizeof(program) / sizeof(*program)));
    snprintf(program[lines++], sizeof(program[0]), "%s", line);
    model_run(line);
    deneb_position_tracker_sent(&t, line);

    bool there = true, sure = m.has_feedrate && m.modes[0] && m.modes[1];
    for (int i = X; i <= E; i++) {
        there = there && m.at[i] == m.planned[i];
        sure = sure && m.given[i] && !m.near[i];
        if (i == E)
            continue;
        there = there && !m.loose[i] && fabs(m.real[i] - m.at[i]) < 0.001;
        sure = sure && m.sound[i] && m.at[i] >= 0 && m.at[i] <= limit[i];
    }
    bool trusted = deneb_position_tracker_trusted(&t);
    assert(!trusted || there || complain("trusts a position that is not true"));
    assert(!there || !sure || trusted || complain("does not trust a position that is true"));
    for (int i = X; trusted && i <= E; i++)
        assert(t.position[i] == m.at[i] || complain("has another position"));
    assert(t.highest >= m.printed - 0.001 || complain("misses a printed height"));
    /* Above the volume, all heights mean the same: no room to clear. */
    assert(fmin(t.highest, TOP) <= m.counted + 0.001 ||
           complain("counts a height without filament"));
    seen.commands++;
    seen.trusted += trusted;
    seen.back += trusted && !before && lines > 8;
    seen.clear += trusted && TOP - t.highest >= 3;
    before = trusted;
    return trusted;
}

static const char *const offsets[] = {
    "M206 X0 Y0 Z0", "M206 X0 Y0 Z0", "M206 X0", "M206 Z0", "M206 X10", "M206 Y-5 Z0.2",
    "M206 Z-0.1 X0"
};

static void begin(bool offset)
{
    /* Left by the job before. The tracker knows none of it. */
    float left = pick(2) ? 70 : -20;
    m = (model_t){.at = {40, 50, 60, left}, .planned = {40, 50, 60, left},
                  .real = {40, 50, 60}, .loose = {true, true, true},
                  .flow = pick(2) ? 50 : 120};
    if (offset)
        memcpy(m.offset, (const float[]){10, -5, 0.2f}, sizeof(m.offset));
    t = (deneb_position_tracker_t){0};
    lines = 0;
    deneb_position_tracker_start_job(&t);
}

static const char *const prepare[] = {
    "G90", "M206 X0 Y0 Z0", "G28 X Y Z", "G0 X105 Y0 F9000", "G90", "M82", "G92 E0",
    "G0 F9000", "G0 X105 Y0 Z1"
};

/* A place on the bed, or how far it is from here. */
static double place(int axis)
{
    static const double high[] = {223, 220, 205};
    double to = axis == Z && pick(8) ? pick(40) / 4.0 : pick((int)high[axis] * 4 + 1) / 4.0;
    return m.relative ? to - m.at[axis] : to;
}

static void add_axes(char *line, size_t size, unsigned axes, bool fine)
{
    static const double feed[] = {-6.5, -2, 0, 0.5, 1, 2, 6.5};
    for (int i = X; i <= E; i++) {
        size_t n = strlen(line);
        double value = i == E ? feed[pick(7)] + (m.relative || m.relative_e ? 0 : m.at[E]) :
                       place(i);
        if (fine && i < Z) /* next to the start of an arc */
            value = (pick(21) - 10) / 2000.0 + (m.relative ? 0 : m.at[i]);
        if (axes >> i & 1)
            snprintf(line + n, size - n, " %c%.4f", "XYZE"[i], value);
    }
}

static void random_line(char *line, size_t size)
{
    static const char *const centers[] = {"", " R10", " I10", " J-10", " I3 J4", " I0 J0"};
    static const char *const homes[] = {"G28", "G28", "G28", "G28 X", "G28 Y", "G28 Z",
                                        "G28 X Y", "G28 X0 Z", "G28 X10", "G28 Z20"};
    static const char *const others[] = {
        "M82", "M82", "M83", "G90", "G90", "G91", "M84", "M84", "M84 E", "M84 X", "M400",
        "G4 P5", "M104 S200", "G0 F1200", "G92", "M221 S100", "M221 S100", "M221 S100.9",
        "M221", "M221 S50", "M221 S120"
    };
    int kind = pick(23);
    *line = '\0';
    if (kind < 9) {
        snprintf(line, size, "G%d", pick(2));
        add_axes(line, size, pick(3) ? 7 + 8 * pick(2) : pick(16), false);
    } else if (kind < 14) {
        snprintf(line, size, "G%d", 2 + pick(2));
        add_axes(line, size, pick(4) ? 3 + 8 * pick(2) : pick(16), pick(3) == 0);
        size_t n = strlen(line);
        snprintf(line + n, size - n, "%s", centers[pick(6)]);
    } else if (kind < 15) {
        snprintf(line, size, "%s", homes[pick(10)]);
    } else if (kind < 18) {
        int axis = pick(3) ? E : pick(3);
        double value = axis == E ? pick(3) * 5 : pick(2) ? m.planned[axis] : pick(200);
        snprintf(line, size, "G92 %c%.4f", "XYZE"[axis], value);
        if (!pick(8))
            snprintf(line, size, "G92 X%.4f Z%.4f E0", m.at[X], m.at[Z]);
    } else if (kind < 19) {
        snprintf(line, size, "%s", offsets[pick(7)]);
    } else if (kind < 21) {
        /* What a retract pulled back, and up to 0.002 mm more or less. */
        double value = (m.may_fed - m.fed) * 100 / m.flow + (pick(401) - 200) / 100000.0;
        snprintf(line, size, "G1 E%.6f", value + (moves_relative(E) ? 0 : m.at[E]));
    } else {
        snprintf(line, size, "%s", others[pick(21)]);
    }
}

/* The move after M84 feeds what the job before left, though no E is in it. */
static void test_leftover_filament(void)
{
    static const char *const job[] = {
        "G90", "M82", "G3 X50 Y60 E0 R10", "M84", "G1 X60 Y60"
    };
    begin(false);
    m.at[E] = m.planned[E] = -20;
    for (size_t i = 0; i < sizeof(job) / sizeof(*job); i++)
        run(job[i]);
    assert(m.printed > 0);
}

/* Filament that a skipped arc left out, and that the next arc feeds with its
 * first line and takes back with the others. All of it starts at E0 and Z1. */
static void test_feed_and_retract(void)
{
    static const struct { const char *lines[5]; double printed; } jobs[] = {
        {{"G3 X115 Y10 E5", "G2 X105 Y0 I-5 J-5 E0"}, 1},
        {{"G3 X115 Y10 E5", "G3 X105 Y0 Z3 E0"}, 2},   /* exactly two lines */
        {{"G3 X115 Y10 E5", "G3 X105 Y0 Z2.9 E0"}, 0}, /* only one, which feeds nothing */
        {{"G3 E5", "G2 I3 J4 E0"}, 1}, /* a full circle or nothing, here the circle */
        /* The count has 16 bits. These 65538 lines come out as two, so the first
         * one feeds only 2.5 mm, and the last command 0.5 mm of new filament. */
        {{"G3 E5", "G2 J-10430.776 E0", "G0 Z4", "G1 E3"}, 4},
        /* All but one line in 62 of the 5 mm went in, so this is no new filament. */
        {{"G3 E5", "G2 J-10 E0", "G0 Z4", "G1 E4.9"}, 1},
    };
    for (size_t i = 0; i < sizeof(jobs) / sizeof(*jobs); i++) {
        begin(false);
        for (size_t p = 0; p < sizeof(prepare) / sizeof(*prepare); p++)
            run(prepare[p]);
        for (size_t n = 0; jobs[i].lines[n]; n++)
            run(jobs[i].lines[n]);
        assert(fabs(m.printed - jobs[i].printed) < 0.001 || complain("prints elsewhere"));
        assert(i != 5 || t.highest == 1);
    }
}

/* Filament that returns with a difference, in one spot at Z1. */
static void test_tiny_amounts(void)
{
    static const struct { const char *lines[10]; double highest; } jobs[] = {
        /* The last micrometer can count, but not the travel after it. */
        {{"G1 X110 E1", "G1 E0", "G92 E0", "G1 E1.001", "G0 Z203"}, 1},
        {{"G1 X110 E1", "G1 E0", "G1 E1.0009", "G0 Z203"}, 1},
        {{"G1 X110 E1", "G1 E0", "G0 Z203", "G1 E1.0009"}, 1},
        {{"G1 X110 E1", "G1 E0", "G0 Z203", "G1 E1.0011"}, 203},
        /* Amounts of less than that add up, also in between other retracts. */
        {{"G1 X110 E1", "M83", "G0 Z203", "G1 E0.0004", "G1 E0.0004"}, 1},
        {{"G1 X110 E1", "M83", "G0 Z203", "G1 E0.0004", "G1 E0.0004", "G1 E0.0004"}, 203},
        {{"G1 X110 E1", "M83", "G0 Z203", "G1 E0.0008", "G1 E-2", "G1 E2.0008"}, 203},
        {{"G1 X110 E1", "M83", "G0 Z203", "G1 X111 E0.0004"}, 203}, /* a thin line */
    };
    for (size_t i = 0; i < sizeof(jobs) / sizeof(*jobs); i++) {
        begin(false);
        for (size_t p = 0; p < sizeof(prepare) / sizeof(*prepare); p++)
            run(prepare[p]);
        for (size_t n = 0; jobs[i].lines[n]; n++)
            run(jobs[i].lines[n]);
        assert(fabs(t.highest - jobs[i].highest) < 0.001 || complain("counts otherwise"));
    }
}

static void run_prime(size_t nozzle)
{
    deneb_gcode_rewrite_t prime;
    float ratio = strtof(deneb_print_profile_nozzle_choice(nozzle)->size, NULL) / 0.4f;
    assert(deneb_gcode_rewrite_special("G280", ratio, &prime) == 1 && prime.count == 13);
    for (size_t i = 0; i < prime.count; i++)
        run(prime.commands[i]);
}

/* The prime feeds on its way from Z2 to Z6, then pulls 6.5 mm back higher up,
 * and moves aside in relative mode. */
static void test_prime(void)
{
    for (size_t nozzle = 0; nozzle < deneb_print_profile_nozzle_choice_count(); nozzle++) {
        for (int relative_e = 0; relative_e <= 1; relative_e++) {
            begin(false);
            for (size_t p = 0; p < sizeof(prepare) / sizeof(*prepare); p++)
                run(prepare[p]);
            run("G0 X20 Y5");
            if (relative_e)
                run("M83");
            run_prime(nozzle);
            assert(deneb_position_tracker_trusted(&t));
            assert(t.position[X] == 20 && t.position[Y] == 15 && t.position[Z] == 2);
            assert(t.position[E] == -6.5f && t.pulled_back == 6.5f && t.feedrate == 9000);
            assert(t.axes == DENEB_POSITIONING_ABSOLUTE);
            assert(t.extruder == (relative_e ? DENEB_POSITIONING_RELATIVE :
                                  DENEB_POSITIONING_ABSOLUTE));
            assert(t.highest == 6 && fabs(m.printed - 6) < 0.001);
            /* The filament comes back in one spot and is not new, up to here. */
            run("G0 X90 Y90 Z30");
            run(relative_e ? "G1 E6.5" : "G1 E0");
            assert(t.highest == 6 && t.pulled_back == 0);
            run("G1 E0.5");
            assert(t.highest == 30);
        }
    }
}

static void test_random_programs(void)
{
    char line[96];
    memset(&seen, 0, sizeof(seen));
    for (int n = 0; n < 50000; n++) {
        begin(pick(2));
        for (size_t p = 0; p < sizeof(prepare) / sizeof(*prepare); p++)
            if (n % 4 || pick(4))
                run(prepare[p]);
        for (int i = 0; i < 40; i++) {
            if (!pick(80)) {
                run_prime((size_t)pick(4));
                seen.primes++;
                continue;
            }
            random_line(line, sizeof(line));
            run(line);
        }
    }
    printf("%ld commands, %ld trusted, %ld of them clear, %ld arcs skipped, %ld doubtful, "
           "%ld feed and retract, %ld primes, %ld home offsets cleared, "
           "trust came back %ld times, %ld refills around the tolerance\n",
           seen.commands, seen.trusted, seen.clear, seen.skipped, seen.doubtful, seen.hidden,
           seen.primes, seen.cleared, seen.back, seen.close);
    assert(seen.trusted > seen.commands / 20 && seen.clear > seen.trusted / 10);
    assert(seen.skipped > 10000 && seen.doubtful > 10000 && seen.back > 10000);
    assert(seen.hidden > 700 && seen.primes > 10000 && seen.cleared > 10000);
    assert(seen.close > 500);
}

/* Whether Pause trusts the position after an arc from X105 Y100 Z1, and after
 * one more command and a move. Never where the published formula skips it. */
static void check_arc(const char *line, bool runs, const char *then, bool recovers)
{
    char arc[64]; /* always with filament, to tell a full circle from nothing */
    static const float from[] = {105, 100, 1, 0};
    float to[4], value;
    snprintf(arc, sizeof(arc), "%s%s", line, strchr(line, 'E') ? "" : " E1");
    t = (deneb_position_tracker_t){0};
    deneb_position_tracker_start_job(&t);
    for (size_t p = 0; p < sizeof(prepare) / sizeof(*prepare); p++)
        deneb_position_tracker_sent(&t, prepare[p]);
    deneb_position_tracker_sent(&t, "G0 X105 Y100");
    deneb_position_tracker_sent(&t, arc);
    for (int i = X; i <= E; i++)
        to[i] = word(arc, "XYZE"[i], &value) ? value : from[i];
    assert(!runs || arc_lines(arc, from, to));
    assert(deneb_position_tracker_trusted(&t) == runs);
    if (then)
        deneb_position_tracker_sent(&t, then);
    deneb_position_tracker_sent(&t, "G0 X100 Y100 Z2");
    assert(deneb_position_tracker_trusted(&t) == recovers);
}

/* Every way in which the controller comes to the length of an arc. */
static void test_arcs(void)
{
    static const struct { const char *arc; bool runs; } edges[] = {
        /* The end where the start is, in line with one axis or with none */
        {"G2 X105 Y100 I10", true}, {"G3 X105 Y100 I10", false},
        {"G2 J-10", true}, {"G3 J-10", false}, {"G2 I3 J4", false}, {"G3 I3 J4", false},
        /* The end just before and just behind the start */
        {"G2 X105.005 Y100 J10", true}, {"G3 X105.005 Y100 J10", true},
        {"G2 X104.995 Y100 J10", true}, {"G3 X104.995 Y100 J10", true},
        {"G2 X105.002 Y100 J10", true}, {"G3 X105.002 Y100 J10", true},
        {"G2 X105.001 Y100 J10", true}, {"G3 X105.001 Y100 J10", false},
        {"G2 X104.999 Y100 J10", false}, {"G3 X104.999 Y100 J10", true},
        {"G2 X104.9999 Y100 J10", false}, {"G3 X104.9999 Y100 J10", false},
        /* The same distances mean less on a large circle. */
        {"G2 X105.01 Y100 J10000", false}, {"G3 X104.99 Y100 J10000", false},
        /* No center, and one that this controller does not know */
        {"G2 X105 Y100", false}, {"G3 X115 Y110", false}, {"G2 X115 Y110 R10", false},
        {"G2 X115 Y110 I0 J0", false},
        /* An end that is not on the circle: only its direction counts. */
        {"G3 X115.1 Y110 J10", true}, {"G2 X105 Y80 J10", true}, {"G3 X105 Y105 J10", false},
        {"G2 X105 Y105 J10", true}, {"G3 X105.04 Y100 I10", false},
        {"G3 X105 Y110 J10", false}, {"G2 X108 Y104 I3 J4", false},
        /* The height counts, the filament does not. */
        {"G3 X105 Y100 Z1.2 J10", true}, {"G2 Z1.2", true}, {"G3 X115 Y110 Z0.8", true},
        {"G3 X105 Y100 Z1 J10 E5", false}, {"G2 E5", false}, {"G2 Z1.0012", false},
    };
    static const struct { const char *command; bool recovers; } then[] = {
        {"G0 F600", true}, {"G1 E1", true}, {"G92 E0", true}, {"M83", true}, {"G28", true},
        {"G3 X115 Y110 J10", true}, {"G3 X115 Y110", true}, {"M400", true},
        /* These make the reported position of the other axes the real one. */
        {"G28 X", false}, {"G28 Z", false}, {"G92 Y100", false}, {"G92 Z1", false},
    };
    for (size_t i = 0; i < sizeof(edges) / sizeof(*edges); i++)
        check_arc(edges[i].arc, edges[i].runs, NULL, true);
    for (size_t i = 0; i < sizeof(then) / sizeof(*then); i++)
        check_arc("G3 X115 Y110 E5", false, then[i].command, then[i].recovers);

    /* A full circle or nothing, but without filament both come to the same. */
    begin(false);
    for (size_t p = 0; p < sizeof(prepare) / sizeof(*prepare); p++)
        run(prepare[p]);
    assert(run("G3 X105 Y0 I10"));

    /* After homing, nothing tells whether this arc changes the height. */
    t = (deneb_position_tracker_t){0};
    deneb_position_tracker_start_job(&t);
    for (size_t p = 0; p + 1 < sizeof(prepare) / sizeof(*prepare); p++)
        deneb_position_tracker_sent(&t, prepare[p]);
    deneb_position_tracker_sent(&t, "G0 X105 Y0");
    deneb_position_tracker_sent(&t, "G3 X105 Y0 Z1 I10");
    assert(!deneb_position_tracker_trusted(&t));
    deneb_position_tracker_sent(&t, "G0 X100 Y100");
    assert(deneb_position_tracker_trusted(&t));

    /* Random arcs, most of them around the point where the length is zero.
     * The tracker may doubt an arc only where rounding could matter. */
    int certain = 0, skipped = 0;
    for (int i = 0; i < 20000; i++) {
        char arc[128];
        double radius = pow(10, 4 * chance() - 0.5), angle = 2 * M_PI * chance();
        double end = i % 2 ? radius : radius * (0.5 + chance());
        double turn = i % 8 ? (chance() - 0.5) * (0.01 + 2e-5 * radius) / radius : 7 * chance();
        double I = -radius * cos(angle), J = -radius * sin(angle);
        bool clockwise = i % 4 < 2;
        fixture_format(arc, "G%d X%.4f Y%.4f I%.4f J%.4f E1", clockwise ? 2 : 3,
                            105 + I + end * cos(angle + turn), 100 + J + end * sin(angle + turn), I, J);
        t = (deneb_position_tracker_t){
            .position = {105, 100, 1, 0}, .known = {true, true, true, true},
            .start = {105, 100, 1, 0}, .start_known = {true, true, true, true},
            .homed = {true, true, true}, .axes = DENEB_POSITIONING_ABSOLUTE,
            .extruder = DENEB_POSITIONING_ABSOLUTE, .feedrate = 1500,
        };
        const float start[] = {105, 100, 1, 0};
        float to[4] = {0, 0, 1, 1};
        assert(word(arc, 'X', &to[X]) && word(arc, 'Y', &to[Y]));
        deneb_position_tracker_sent(&t, arc);
        bool skips = !arc_lines(arc, start, to), sure = !t.doubt[E];
        assert(skips ? !sure : sure || close_call(arc, start, to, &(bool){false}));
        certain += sure;
        skipped += skips;
    }
    assert(certain > 5000 && skipped > 1000);
}

/* What outlives a job. */
static void test_tracker(void)
{
    static const struct { const char *line; bool same_job, next_job; } cases[] = {
        {"M900 K1", false, true}, {"M206 X1", false, true}, {"M206 X0 Y0 Z0", true, true},
        {"M206 X", true, true}, {"M206 X1E1", false, true}, {"M502", false, false},
        {"M12001 X1", false, false}, {"M84 E", true, true}, {"M84", false, true},
        {"M401", false, true}, {"M220 S50", true, true}, {"G4 P10", true, true},
        {"M221 S50", true, true}, {"M221", true, true}, {"M221 S40000", false, true},
        {"M221 S49.9", false, true}, {"M221 S1E1", false, true},
        {"G92 X105", true, true}, {"G92 Y1", false, true}, {"G0 Z206", false, true},
        {"G0 X-1", false, true}, {"M104 S200", true, true}, {"G1 X1 Y", false, true},
        {"G2 X115 Y10 I0 J10", true, true}, {"G3 X105 Y0 I5 E1", false, true},
        {"G2 X115 I", false, true},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        t = (deneb_position_tracker_t){0};
        for (int job = 0; job < 2; job++) {
            deneb_position_tracker_start_job(&t);
            for (size_t p = 0; p < sizeof(prepare) / sizeof(*prepare); p++) {
                assert(!deneb_position_tracker_trusted(&t));
                deneb_position_tracker_sent(&t, prepare[p]);
            }
            bool trusted = !job || cases[i].next_job;
            assert(deneb_position_tracker_trusted(&t) == trusted);
            if (!job) {
                deneb_position_tracker_sent(&t, cases[i].line);
                assert(deneb_position_tracker_trusted(&t) == cases[i].same_job);
            }
        }
    }

    /* An offset is gone after the next G28, unless its line was not readable.
     * One from before the job counts too, as long as the job does not clear it. */
    static const struct { const char *prepared, *set; bool ends; } cleared[] = {
        {"M206 X0 Y0 Z0", "M206 X1 Y-1 Z0.1", true}, {"M206 X0 Y0 Z0", "M206 X1E1", false},
        {NULL, "G28", true}, {"M206 X0 Z0", "G28", true}, {"M206", "G28", true},
    };
    static const char *const undo[] = {"M206 X0 Y0 Z0", "G28", "G0 X105 Y0 Z1"};
    for (size_t i = 0; i < sizeof(cleared) / sizeof(*cleared); i++) {
        t = (deneb_position_tracker_t){0};
        deneb_position_tracker_start_job(&t);
        for (size_t p = 0; p < sizeof(prepare) / sizeof(*prepare); p++) {
            const char *line = p == 1 ? cleared[i].prepared : prepare[p];
            if (line)
                deneb_position_tracker_sent(&t, line);
        }
        deneb_position_tracker_sent(&t, cleared[i].set);
        deneb_position_tracker_sent(&t, "G0 X105 Y0 Z1");
        for (size_t p = 0; p < sizeof(undo) / sizeof(*undo); p++) {
            assert(!deneb_position_tracker_trusted(&t));
            deneb_position_tracker_sent(&t, undo[p]);
        }
        assert(deneb_position_tracker_trusted(&t) == cleared[i].ends);
    }
}

int main(void)
{
    test_arcs();
    test_tracker();
    test_leftover_filament();
    test_feed_and_retract();
    test_tiny_amounts();
    test_prime();
    test_random_programs();
    return 0;
}
