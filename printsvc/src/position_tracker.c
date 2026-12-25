/* SPDX-License-Identifier: MPL-2.0 */
#include "position_tracker.h"

#include "gcode_command.h"

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* The controller skips an arc shorter than this. */
#define ARC_SHORTEST_MM 0.001f
/* Less than half a step of the extruder. Rounding makes such a difference if
 * G92 E or M83 stands between a retract and its return. */
#define ROUNDING_E_MM 0.001f

typedef struct {
    float value[26];
    uint32_t seen;
    uint32_t bare; /* a letter without a number, as in "G28 Z" */
} words_t;

static uint32_t letter_bit(char letter)
{
    return UINT32_C(1) << (letter - 'A');
}

static bool has(const words_t *words, char letter)
{
    return words->seen & letter_bit(letter);
}

/* The controller searches the line for a letter and reads the number behind
 * it with strtod. Accept only the forms that leave no doubt about the result:
 * "X90E5" is one number to the controller, and a repeated letter counts once. */
static bool parse_words(const char *p, words_t *words)
{
    memset(words, 0, sizeof(*words));
    for (;;) {
        while (*p == ' ' || *p == '\t')
            p++;
        if (!*p)
            return true;
        char letter = *p++;
        if (letter < 'A' || letter > 'Z' || has(words, letter))
            return false;
        words->seen |= letter_bit(letter);
        const char *number = p;
        if (*p == '-' || *p == '+')
            p++;
        size_t digits = strspn(p, "0123456789");
        p += digits;
        if (*p == '.') {
            size_t decimals = strspn(++p, "0123456789");
            digits += decimals;
            p += decimals;
        }
        if (*p && *p != ' ' && *p != '\t' && (*p < 'A' || *p > 'Z' || *p == 'E'))
            return false;
        if (p == number) {
            words->bare |= letter_bit(letter);
            continue;
        }
        float value = strtof(number, NULL);
        if (!digits || !isfinite(value))
            return false;
        words->value[letter - 'A'] = value;
    }
}

static deneb_positioning_t axis_positioning(const deneb_position_tracker_t *t, int axis)
{
    if (axis != DENEB_AXIS_E || t->axes != DENEB_POSITIONING_ABSOLUTE)
        return t->axes;
    return t->extruder;
}

/* Whether the next move may start somewhere else than at the position. */
static bool is_behind(const deneb_position_tracker_t *t, int axis)
{
    return t->doubt[axis] || t->start_known[axis] != t->known[axis] ||
           t->start[axis] != t->position[axis];
}

static void start_at_position(deneb_position_tracker_t *t, int axis)
{
    t->start[axis] = t->position[axis];
    t->start_known[axis] = t->known[axis];
    t->doubt[axis] = false;
}

/* G28 and G92 for X, Y or Z make the controller start from the position it
 * reports. An axis that was elsewhere then has another origin, and filament
 * that a skipped arc left out is never fed. */
static void accept_position(deneb_position_tracker_t *t)
{
    for (int axis = 0; axis < DENEB_AXES; axis++) {
        if (axis != DENEB_AXIS_E && is_behind(t, axis))
            t->homed[axis] = false;
        start_at_position(t, axis);
    }
}

typedef enum { ARC_RUNS, ARC_SKIPPED, ARC_DOUBTFUL } arc_t;

/* The controller takes the center from I and J, zero if missing. It turns
 * from the start to the direction of the end, backwards for G2, and moves to
 * the end itself last. The distance of the end from the center plays no part.
 * If the turn and the height come to less than 0.001 mm, it skips the arc but
 * still reports the end as its position. With the end in line with start and
 * center, that is a full circle or nothing, and rounding can decide which.
 * Otherwise it cuts the arc into straight lines, one for each whole
 * millimeter. The number is 0 if rounding can decide that too.
 * A change that is not known is NAN and leaves both open. */
static arc_t arc_outcome(const float change[], const words_t *words, bool clockwise, float *lines)
{
    float i = words->value['I' - 'A'], j = words->value['J' - 'A'];
    float dx = change[DENEB_AXIS_X], dy = change[DENEB_AXIS_Y];
    float rise = fabsf(change[DENEB_AXIS_Z]);
    float x = dx - i, y = dy - j, radius = hypotf(i, j), circle = 2 * (float)M_PI * radius;
    float least = 0, most = 0;

    if (radius > 0) {
        /* The turn from the line to the end, measured where the arc starts.
         * More than half a circle comes out negative. */
        float turn = atan2f(j * x - i * y, -i * x - j * y) * radius * (clockwise ? -1 : 1);
        /* What rounding can add or take away, with room to spare. An end
         * close to the center hardly has a direction. */
        float doubt = (0.0005f + 2e-6f * radius) * fmaxf(1, radius / hypotf(x, y));
        /* Along one axis nothing is rounded, and G2 always turns all the way. */
        if (turn < -doubt ||
            (turn <= 0 && clockwise && ((i == 0 && dx == 0) || (j == 0 && dy == 0))))
            turn += circle;
        else if (!(turn > doubt))
            turn = NAN;
        least = isnan(turn) ? 0 : fmaxf(turn - doubt, 0);
        most = isnan(turn) ? circle + doubt : turn + doubt;
    }
    least = hypotf(least, fmaxf(rise - 0.0005f, 0));
    most = isnan(rise) ? INFINITY : hypotf(most, rise + 0.0005f);
    *lines = fmaxf(floorf(least), 1);
    if (*lines != fmaxf(floorf(most), 1) || most > UINT16_MAX)
        *lines = 0;
    return least > ARC_SHORTEST_MM ? ARC_RUNS : most < ARC_SHORTEST_MM ? ARC_SKIPPED : ARC_DOUBTFUL;
}

/* Filament fed along a move can stand on the plate up to its higher end. */
static void raise_highest(deneb_position_tracker_t *t)
{
    float top = DENEB_GCODE_MAX_POSITION_Z_MM;
    if (t->homed[DENEB_AXIS_Z] && t->known[DENEB_AXIS_Z] && t->start_known[DENEB_AXIS_Z])
        top = fmaxf(t->start[DENEB_AXIS_Z], t->position[DENEB_AXIS_Z]);
    if (top > t->highest)
        t->highest = top;
}

/* Any filament fed along a path counts. In one spot only new filament does,
 * not what a retract had pulled back, so repeated pauses do not raise this. */
static void track_filament(deneb_position_tracker_t *t, bool path)
{
    float fed = t->position[DENEB_AXIS_E] - t->start[DENEB_AXIS_E];
    /* Below zero this is new filament, so that many tiny amounts add up. */
    float left = t->pulled_back - fed;
    bool fresh = t->doubt[DENEB_AXIS_E] || left < -ROUNDING_E_MM ||
                 t->known[DENEB_AXIS_E] != t->start_known[DENEB_AXIS_E];

    t->pulled_back = fresh ? 0 : left;
    if (fresh || (path && fed > 0))
        raise_highest(t);
}

static void track_move(deneb_position_tracker_t *t, const words_t *words, unsigned long code)
{
    float change[DENEB_AXES] = {0}, pulled_back = t->pulled_back;
    float z = t->position[DENEB_AXIS_Z], e = t->position[DENEB_AXIS_E], lines = 1;
    bool path = code == 2 || code == 3; /* ending where it starts is a full circle */
    bool left_out = is_behind(t, DENEB_AXIS_E);

    if (words->bare) {
        t->unclear = true;
        return;
    }
    for (int axis = 0; axis < DENEB_AXES; axis++) {
        char letter = "XYZE"[axis];
        deneb_positioning_t mode = axis_positioning(t, axis);
        if (has(words, letter)) {
            float value = words->value[letter - 'A'], before = t->position[axis];
            if (mode == DENEB_POSITIONING_RELATIVE) {
                /* Same order and precision as the controller. */
                t->position[axis] = value + before;
                change[axis] = t->position[axis] - before;
            } else {
                bool absolute = mode == DENEB_POSITIONING_ABSOLUTE;
                t->position[axis] = value;
                change[axis] = absolute && t->known[axis] ? value - before : NAN;
                t->known[axis] = absolute;
                t->doubt[axis] |= !absolute;
            }
        }
        if (axis != DENEB_AXIS_E && is_behind(t, axis))
            path = true;
    }
    if (has(words, 'F') && words->value['F' - 'A'] > 0)
        t->feedrate = words->value['F' - 'A'];
    arc_t arc = code < 2 ? ARC_RUNS : arc_outcome(change, words, code == 2, &lines);
    if (arc == ARC_SKIPPED)
        return; /* the next move starts where this one did */
    if (left_out && (!lines || isnan(change[DENEB_AXIS_E]))) {
        t->doubt[DENEB_AXIS_E] = true;
    } else if (left_out && lines > 1) {
        /* The controller divides the way from the position that it reports. So
         * the first line alone makes up for what skipped arcs left out, and the
         * others can take that back. */
        float end_z = t->position[DENEB_AXIS_Z], end_e = t->position[DENEB_AXIS_E];
        t->position[DENEB_AXIS_Z] = z + change[DENEB_AXIS_Z] / lines;
        t->position[DENEB_AXIS_E] = e + change[DENEB_AXIS_E] / lines;
        track_filament(t, path);
        start_at_position(t, DENEB_AXIS_Z);
        start_at_position(t, DENEB_AXIS_E);
        t->position[DENEB_AXIS_Z] = end_z;
        t->position[DENEB_AXIS_E] = end_e;
    }
    track_filament(t, path);
    if (arc == ARC_DOUBTFUL)
        t->pulled_back = fminf(t->pulled_back, pulled_back);
    for (int axis = 0; axis < DENEB_AXES; axis++) {
        if (arc == ARC_DOUBTFUL)
            t->doubt[axis] = is_behind(t, axis);
        else
            start_at_position(t, axis);
    }
}

static void track_home(deneb_position_tracker_t *t, const words_t *words)
{
    bool all = !has(words, 'X') && !has(words, 'Y') && !has(words, 'Z');
    accept_position(t);
    for (int axis = 0; axis < DENEB_AXIS_E; axis++) {
        char letter = "XYZ"[axis];
        if (!all && !has(words, letter))
            continue;
        /* "G28 X10" homes and then calls that place 10. */
        t->homed[axis] = words->value[letter - 'A'] == 0 && !t->home_offset[axis];
        /* The home coordinate is not in the reply. The next absolute move
         * gives the axis a known one. */
        t->known[axis] = t->start_known[axis] = false;
    }
}

static void track_set_position(deneb_position_tracker_t *t, const words_t *words)
{
    if (words->bare) {
        t->unclear = true;
        return;
    }
    for (int axis = 0; axis < DENEB_AXES; axis++) {
        char letter = "XYZE"[axis];
        if (!has(words, letter))
            continue;
        t->position[axis] = words->value[letter - 'A'];
        t->known[axis] = true;
        /* Another X, Y or Z origin hides where the build volume ends. */
        if (axis == DENEB_AXIS_E)
            start_at_position(t, axis);
        else
            accept_position(t);
    }
}

static void release_axes(deneb_position_tracker_t *t)
{
    for (int axis = 0; axis < DENEB_AXES; axis++) {
        t->doubt[axis] |= t->start_known[axis] != t->known[axis];
        t->known[axis] = t->start_known[axis] = false;
    }
    memset(t->homed, 0, sizeof(t->homed));
    t->pulled_back = 0;
}

/* The controller adds the offset at the next G28 of the axis. So one that is
 * back at zero can still be in the position until then. */
static void track_home_offset(deneb_position_tracker_t *t, const char *args)
{
    words_t words;
    if (!parse_words(args, &words)) {
        t->unclear = true;
        return;
    }
    for (int axis = 0; axis < DENEB_AXIS_E; axis++) {
        char letter = "XYZ"[axis];
        if (!has(&words, letter))
            continue;
        t->home_offset[axis] = words.value[letter - 'A'] != 0;
        if (t->home_offset[axis])
            t->homed[axis] = false;
    }
}

/* The controller skips a move of the extruder alone if the flow leaves at most
 * five steps of it: at zero any move, from 50 % on less than 0.03 mm. A later
 * line makes up for it, also once the flow is back. */
static void track_flow(deneb_position_tracker_t *t, const char *args)
{
    words_t words;
    if (!parse_words(args, &words)) {
        t->unclear = true;
        return;
    }
    if (!has(&words, 'S'))
        return;
    float flow = truncf(words.value['S' - 'A']); /* it keeps an int of 16 bits */
    if (flow < 50 || flow > INT16_MAX)
        t->unclear = true;
    if (flow != t->flow)
        t->pulled_back = 0; /* it returns with another length */
    t->flow = flow;
}

static void track_m_code(deneb_position_tracker_t *t, unsigned code, const char *args)
{
    words_t words;
    switch (code) {
    case 203:
        if (parse_words(args, &words) && has(&words, 'E') && words.value['E' - 'A'] > 0)
            t->feeder_limit = words.value['E' - 'A'];
        return;
    case 82:
        t->extruder = DENEB_POSITIONING_ABSOLUTE;
        return;
    case 83:
        t->extruder = DENEB_POSITIONING_RELATIVE;
        return;
    case 18:
    case 84:
        /* Only an extruder-only release leaves the axes where they are. */
        if (!parse_words(args, &words) || words.seen != letter_bit('E'))
            release_axes(t);
        return;
    case 401:
        release_axes(t);
        return;
    case 206:
        track_home_offset(t, args);
        return;
    case 221:
        track_flow(t, args);
        return;
    /* Reviewed: no effect on position, origin, modes or feed rate. */
    case 73: case 104: case 105: case 106: case 107: case 109: case 114:
    case 115: case 119: case 140: case 142: case 190: case 201: case 204:
    case 205: case 220: case 290: case 291: case 292:
    case 301: case 304: case 400: case 486: case 12003: case 12005:
    case 12006: case 12030: case 12031: case 12032:
        return;
    default:
        t->unclear = true;
        /* Stored settings, build volume and axis directions stay in the
         * controller when the job ends. */
        if ((code >= 500 && code <= 502) || code >= 12000)
            t->origin_changed = true;
    }
}

void deneb_position_tracker_start_job(deneb_position_tracker_t *t)
{
    *t = (deneb_position_tracker_t){.home_offset = {true, true, true},
                                    .origin_changed = t->origin_changed};
}

void deneb_position_tracker_sent(deneb_position_tracker_t *t, const char *line)
{
    char *args;
    words_t words;

    if (!strcmp(line, "T0"))
        return;
    if ((*line != 'G' && *line != 'M') || !isdigit((unsigned char)line[1])) {
        t->unclear = true;
        return;
    }
    unsigned long code = strtoul(line + 1, &args, 10);
    if (code > 65535 ||
        (*args && *args != ' ' && *args != '\t' && (*args < 'A' || *args > 'Z' || *args == 'E'))) {
        t->unclear = true;
        return;
    }
    if (*line == 'M') {
        track_m_code(t, (unsigned)code, args);
        return;
    }
    if (!parse_words(args, &words)) {
        t->unclear = true;
        return;
    }
    switch (code) {
    case 0:
    case 1:
    case 2:
    case 3:
        track_move(t, &words, code);
        break;
    case 4:
    case 21:
        break;
    case 28:
        track_home(t, &words);
        break;
    case 90:
        t->axes = DENEB_POSITIONING_ABSOLUTE;
        break;
    case 91:
        t->axes = DENEB_POSITIONING_RELATIVE;
        break;
    case 92:
        track_set_position(t, &words);
        break;
    default:
        t->unclear = true;
    }
}

bool deneb_position_tracker_exact(const deneb_position_tracker_t *t)
{
    return !t->unclear && !t->origin_changed && !is_behind(t, DENEB_AXIS_X) &&
           !is_behind(t, DENEB_AXIS_Y);
}

bool deneb_position_tracker_trusted(const deneb_position_tracker_t *t)
{
    static const float limit[] = {DENEB_GCODE_MAX_POSITION_X_MM, DENEB_GCODE_MAX_POSITION_Y_MM,
                                  DENEB_GCODE_MAX_POSITION_Z_MM};
    if (t->unclear || t->origin_changed || !(t->feedrate > 0) ||
        t->axes == DENEB_POSITIONING_UNKNOWN || t->extruder == DENEB_POSITIONING_UNKNOWN)
        return false;
    for (int axis = 0; axis < DENEB_AXES; axis++) {
        if (!t->known[axis] || is_behind(t, axis) || !isfinite(t->position[axis]))
            return false;
        if (axis < DENEB_AXIS_E &&
            (!t->homed[axis] || t->position[axis] < 0 || t->position[axis] > limit[axis]))
            return false;
    }
    return true;
}
