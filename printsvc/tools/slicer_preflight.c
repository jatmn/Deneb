/* SPDX-License-Identifier: MPL-2.0 */
/* Offline policy for completed, plain-text slicer output. The allowlist
 * deliberately accepts a subset of the stream reader's input. Unknown
 * commands and unverified fields fail here. Production command generation
 * and rewrites stay in gcode_command and gcode_rewrite. This tool checks
 * their rewrites without participating in job admission or transport.
 * The command table is shared with admission in gcode_report. */
#define _POSIX_C_SOURCE 200809L
#include "gcode_command.h"
#include "gcode_report.h"
#include "gcode_rewrite.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
    PASS = DENEB_GCODE_PASS, REWRITE = DENEB_GCODE_REWRITE, HOST = DENEB_GCODE_HOST,
    PRIVATE = DENEB_GCODE_PRIVATE, UNSUPPORTED = DENEB_GCODE_UNSUPPORTED,
    CONFLICT = DENEB_GCODE_CONFLICT, KINDS = DENEB_GCODE_KINDS
};
typedef deneb_gcode_rule_t rule_t;

struct report {
    uint64_t count[KINDS];
    uint64_t rejected;
    bool absolute_profile, xyz, e_mode, origin, extrusion;
};

static void reject(struct report *report, uint64_t number, int kind,
                   const char *code, const char *reason)
{
    /* The code is a table entry or a canonical opcode of at most five
     * digits. Never print other input: a filename, parameter, comment or
     * display message. */
    fprintf(stderr, "line %" PRIu64 ": %s %s (%s)\n",
            number, deneb_gcode_kind_name(kind), code, reason);
    report->count[kind]++;
    report->rejected++;
}

static char *skip_space(char *p)
{
    return p + strspn(p, " \t");
}

/* Parse each decimal separately. In compact moves E starts an extrusion
 * field, not a floating point exponent. Do not accept a second command. */
static bool fields_valid(char *p, const rule_t *rule)
{
    bool seen[26] = {false};
    while (*(p = skip_space(p))) {
        char field = *p++;
        if (field < 'A' || field > 'Z' || !strchr(rule->fields, field) ||
            seen[field - 'A'])
            return false;
        seen[field - 'A'] = true;
        char *start = p;
        if (*p == '-' || *p == '+')
            ++p;
        size_t whole = strspn(p, "0123456789");
        p += whole;
        if (*p == '.') {
            ++p;
            size_t fraction = strspn(p, "0123456789");
            if (!whole && !fraction)
                return false;
            p += fraction;
        } else if (!whole)
            return false;
        char next = *p;
        *p = 0;
        errno = 0;
        float value = strtof(start, NULL);
        *p = next;
        if (errno || !isfinite(value) || (field == 'T' && value != 0))
            return false;
        if (field == 'S') {
            float limit = !strcmp(rule->code, "M106") ? DENEB_GCODE_FAN_MAX_PWM :
                          !strcmp(rule->code, "M140") || !strcmp(rule->code, "M190") ?
                          DENEB_GCODE_MAX_BED_TEMP_C : DENEB_GCODE_MAX_NOZZLE_TEMP_C;
            if (value < 0 || value > limit)
                return false;
        }
    }
    if (strchr(rule->fields, 'I') && !seen['I' - 'A'] && !seen['J' - 'A'])
        return false;
    return !strchr(rule->fields, 'S') || !strcmp(rule->code, "M106") || seen['S' - 'A'];
}

static bool matches_host(const rule_t *rule, const char *line)
{
    deneb_gcode_rewrite_t rewrite;
    /* Exactly the decision used by deneb_gcode_stream_next. A new host
     * rewrite must also invalidate a formerly pass-through assumption. */
    int rc = deneb_gcode_rewrite_special(line, 1, &rewrite);
    if (rule->kind == PASS)
        return rc == 0;
    if (rc != 1)
        return false;
    if (rule->kind == HOST)
        return rewrite.count == 0; /* M117 is consumed as a message. */
    if (rewrite.count != 1)
        return false;
    bool nozzle = !strcmp(rule->code, "M109");
    const char *prefix = nozzle ? "M104 S" : "M140 S";
    if (strncmp(rewrite.commands[0], prefix, strlen(prefix)) ||
        rewrite.wait_for_nozzle != nozzle || rewrite.wait_for_bed != !nozzle)
        return false;
    const char *target = rewrite.commands[0] + strlen(prefix);
    char *end;
    float value = strtof(target, &end);
    return end != target && !*end && value == rewrite.wait_target;
}

/* For candidate absolute-mode exports only. Run after syntax validation
 * so comments, M117 messages and invalid lines cannot set mode flags. */
static const char *profile_issue(struct report *r, const char *code, char *args)
{
    if (!strcmp(code, "G91") || !strcmp(code, "M83"))
        return "relative mode in absolute profile";
    if (!strcmp(code, "G90")) {
        r->xyz = true;
        r->e_mode = false;
    } else if (!strcmp(code, "M82")) {
        if (!r->xyz)
            return "select G90 before M82";
        r->e_mode = true;
    } else if (!strcmp(code, "G92")) {
        if (!r->e_mode || strcmp(skip_space(args), "E0"))
            return "only G92 E0 after G90 and M82 is allowed";
        r->origin = true;
    } else if (code[0] == 'G') {
        if (!r->xyz)
            return "missing G90 before motion";
        if (strchr(args, 'E')) {
            if (!r->e_mode || !r->origin)
                return "missing M82 or explicit extrusion origin";
            r->extrusion = true;
        }
    }
    return NULL;
}

static void classify(struct report *report, uint64_t number, char *raw, bool malformed)
{
    char *line = skip_space(raw);
    if (malformed) {
        reject(report, number, UNSUPPORTED, "record", "binary, malformed or too long");
        return;
    }
    if (!*line)
        return;
    size_t len = strlen(line);
    while (len && (line[len - 1] == ' ' || line[len - 1] == '\t'))
        line[--len] = 0;

    char opcode[DENEB_GCODE_CODE_SIZE];
    const rule_t *rule = deneb_gcode_rule_find(line, opcode);
    if (!rule) {
        reject(report, number, UNSUPPORTED, opcode[0] ? opcode : "command",
               "outside the reviewed subset");
        return;
    }
    if (rule->reason) {
        reject(report, number, rule->kind, rule->code ? rule->code : opcode, rule->reason);
        return;
    }
    size_t code_len = strlen(rule->code);
    if (strncmp(line, rule->code, code_len) || strchr(line, '\t') ||
        (rule->kind != HOST && !fields_valid(line + code_len, rule))) {
        reject(report, number, UNSUPPORTED, rule->code, "noncanonical syntax or parameters");
        return;
    }
    if (rule->kind == PASS && len > DENEB_GCODE_CONNECT_MAX_COMMAND_BYTES) {
        reject(report, number, UNSUPPORTED, rule->code, "Connect length limit");
        return;
    }
    if (!matches_host(rule, line)) {
        reject(report, number, UNSUPPORTED, rule->code, "production stream behavior differs");
        return;
    }
    if (report->absolute_profile) {
        const char *issue = profile_issue(report, rule->code, line + code_len);
        if (issue) {
            reject(report, number, CONFLICT, rule->code, issue);
            return;
        }
    }
    report->count[rule->kind]++;
}

static int scan(FILE *input, struct report *report)
{
    uint64_t number = 0;
    int ch;
    do {
        char line[DENEB_PRINTSVC_MAX_GCODE_LINE];
        size_t used = 0;
        bool comment = false, malformed = false, cr = false;
        while ((ch = fgetc(input)) != EOF && ch != '\n') {
            if (cr || !ch)
                malformed = true;
            cr = ch == '\r';
            if (ch == ';')
                comment = true;
            if (comment || cr)
                continue;
            if ((ch != '\t' && (ch < 32 || ch > 126)) || used == sizeof(line) - 1)
                malformed = true;
            else
                line[used++] = (char)ch;
        }
        if (ferror(input))
            return 2;
        line[used] = 0;
        classify(report, ++number, line, malformed || (cr && ch == EOF));
    } while (ch != EOF);
    return 0;
}

static int summary(const struct report *report)
{
    for (int i = 0; i < KINDS; ++i)
        printf("%s=%" PRIu64 " ", deneb_gcode_kind_name((deneb_gcode_kind_t)i), report->count[i]);
    printf("rejected=%" PRIu64 "\n", report->rejected);
    if (!report->rejected && !report->count[PASS] && !report->count[REWRITE]) {
        fputs("no executable commands\n", stderr);
        return 1;
    }
    if (report->absolute_profile && !report->extrusion) {
        fputs("no extrusion move in absolute profile\n", stderr);
        return 1;
    }
    return report->rejected ? 1 : 0;
}

static bool same_file(const struct stat *before, const struct stat *after)
{
    return S_ISREG(after->st_mode) && before->st_dev == after->st_dev &&
           before->st_ino == after->st_ino && before->st_size == after->st_size &&
           before->st_ctim.tv_sec == after->st_ctim.tv_sec &&
           before->st_ctim.tv_nsec == after->st_ctim.tv_nsec;
}

int main(int argc, char **argv)
{
    bool absolute = argc == 3 && !strcmp(argv[1], "--absolute-profile");
    if (!absolute && (argc != 2 || !strcmp(argv[1], "--absolute-profile"))) {
        fputs("usage: deneb-slicer-preflight [--absolute-profile] FILE.gcode\n", stderr);
        return 2;
    }
    const char *path = argv[argc - 1];
    struct stat before, actual;
    if (lstat(path, &before) || !S_ISREG(before.st_mode))
        goto error;
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0)
        goto error;
    FILE *input = NULL;
    if (!fstat(fd, &actual) && same_file(&before, &actual))
        input = fdopen(fd, "rb");
    if (!input) {
        close(fd);
        goto error;
    }
    struct report report = {.absolute_profile = absolute};
    bool complete = !scan(input, &report) && ftello(input) == before.st_size &&
                    !lstat(path, &actual) && same_file(&before, &actual);
    if (fclose(input) || !complete)
        goto error;
    return summary(&report);
error:
    fputs("cannot read a stable regular input file\n", stderr);
    return 2;
}
