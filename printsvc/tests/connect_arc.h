/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TESTS_CONNECT_ARC_H
#define DENEB_TESTS_CONNECT_ARC_H

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

static bool word(const char *line, char letter, float *value)
{
    const char *p = strchr(line + 1, letter);
    if (p)
        *value = strtof(p + 1, NULL);
    return p;
}

/* Into how many lines mc_arc() of the published firmware cuts an arc, or 0 if
 * it skips it. The same steps in the same precision. */
static unsigned arc_lines(const char *line, const float from[], const float to[])
{
    float i = 0, j = 0;
    (void)word(line, 'I', &i);
    (void)word(line, 'J', &j);
    float center_x = from[0] + i, center_y = from[1] + j;
    float x = to[0] - center_x, y = to[1] - center_y;
    float angle = atan2f(-i * y + j * x, -i * x - j * y);
    if (angle < 0)
        angle += 2 * (float)M_PI;
    if (line[1] == '2')
        angle -= 2 * (float)M_PI;
    float length = hypotf(angle * hypotf(i, j), to[2] - from[2]);
    if (length < 0.001f)
        return 0;
    /* The controller counts in 16 bits and starts over at 65536. */
    unsigned lines = (unsigned)fmodf(length, 65536);
    return lines ? lines : 1;
}

/* Even if the planner fell behind, add each float step from the reported
 * position. Only endpoints matter in XY, so these test arcs travel straight.
 * Pass the final target on the first intermediate step to check filament. */
static void plan_path(float from[4], const float to[4], unsigned lines, bool arc,
                      void (*plan)(const float end[4], bool arc, const float *first_target))
{
    if (lines > 1) {
        float end[4], step[4];
        memcpy(end, from, sizeof(end));
        for (int i = 0; i < 4; ++i)
            step[i] = (to[i] - from[i]) / lines;
        for (unsigned n = 1; n < lines; ++n) {
            for (int i = 0; i < 4; ++i)
                end[i] += step[i];
            plan(end, true, n == 1 ? to : NULL);
        }
    }
    if (lines)
        plan(to, arc, NULL);
    memcpy(from, to, 4 * sizeof(*from)); /* Even a skipped arc changes the reported position. */
}

#endif
