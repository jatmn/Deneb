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

/* The same steps in the same precision as mc_arc() in the published firmware. */
static bool arc_skipped(const char *line, const float from[], const float to[])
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
    return hypotf(angle * hypotf(i, j), to[2] - from[2]) < 0.001f;
}

#endif
