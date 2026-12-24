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

/* The controller takes the center from I and J, zero if missing. It turns
 * from the start to the direction of the end, backwards for G2, and moves to
 * the end itself last. The distance of the end from the center plays no part.
 * If the turn and the height come to less than 0.001 mm, it skips the arc but
 * still reports the end as its position. With the end in line with start and
 * center, that is a full circle or nothing, and rounding can decide which. */
static bool arc_reaches_end(const float from[], const float to[], float rise,
                            const words_t *words, bool clockwise)
{
    float i = words->value['I' - 'A'], j = words->value['J' - 'A'];
    float dx = to[DENEB_AXIS_X] - from[DENEB_AXIS_X], dy = to[DENEB_AXIS_Y] - from[DENEB_AXIS_Y];
    float x = dx - i, y = dy - j, radius = hypotf(i, j);
    if (fabsf(rise) > 2 * ARC_SHORTEST_MM)
        return true;
    if (!(radius > 0))
        return false;
    /* Along one axis nothing is rounded, and G2 always turns all the way. */
    if (clockwise && ((i == 0 && dx == 0) || (j == 0 && dy == 0)))
        return true;
    /* The turn from the line to the end, measured where the arc starts. More
     * than half a circle comes out negative. */
    float turn = atan2f(j * x - i * y, -i * x - j * y) * radius * (clockwise ? -1 : 1);
    /* What rounding can add or take away, with room to spare. An end close to
     * the center hardly has a direction. */
    float doubt = (0.0005f + 2e-6f * radius) * fmaxf(1, radius / hypotf(x, y));
    return turn < -doubt || turn > ARC_SHORTEST_MM + doubt;
}

/* Filament fed along a move can stand on the plate up to its higher end. */
static void raise_highest(deneb_position_tracker_t *t, const float before[],
                          const bool was_known[])
{
    float top = DENEB_GCODE_MAX_POSITION_Z_MM;
    if (was_known[DENEB_AXIS_Z] && t->known[DENEB_AXIS_Z])
        top = fmaxf(before[DENEB_AXIS_Z], t->position[DENEB_AXIS_Z]);
    if (top > t->highest)
        t->highest = top;
}

/* Any filament fed along a path counts. In one spot only new filament does,
 * not what a retract had pulled back, so repeated pauses do not raise this. */
static void track_filament(deneb_position_tracker_t *t, const float before[],
                           const bool was_known[], bool path)
{
    float fed = t->position[DENEB_AXIS_E] - before[DENEB_AXIS_E];
    bool fresh = !was_known[DENEB_AXIS_E] || fed > t->pulled_back;

    t->pulled_back = fresh ? 0 : t->pulled_back - fed;
    if (fresh || (path && fed > 0))
        raise_highest(t, before, was_known);
}

static void track_move(deneb_position_tracker_t *t, const words_t *words, unsigned long code)
{
    float before[DENEB_AXES];
    bool was_known[DENEB_AXES], arc = code == 2 || code == 3;
    bool path = arc; /* an arc that ends where it starts is a full circle */
    bool catching_up = t->behind;

    if (words->bare) {
        t->unclear = true;
        return;
    }
    memcpy(before, t->position, sizeof(before));
    memcpy(was_known, t->known, sizeof(was_known));
    for (int axis = 0; axis < DENEB_AXES; axis++) {
        char letter = "XYZE"[axis];
        deneb_positioning_t mode = axis_positioning(t, axis);
        if (!has(words, letter))
            continue;
        float value = words->value[letter - 'A'];
        if (mode == DENEB_POSITIONING_RELATIVE) {
            /* Same order and precision as the controller. */
            t->position[axis] = value + t->position[axis];
        } else {
            t->position[axis] = value;
            t->known[axis] = mode == DENEB_POSITIONING_ABSOLUTE;
        }
        if (axis != DENEB_AXIS_E && (!t->known[axis] || t->position[axis] != before[axis]))
            path = true;
    }
    if (has(words, 'F') && words->value['F' - 'A'] > 0)
        t->feedrate = words->value['F' - 'A'];
    float rise = was_known[DENEB_AXIS_Z] ?
        t->position[DENEB_AXIS_Z] - before[DENEB_AXIS_Z] : 0;
    t->behind = arc && (!was_known[DENEB_AXIS_X] || !was_known[DENEB_AXIS_Y] ||
                        !arc_reaches_end(before, t->position, rise, words, code == 2));
    if (has(words, 'E'))
        track_filament(t, before, was_known, path);
    if (catching_up) /* this move feeds what the skipped arc left out */
        raise_highest(t, before, was_known);
}

static void track_home(deneb_position_tracker_t *t, const words_t *words)
{
    bool all = !has(words, 'X') && !has(words, 'Y') && !has(words, 'Z');
    /* This gives the axes that stay the reported position as their own. */
    if (t->behind && !all)
        t->unclear = true;
    for (int axis = 0; axis < DENEB_AXIS_E; axis++) {
        char letter = "XYZ"[axis];
        if (!all && !has(words, letter))
            continue;
        /* "G28 X10" homes and then calls that place 10. */
        t->homed[axis] = words->value[letter - 'A'] == 0;
        /* The home coordinate is not in the reply. The next absolute move
         * gives the axis a known one. */
        t->known[axis] = false;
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
        float value = words->value[letter - 'A'];
        if (axis != DENEB_AXIS_E && t->behind)
            t->unclear = true; /* as for a single homed axis */
        /* Another X, Y or Z origin hides where the build volume ends. */
        if (axis != DENEB_AXIS_E && (!t->known[axis] || t->position[axis] != value))
            t->homed[axis] = false;
        t->position[axis] = value;
        t->known[axis] = true;
    }
}

static void release_axes(deneb_position_tracker_t *t)
{
    memset(t->homed, 0, sizeof(t->homed));
    memset(t->known, 0, sizeof(t->known));
}

static void track_m_code(deneb_position_tracker_t *t, unsigned code, const char *args)
{
    words_t words;
    switch (code) {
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
    /* Reviewed: no effect on position, origin, modes or feed rate. */
    case 73: case 104: case 105: case 106: case 107: case 109: case 114:
    case 115: case 119: case 140: case 142: case 190: case 201: case 203:
    case 204: case 205: case 220: case 221: case 290: case 291: case 292:
    case 301: case 304: case 400: case 486: case 12003: case 12005:
    case 12006: case 12030: case 12031: case 12032:
        return;
    default:
        t->unclear = true;
        /* Home offsets, stored settings, build volume and axis directions
         * stay in the controller when the job ends. */
        if (code == 206 || (code >= 500 && code <= 502) || code >= 12000)
            t->origin_changed = true;
    }
}

void deneb_position_tracker_start_job(deneb_position_tracker_t *t)
{
    *t = (deneb_position_tracker_t){.origin_changed = t->origin_changed};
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

bool deneb_position_tracker_trusted(const deneb_position_tracker_t *t)
{
    static const float limit[] = {DENEB_GCODE_MAX_POSITION_X_MM, DENEB_GCODE_MAX_POSITION_Y_MM,
                                  DENEB_GCODE_MAX_POSITION_Z_MM};
    if (t->unclear || t->behind || t->origin_changed || !(t->feedrate > 0) ||
        t->axes == DENEB_POSITIONING_UNKNOWN || t->extruder == DENEB_POSITIONING_UNKNOWN)
        return false;
    for (int axis = 0; axis < DENEB_AXES; axis++) {
        if (!t->known[axis] || !isfinite(t->position[axis]))
            return false;
        if (axis < DENEB_AXIS_E &&
            (!t->homed[axis] || t->position[axis] < 0 || t->position[axis] > limit[axis]))
            return false;
    }
    return true;
}
