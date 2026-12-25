/* SPDX-License-Identifier: MPL-2.0 */
#include "gcode_rewrite.h"
#include "gcode_report.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DENEB_REWRITE_RETRACT_DISTANCE 6.5f
#define DENEB_REWRITE_COLD_ZONE_DISTANCE 16.5f
#define DENEB_REWRITE_PRIME_DISTANCE 8.5f
#define DENEB_REWRITE_PRIME_SPEED 300.0f /* 0.4 mm nozzle */
#define DENEB_REWRITE_SLOW_WIPE_SPEED 1200.0f

static int m_allowed(unsigned code, deneb_gcode_source_t source)
{
    /* M92 changes the distance per step even for subsequent jobs. Neither
     * source may set calibration or override the cold extrusion guard.
     * Deneb still needs M401 to stop motion and cancel material. */
    return code != 92 && code != 302 &&
           (source != DENEB_GCODE_JOB || !deneb_gcode_job_collision(code));
}

float deneb_gcode_number(const char *text)
{
    /* Unlike this strtof, the one of Connect knows no hexadecimal. */
    char decimal[DENEB_PRINTSVC_MAX_GCODE_LINE];
    snprintf(decimal, sizeof(decimal), "%.*s", (int)strcspn(text, "xX"), text);
    return strtof(decimal, NULL);
}

unsigned deneb_gcode_integer(const char *text)
{
    float value = deneb_gcode_number(text);
    return value > -0x1p31f && value < 0x1p31f ? (unsigned)(int)value & 65535u : 0;
}

deneb_gcode_opcode_t deneb_gcode_opcode(const char *line)
{
    const char *word = strchr(line, 'G');
    if (word)
        return (deneb_gcode_opcode_t){'G', (unsigned)strtol(word + 1, NULL, 10)};
    word = strchr(line, 'M');
    if (word)
        return (deneb_gcode_opcode_t){'M', deneb_gcode_integer(word + 1)};
    return (deneb_gcode_opcode_t){0};
}

bool deneb_gcode_word(const char *line, char letter, float *value)
{
    const char *word = strchr(line, letter);
    if (word)
        *value = deneb_gcode_number(word + 1);
    return word != NULL;
}

static int opcode_allowed(const char *word, deneb_gcode_source_t source)
{
    int letter = toupper((unsigned char)*word++);
    const char *digits = word;
    if (!isdigit((unsigned char)*word))
        return 0;

    /* Require contiguous digits. A separate number has no field name. */
    unsigned code = 0;
    while (isdigit((unsigned char)*word)) {
        code = code * 10 + (unsigned)(*word++ - '0');
        if (code > 65535)
            return 0;
    }
    if (letter == 'M') {
        /* An adjacent E can turn M4011e-1 into a quick stop. */
        if (!m_allowed(code, source) || !m_allowed(deneb_gcode_integer(digits), source))
            return 0;
    }
    while (isspace((unsigned char)*word)) ++word;
    if (*word && *word != ';' && !isalpha((unsigned char)*word) &&
        !(source == DENEB_GCODE_JOB && *word == '*'))
        return 0;

    /* Connect removed firmware retract and unretract. */
    if (letter == 'G' && (code == 10 || code == 11))
        return 0;
    if (source == DENEB_GCODE_MANUAL && letter == 'G' && code == 280)
        return 0;
    return 1;
}

static int command_starts_with(const char *line, const char *prefix)
{
    size_t len;

    if (!line || !prefix)
        return 0;
    while (*line && isspace((unsigned char)*line))
        line++;
    len = strlen(prefix);
    return strncmp(line, prefix, len) == 0 &&
           (line[len] == '\0' || isspace((unsigned char)line[len]));
}

int deneb_gcode_line_allowed(const char *line, deneb_gcode_source_t source)
{
    if (!line)
        return 0;
    /* Exempt only display text that the rewriter actually suppresses. */
    if (command_starts_with(line, "M117"))
        return 1;

    while (isspace((unsigned char)*line)) ++line;
    if (source == DENEB_GCODE_JOB && (*line == 'N' || *line == 'n')) {
        ++line;
        if (!isdigit((unsigned char)*line))
            return 0;
        while (isdigit((unsigned char)*line)) ++line;
        while (isspace((unsigned char)*line)) ++line;
        if (isdigit((unsigned char)*line))
            return 0;
    }

    /* Connect has no G or M parameter fields. A second such word is
     * ambiguous even without a space. Only semicolons start comments. */
    int seen_opcode = 0;
    for (; *line && *line != ';'; ++line) {
        int c = toupper((unsigned char)*line);
        if (c == '(' || c == ')' || (source == DENEB_GCODE_MANUAL && c == 'E'))
            return 0;
        if (c == 'G' || c == 'M') {
            if (seen_opcode || !opcode_allowed(line, source))
                return 0;
            seen_opcode = 1;
        }
    }
    return 1;
}

static int scan_float_param(const char *line, char param, float *out)
{
    char needle = (char)toupper((unsigned char)param);

    if (!line || !out)
        return 0;
    for (const char *p = line; *p; p++) {
        if ((char)toupper((unsigned char)*p) == needle &&
            sscanf(p + 1, "%f", out) == 1)
            return 1;
    }
    return 0;
}

static void rewrite_add(deneb_gcode_rewrite_t *rewrite, const char *command)
{
    if (!rewrite || !command || rewrite->count >= DENEB_PRINTSVC_MAX_COMMANDS)
        return;
    snprintf(rewrite->commands[rewrite->count],
             sizeof(rewrite->commands[rewrite->count]), "%s", command);
    rewrite->count++;
}

__attribute__((format(printf, 2, 3)))
static void rewrite_addf(deneb_gcode_rewrite_t *rewrite, const char *fmt, ...)
{
    if (!rewrite || rewrite->count >= DENEB_PRINTSVC_MAX_COMMANDS)
        return;
    va_list args;
    va_start(args, fmt);
    vsnprintf(rewrite->commands[rewrite->count],
              sizeof(rewrite->commands[rewrite->count]), fmt, args);
    va_end(args);
    rewrite->count++;
}

typedef struct { char text[64]; } number_t;

/* The digits of "%g", but never an exponent. It writes 1200 as 1.2e+03, and
 * the position tracker gives up on a line with such a number. */
static number_t number(float value, int digits)
{
    number_t out;
    snprintf(out.text, sizeof(out.text), "%.*g", digits, value);
    const char *exponent = strchr(out.text, 'e');
    if (exponent) {
        int decimals = digits - 1 - atoi(exponent + 1);
        snprintf(out.text, sizeof(out.text), "%.*f", decimals > 0 ? decimals : 0,
                 strtod(out.text, NULL));
    }
    return out;
}

static int rewrite_wait_command(const char *line, deneb_gcode_rewrite_t *rewrite)
{
    float target = 0.0f;

    if (command_starts_with(line, "M190")) {
        if (!scan_float_param(line, 'S', &target))
            target = 0.0f;
        if (target < 0.0f)
            target = 0.0f;
        rewrite_addf(rewrite, "M140 S%s", number(target, 3).text);
        rewrite->wait_for_bed = 1;
        rewrite->wait_target = target;
        return 1;
    }

    if (command_starts_with(line, "M109")) {
        if (!scan_float_param(line, 'S', &target))
            target = 0.0f;
        if (target < 0.0f)
            target = 0.0f;
        rewrite_addf(rewrite, "M104 S%s", number(target, 3).text);
        rewrite->wait_for_nozzle = 1;
        rewrite->wait_target = target;
        return 1;
    }

    return 0;
}

static int rewrite_prime_command(const char *line, float nozzle, deneb_gcode_rewrite_t *rewrite)
{
    float speed = DENEB_REWRITE_PRIME_SPEED * nozzle;
    float strategy = 0.0f;
    float e;
    float wait_speed;

    if (!command_starts_with(line, "G280"))
        return 0;

    (void)scan_float_param(line, 'S', &strategy);
    if ((int)strategy != 0) {
        rewrite_addf(rewrite, "G92 E%s", number(-DENEB_REWRITE_COLD_ZONE_DISTANCE, 3).text);
        return 1;
    }

    rewrite_add(rewrite, "G0 Z2 F9000");
    rewrite_add(rewrite, "G92 E0");
    e = DENEB_REWRITE_PRIME_DISTANCE * 0.9f;
    rewrite_addf(rewrite, "G1 E%s F%s", number(e, 3).text, number(speed / 4, 4).text);
    e += DENEB_REWRITE_PRIME_DISTANCE * 0.1f;
    rewrite_addf(rewrite, "G1 E%s Z6 F%s", number(e, 3).text, number(speed / 2, 4).text);
    wait_speed = 0.2f * 0.1f * 60.0f;
    rewrite_addf(rewrite, "G0 Z6.1 F%s", number(wait_speed, 3).text);
    rewrite_add(rewrite, "G92 E0");
    rewrite_addf(rewrite, "G1 E%s F%s",
                 number(-DENEB_REWRITE_RETRACT_DISTANCE, 3).text, number(speed * 2, 4).text);
    wait_speed = 0.4f * 0.1f * 60.0f;
    rewrite_addf(rewrite, "G0 Z6.2 F%s", number(wait_speed, 3).text);
    rewrite_add(rewrite, "G91");
    rewrite_addf(rewrite, "G0 Y10 F%s", number(DENEB_REWRITE_SLOW_WIPE_SPEED, 3).text);
    rewrite_add(rewrite, "G90");
    rewrite_addf(rewrite, "G0 Z2 F%s", number(DENEB_REWRITE_SLOW_WIPE_SPEED, 3).text);
    rewrite_add(rewrite, "G0 F9000");
    return 1;
}

int deneb_gcode_rewrite_special(const char *line, float nozzle, deneb_gcode_rewrite_t *rewrite)
{
    if (!line || !rewrite)
        return -1;

    rewrite->count = 0;
    rewrite->wait_for_bed = 0;
    rewrite->wait_for_nozzle = 0;
    rewrite->wait_target = 0.0f;

    if (command_starts_with(line, "M117"))
        return 1;
    if (rewrite_wait_command(line, rewrite))
        return 1;
    if (rewrite_prime_command(line, nozzle, rewrite))
        return 1;
    return 0;
}

int deneb_gcode_rewrite_line(const char *line, deneb_gcode_rewrite_t *rewrite)
{
    int rc = deneb_gcode_rewrite_special(line, 1, rewrite); /* manual: never a prime */
    if (rc < 0)
        return -1;
    if (rc == 0)
        rewrite_add(rewrite, line);
    return rewrite->count > 0;
}
