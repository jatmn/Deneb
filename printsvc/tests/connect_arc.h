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

/* The end of the next of these lines. The first one starts where the planner
 * is, but is aimed from the position that the controller reports. Here X and Y
 * take a straight way: only their ends matter in these tests. */
static void arc_line(const float from[], const float to[], unsigned lines, float end[])
{
    for (int i = 0; i < 4; i++)
        end[i] += (to[i] - from[i]) / lines;
}

#endif
