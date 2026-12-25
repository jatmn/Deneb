/* SPDX-License-Identifier: MPL-2.0 */
#include "gcode_report.h"
#include "config.h"
#include "gcode_rewrite.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const names[] = {
    "pass-through", "rewritten", "deneb-only", "controller-private",
    "unsupported", "unsafe/conflicting"
};

/* The reviewed subset is docs/SLICER_COMPATIBILITY.md. Other entries name
 * a reason. The Connect inventory is printsvc/tests/connect-v1. */
static const deneb_gcode_rule_t rules[] = {
    {"G0", DENEB_GCODE_PASS, "XYZEF", NULL, 0},
    {"G1", DENEB_GCODE_PASS, "XYZEF", NULL, 0},
    {"G2", DENEB_GCODE_PASS, "XYZEFIJ", NULL, 0},
    {"G3", DENEB_GCODE_PASS, "XYZEFIJ", NULL, 0},
    {"G90", DENEB_GCODE_PASS, "", NULL, 0},
    {"G91", DENEB_GCODE_PASS, "", NULL, 0},
    {"G92", DENEB_GCODE_PASS, "XYZE", NULL, 0},
    /* The published Connect source has no handler, so it acknowledges G21
     * and changes nothing; the carried binary is unproven. Millimetres are
     * the only unit, and PrusaSlicer and OrcaSlicer always write G21. */
    {"G21", DENEB_GCODE_PASS, "", NULL, 0},
    {"M82", DENEB_GCODE_PASS, "", NULL, 0},
    {"M83", DENEB_GCODE_PASS, "", NULL, 0},
    {"M104", DENEB_GCODE_PASS, "ST", NULL, 0},
    {"M140", DENEB_GCODE_PASS, "S", NULL, 0},
    {"M106", DENEB_GCODE_PASS, "S", NULL, 0},
    {"M107", DENEB_GCODE_PASS, "", NULL, 0},
    {"M400", DENEB_GCODE_PASS, "", NULL, 0},
    {"M109", DENEB_GCODE_REWRITE, "S", NULL, 0},
    {"M190", DENEB_GCODE_REWRITE, "S", NULL, 0},
    {"M117", DENEB_GCODE_HOST, "", NULL, 0},
    /* Cura's existing prime marker and single tool stay quiet at admission. */
    {"G280", DENEB_GCODE_HOST, NULL, "unverified prime expansion", 0},
    {"T0", DENEB_GCODE_UNSUPPORTED, NULL, "outside the reviewed subset", 0},
    {"G28", DENEB_GCODE_HOST, NULL, "homing belongs to Deneb", 1},
    {"G4", DENEB_GCODE_UNSUPPORTED, NULL, "removed dwell handler", 1},
    {"G20", DENEB_GCODE_UNSUPPORTED, NULL, "inch units", 1},
    {"M201", DENEB_GCODE_UNSUPPORTED, NULL, "machine limit kept after the job", 1},
    {"M203", DENEB_GCODE_UNSUPPORTED, NULL, "machine limit kept after the job, except E", 1},
    {"M204", DENEB_GCODE_UNSUPPORTED, NULL, "acceleration kept after the job", 1},
    {"M205", DENEB_GCODE_UNSUPPORTED, NULL, "jerk kept after the job", 1},
    {"M142", DENEB_GCODE_PRIVATE, NULL, "frame light", 1},
    {"M291", DENEB_GCODE_PRIVATE, NULL, "bed configuration", 1},
    {"M292", DENEB_GCODE_PRIVATE, NULL, "hotend configuration", 1},
    {"M301", DENEB_GCODE_PRIVATE, NULL, "heater configuration", 1},
    {"M304", DENEB_GCODE_PRIVATE, NULL, "heater configuration", 1},
    {"M998", DENEB_GCODE_PRIVATE, NULL, "controller stop", 1}
};

/* Keep the file guard and offline explanations on the same list of
 * incompatible meanings in the Connect inventory. */
const deneb_gcode_rule_t *deneb_gcode_job_collision(unsigned m_code)
{
    static const deneb_gcode_rule_t power =
        {NULL, DENEB_GCODE_CONFLICT, NULL, "power budget", 1};
    static const deneb_gcode_rule_t stop =
        {NULL, DENEB_GCODE_CONFLICT, NULL, "quick stop", 1};
    static const deneb_gcode_rule_t flow =
        {NULL, DENEB_GCODE_CONFLICT, NULL, "flow sensor", 1};
    switch (m_code) {
    case 290: return &power;
    case 401: return &stop;
    case 405:
    case 406:
    case 407: return &flow;
    default: return NULL;
    }
}

static const deneb_gcode_rule_t machine_series =
    {"M12000-series", DENEB_GCODE_PRIVATE, NULL, "machine control", 1};

/* What admission refuses is decided by deneb_gcode_line_allowed alone.
 * The table never lists those opcodes; code is NULL so callers print the
 * canonical opcode. */
static const deneb_gcode_rule_t refused =
    {NULL, DENEB_GCODE_UNSUPPORTED, NULL, "refused at admission", 1};

const char *deneb_gcode_kind_name(deneb_gcode_kind_t kind)
{
    return kind < DENEB_GCODE_KINDS ? names[kind] : "unknown";
}

static const char *skip_space(const char *p)
{
    return p + strspn(p, " \t");
}

const deneb_gcode_rule_t *deneb_gcode_rule_find(const char *line,
                                                char code[DENEB_GCODE_CODE_SIZE])
{
    /* Recognize blocked commands even if padded, lowercase or numbered.
     * Only canonical forms can pass the offline syntax check. */
    const char *p = skip_space(line);
    code[0] = '\0';
    if (toupper((unsigned char)*p) == 'N') {
        p = skip_space(p + 1);
        p = skip_space(p + strspn(p, "0123456789"));
    }
    int letter = toupper((unsigned char)*p);
    if (letter != 'M' && letter != 'G' && letter != 'T')
        return NULL;
    p = skip_space(p + 1);
    size_t len = strspn(p, "0123456789");
    while (len > 1 && *p == '0') {
        ++p;
        --len;
    }
    if (!len || len > DENEB_GCODE_CODE_SIZE - 3)
        return NULL;
    code[0] = (char)letter;
    memcpy(code + 1, p, len);
    code[len + 1] = '\0';
    if (!deneb_gcode_line_allowed(code, DENEB_GCODE_JOB)) {
        const deneb_gcode_rule_t *collision = letter == 'M' ?
            deneb_gcode_job_collision((unsigned)strtoul(code + 1, NULL, 10)) : NULL;
        return collision ? collision : &refused;
    }
    if (letter == 'M' && len == 5 && !strncmp(p, "120", 3))
        return &machine_series;
    for (size_t i = 0; i < sizeof(rules) / sizeof(rules[0]); ++i) {
        if (!strcmp(rules[i].code, code))
            return &rules[i];
    }
    return NULL;
}

void deneb_gcode_report_line(deneb_gcode_report_t *report, unsigned long line,
                             const char *command)
{
    char code[DENEB_GCODE_CODE_SIZE];
    const deneb_gcode_rule_t *rule = deneb_gcode_rule_find(command, code);
    if (rule && !rule->warn)
        return;
    if (!report->warnings++) {
        report->first_line = line;
        memcpy(report->first_code, code, sizeof(code));
        report->first_reason = rule ? rule->reason : "outside the reviewed command set";
    }
}

/* True when the line is allowed once its first opcode becomes number 0.
 * That opcode leads the line, after an optional N number, so the first
 * G or M letter is it. */
static int allowed_without_opcode(const char *command)
{
    char line[DENEB_PRINTSVC_MAX_GCODE_LINE];
    size_t len = strlen(command);
    if (len >= sizeof(line))
        return 0;
    memcpy(line, command, len + 1);
    char *p = line + strcspn(line, "GgMm");
    if (!*p || !isdigit((unsigned char)p[1]))
        return 0;
    size_t digits = strspn(p + 1, "0123456789");
    p[1] = '0';
    memmove(p + 2, p + 1 + digits, strlen(p + 1 + digits) + 1);
    return deneb_gcode_line_allowed(line, DENEB_GCODE_JOB);
}

void deneb_gcode_report_refused(deneb_gcode_report_t *report, const char *command)
{
    char code[DENEB_GCODE_CODE_SIZE];
    deneb_gcode_rule_find(command, code);
    /* Name the opcode only when it alone is refused. A second opcode,
     * parenthesis, bad line number or blank between the letter and its
     * number is reported as malformed. */
    if (code[0] && !deneb_gcode_line_allowed(code, DENEB_GCODE_JOB) &&
        allowed_without_opcode(command))
        memcpy(report->refused_code, code, sizeof(code));
    else
        report->refused_code[0] = '\0';
}

int deneb_gcode_report_refusal(const deneb_gcode_report_t *report, unsigned long line,
                               char *out, size_t out_sz)
{
    int n = report->refused_code[0] ?
        snprintf(out, out_sz, "unsupported G-code %s on line %lu", report->refused_code, line) :
        snprintf(out, out_sz, "unsupported or malformed G-code on line %lu", line);
    return n < 0 || (size_t)n >= out_sz ? -1 : 0;
}

int deneb_gcode_report_warning(const deneb_gcode_report_t *report, char *out, size_t out_sz)
{
    if (!report->warnings) {
        if (out_sz)
            out[0] = '\0';
        return 0;
    }
    int n = snprintf(out, out_sz, "%s on line %lu: %s; %lu line%s outside the reviewed command set",
                     report->first_code[0] ? report->first_code : "command",
                     report->first_line, report->first_reason, report->warnings,
                     report->warnings == 1 ? "" : "s");
    return n < 0 || (size_t)n >= out_sz ? -1 : 1;
}
