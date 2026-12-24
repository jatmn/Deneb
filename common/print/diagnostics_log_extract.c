/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "diagnostics_log_extract.h"

#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* The writer keeps each of its two files under half of this. */
#define LOG_FILE_MAX (1024 * 1024)

void deneb_log_plain_text(char *out, size_t size, const char *text)
{
    size_t n = strspn(text, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789 .,:_!?()[]=+-");
    snprintf(out, size, "%.*s", (int)n, text);
}

/* Take one key=value field. The value is a bare word, or quoted with \"
 * and \\ inside. NULL at the end of the line or when it is malformed. */
static const char *next_field(const char *p, char *key, size_t key_size,
                              char *value, size_t value_size)
{
    p += strspn(p, " ");
    size_t n = strcspn(p, "= \n");
    if (!n || p[n] != '=' || n >= key_size)
        return NULL;
    memcpy(key, p, n);
    key[n] = '\0';
    p += n + 1;
    if (*p != '"') {
        n = strcspn(p, " \n");
        snprintf(value, value_size, "%.*s", (int)n, p);
        return p + n;
    }
    size_t used = 0;
    for (++p; *p && *p != '"'; ++p) {
        if (*p == '\\' && p[1])
            ++p;
        if (used + 1 < value_size)
            value[used++] = *p;
    }
    value[used] = '\0';
    return *p ? p + 1 : NULL;
}

typedef struct {
    char time[32], event[16], phase[16], key[32], detail[128];
    char nozzle_target[16], bed_target[16], resend[16], reject[16];
    bool active;
} record_t;

static void append(char *out, size_t *used, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int n = vsnprintf(out + *used, DENEB_LOG_EXTRACT_LINE_SIZE - *used, format, args);
    va_end(args);
    if (n > 0)
        *used += (size_t)n < DENEB_LOG_EXTRACT_LINE_SIZE - *used ?
            (size_t)n : DENEB_LOG_EXTRACT_LINE_SIZE - *used - 1;
}

/* Keep only fields that hold numbers or the service's own words. */
static bool read_record(const char *line, record_t *record, char *out)
{
    static const char *const kept[] = {
        "stock.req", "stock.headTcur", "stock.headTset", "stock.bedTcur", "stock.bedTset",
        "stock.x", "stock.y", "stock.z", "stock.fault", "native.phase", "native.active",
        "serial.ack", "serial.resend", "serial.reject", "native.jobLine",
        "native.plannerStarvation", "native.errorKey", "native.errorDetail",
        "command.verb", "command.gcodeCount", "result", "rc", "latencyMs"
    };
    const struct { const char *key; char *out; size_t size; } named[] = {
        {"native.phase", record->phase, sizeof(record->phase)},
        {"native.errorKey", record->key, sizeof(record->key)},
        {"native.errorDetail", record->detail, sizeof(record->detail)},
        {"stock.headTset", record->nozzle_target, sizeof(record->nozzle_target)},
        {"stock.bedTset", record->bed_target, sizeof(record->bed_target)},
        {"serial.resend", record->resend, sizeof(record->resend)},
        {"serial.reject", record->reject, sizeof(record->reject)}
    };
    char key[32], value[256], plain[128];
    memset(record, 0, sizeof(*record));

    const char *p = next_field(line, key, sizeof(key), value, sizeof(value));
    if (!p || strcmp(key, "ts"))
        return false;
    deneb_log_plain_text(record->time, sizeof(record->time), value);
    p = next_field(p, key, sizeof(key), value, sizeof(value));
    if (!p || strcmp(key, "event"))
        return false;
    deneb_log_plain_text(record->event, sizeof(record->event), value);
    size_t used = 0;
    append(out, &used, "%s %s", record->time, record->event);

    while (p[strspn(p, " \n")]) {
        p = next_field(p, key, sizeof(key), value, sizeof(value));
        if (!p)
            return false;
        for (size_t i = 0; i < sizeof(named) / sizeof(named[0]); ++i)
            if (!strcmp(key, named[i].key))
                snprintf(named[i].out, named[i].size, "%.*s", (int)named[i].size - 1, value);
        if (!strcmp(key, "native.active"))
            record->active = !strcmp(value, "1");
        for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); ++i) {
            if (strcmp(key, kept[i]))
                continue;
            deneb_log_plain_text(plain, sizeof(plain), value);
            append(out, &used, strchr(plain, ' ') ? " %s='%s'" : " %s=%s", key, plain);
        }
    }
    return true;
}

/* An idle or stopped printer repeats its status every minute. */
static bool repeats(const record_t *now, const record_t *before)
{
    return !now->active && !before->active && !strcmp(now->phase, before->phase) &&
           !strcmp(now->key, before->key) && !strcmp(now->detail, before->detail) &&
           !strcmp(now->nozzle_target, before->nozzle_target) &&
           !strcmp(now->bed_target, before->bed_target) &&
           !strcmp(now->resend, before->resend) && !strcmp(now->reject, before->reject);
}

static void read_file(int fd, record_t *status, deneb_log_extract_t *out)
{
    FILE *file = fdopen(fd, "r");
    if (!file) {
        close(fd);
        return;
    }
    char line[2304], kept[DENEB_LOG_EXTRACT_LINE_SIZE];
    bool whole = true;
    while (fgets(line, sizeof(line), file)) {
        /* Skip a line that is too long, and the last one while the
         * service is still writing it. */
        bool ends = strchr(line, '\n') != NULL, first = whole;
        whole = ends;
        if (!first || !ends || line[0] == '#')
            continue;
        record_t now;
        if (!read_record(line, &now, kept))
            continue;
        if (!strcmp(now.event, "status")) {
            bool fault = now.key[0] && strcmp(now.key, "none");
            if (fault && (strcmp(now.key, status->key) || strcmp(now.detail, status->detail))) {
                /* The first status that is left can be a repeat. */
                snprintf(out->fault_time, sizeof(out->fault_time), "%s",
                         status->event[0] ? now.time : "");
                memcpy(out->fault_key, now.key, sizeof(out->fault_key));
                memcpy(out->fault_detail, now.detail, sizeof(out->fault_detail));
            }
            bool skip = repeats(&now, status);
            *status = now;
            if (skip)
                continue;
        } else if (!strcmp(now.event, "log_open") && !status->event[0]) {
            memcpy(status->event, now.event, sizeof(status->event));
        }
        snprintf(out->lines[out->next], sizeof(out->lines[0]), "%s", kept);
        out->next = (out->next + 1) % DENEB_LOG_EXTRACT_LINES;
        if (out->count < DENEB_LOG_EXTRACT_LINES)
            ++out->count;
    }
    fclose(file);
}

/* No lock: the service drops an event it cannot write at once, and its
 * rotation only renames files, so an open one keeps its content. */
static int open_file(int dir, const char *name, struct stat *st)
{
    char header[sizeof(DENEB_SD_LOG_HEADER) - 1];
    int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return -1;
    if (fstat(fd, st) || !S_ISREG(st->st_mode) || st->st_uid != geteuid() || st->st_nlink != 1 ||
        st->st_size > LOG_FILE_MAX || pread(fd, header, sizeof(header), 0) != sizeof(header) ||
        memcmp(header, DENEB_SD_LOG_HEADER, sizeof(header))) {
        close(fd);
        return -1;
    }
    return fd;
}

bool deneb_log_extract(int dir, deneb_log_extract_t *out)
{
    struct stat current, previous;
    memset(out, 0, sizeof(*out));
    int fd = open_file(dir, DENEB_SD_LOG_NAME, &current);
    int older = open_file(dir, DENEB_SD_LOG_NAME DENEB_DIAG_PREVIOUS_SUFFIX, &previous);
    if (fd < 0 && older < 0)
        return false;
    record_t status = {0};
    /* A rotation between the two opens gives the same file twice. */
    if (older >= 0 && fd >= 0 && current.st_ino == previous.st_ino)
        close(older);
    else if (older >= 0)
        read_file(older, &status, out);
    if (fd >= 0)
        read_file(fd, &status, out);
    return true;
}

const char *deneb_log_extract_line(const deneb_log_extract_t *log, unsigned index)
{
    unsigned first = log->next + DENEB_LOG_EXTRACT_LINES - log->count;
    return log->lines[(first + index) % DENEB_LOG_EXTRACT_LINES];
}
