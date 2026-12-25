/* SPDX-License-Identifier: MPL-2.0 */
#include "manual_position.h"

#include "gcode_command.h"
#include "gcode_rewrite.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

enum { X, Y, Z, AXES };

static const float axis_end[AXES] = {
    DENEB_GCODE_MAX_POSITION_X_MM, DENEB_GCODE_MAX_POSITION_Y_MM, DENEB_GCODE_AXIS_END_Z_MM
};
static const float axis_home[AXES] = {0, DENEB_GCODE_MAX_POSITION_Y_MM, DENEB_GCODE_AXIS_END_Z_MM};
static const float front[AXES] = {105, 0, DENEB_GCODE_AXIS_END_Z_MM};

static bool is_move(const char *line)
{
    deneb_gcode_opcode_t op = deneb_gcode_opcode(line);
    return op.letter == 'G' && op.code <= 1;
}

bool deneb_manual_position_needed(const char *line)
{
    deneb_gcode_opcode_t op = deneb_gcode_opcode(line);
    return op.letter == 'G' && (op.code == 28 || (op.code <= 1 && strpbrk(line, "XYZ")));
}

/* The zero or the ends of an axis move, or Connect does not know the G code. */
static bool cannot_follow(const char *line)
{
    deneb_gcode_opcode_t op = deneb_gcode_opcode(line);
    float value;

    if (op.letter == 'M')
        return op.code == 206 || op.code == 12000 || op.code == 12001 || op.code == 12004;
    if (op.letter != 'G')
        return false;
    switch (op.code) {
    case 0: case 1: case 4: case 21: case 90: case 91:
        return false;
    case 28:
        /* "G28 X10" homes and then calls that place 10. */
        for (const char *axis = "XYZ"; *axis; ++axis)
            if (deneb_gcode_word(line, *axis, &value) && value != 0)
                return true;
        return false;
    case 92:
        return strpbrk(line, "XYZ");
    default:
        return true;
    }
}

size_t deneb_manual_position_home_first(const deneb_manual_position_t *p, const char *line,
                                        const char *home[DENEB_MANUAL_HOME_COMMANDS])
{
    static const char *const head[] = {NULL, "G28 X", "G28 Y", "G28 X Y"};
    size_t count = 0;

    if (!deneb_manual_position_needed(line))
        return 0;
    /* If the line names Z, the controller homes Z before X and Y by itself.
     * Without any letter it homes all three, and starts them together. */
    bool homing = !is_move(line), all = !strpbrk(line, "XYZ");
    if (homing && strchr(line, 'Z'))
        return 0;
    /* The head axes that home, by this line itself or by one before it. */
    unsigned homes = ((all || strchr(line, 'X')) && (homing || !p->known[X]) ? 1 : 0) |
                     ((all || strchr(line, 'Y')) && (homing || !p->known[Y]) ? 2 : 0);
    if (!p->known[Z] || (homes && p->at[Z] < axis_home[Z]))
        home[count++] = DENEB_GCODE_HOME_Z;
    if (homes && !homing)
        home[count++] = head[homes];
    return count;
}

int deneb_manual_position_limit(const deneb_manual_position_t *p, char *line, size_t size)
{
    char out[128] = "G1";
    size_t len = strlen(out);
    int shortened = 0;

    /* An arc can leave the range between two ends inside it. */
    if (cannot_follow(line))
        return -1;
    if (!is_move(line))
        return 0;
    for (const char *letter = "XYZEF"; *letter; ++letter) {
        float value;
        if (!deneb_gcode_word(line, *letter, &value))
            continue;
        if (!isfinite(value))
            return -1;
        int axis = *letter - 'X';
        if (axis >= X && axis < AXES) {
            float from = p->relative ? p->at[axis] : 0;
            float to = from + value;
            if (to < 0 || to > axis_end[axis]) {
                value = (to < 0 ? 0 : axis_end[axis]) - from;
                shortened = 1;
            }
        }
        int n = snprintf(out + len, sizeof(out) - len, " %c%.3f", *letter, value);
        if (n < 0 || (size_t)n >= sizeof(out) - len)
            return -1;
        len += (size_t)n;
    }
    if (shortened) {
        if (len >= size)
            return -1;
        memcpy(line, out, len + 1);
    }
    return shortened;
}

bool deneb_manual_position_in_front(const deneb_manual_position_t *p)
{
    for (int axis = X; axis < AXES; ++axis)
        if (!p->known[axis] || p->at[axis] != front[axis])
            return false;
    return true;
}

void deneb_manual_position_sent(deneb_manual_position_t *p, const char *line)
{
    deneb_gcode_opcode_t op = deneb_gcode_opcode(line);
    float value;

    if (op.letter == 'G' && op.code <= 1) {
        for (int axis = X; axis < AXES; ++axis)
            if (deneb_gcode_word(line, "XYZ"[axis], &value))
                p->at[axis] = p->relative ? p->at[axis] + value : value;
    } else if (op.letter == 'G' && op.code == 28) {
        for (int axis = X; axis < AXES; ++axis)
            if (strchr(line, "XYZ"[axis]) || !strpbrk(line, "XYZ")) {
                p->known[axis] = true;
                p->at[axis] = axis_home[axis];
            }
    } else if (op.letter == 'G' && (op.code == 90 || op.code == 91)) {
        p->relative = op.code == 91;
    } else if (op.letter == 'M') {
        switch (op.code) {
        case 18:
        case 84:
            for (int axis = X; axis < AXES; ++axis)
                if (strchr(line, "XYZ"[axis]) || !strpbrk(line, "XYZE"))
                    p->known[axis] = false;
            return;
        case 206: /* from this service alone, and the last of two */
            p->ready = true;
            return;
        /* These neither move nor release an axis. */
        case 82: case 83: case 104: case 105: case 106: case 107: case 109:
        case 114: case 115: case 140: case 142: case 190: case 203: case 220:
        case 221: case 400: case 12030:
            return;
        default:
            memset(p->known, 0, sizeof(p->known));
        }
    }
}
