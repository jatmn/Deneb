/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_REMOTE_ACTIVITY_H
#define DENEB_REMOTE_ACTIVITY_H

#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef DENEB_ADMIN_ROOT
#define DENEB_ADMIN_ROOT ""
#endif
#ifndef DENEB_ACTIVITY_PATH
#define DENEB_ACTIVITY_PATH DENEB_ADMIN_ROOT "/tmp/deneb-remote.activity"
#endif
enum { DENEB_EVENT_SIZE = 64, DENEB_EVENT_LIMIT = 128 };

static inline int activity_file(int flags, struct stat *st)
{
    int fd = open(DENEB_ACTIVITY_PATH, flags | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (fd < 0)
        return -1;
    if (fstat(fd, st) || !S_ISREG(st->st_mode) || st->st_uid != geteuid() ||
        st->st_nlink != 1 || (st->st_mode & 077)) {
        close(fd);
        return -1;
    }
    return fd;
}

/* Only the API event loop writes. A matched route is an attempt, never
 * proof of physical execution. No user-supplied strings enter the file. */
static inline void deneb_remote_attempt(const char *pattern, const char *method, bool denied)
{
    if ((strcmp(method, "POST") && strcmp(method, "PUT") && strcmp(method, "DELETE")) ||
        !strncmp(pattern, "/cluster-api/v1/materials", sizeof("/cluster-api/v1/materials") - 1) ||
        !strncmp(pattern, "/api/v1/auth/", sizeof("/api/v1/auth/") - 1) ||
        !strcmp(pattern, "/api/v1/deneb/auth"))
        return;
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now))
        return;
    const char *group = !strncmp(pattern, "/cluster-api/", sizeof("/cluster-api/") - 1) ? "cluster" :
                        !strncmp(pattern, "/api/v1/deneb/", sizeof("/api/v1/deneb/") - 1) ? "settings" :
                        !strncmp(pattern, "/api/v1/print_job", sizeof("/api/v1/print_job") - 1) ? "job" : "printer";
    const char *verb = !strcmp(method, "PUT") ? "put" :
                       !strcmp(method, "POST") ? "post" : "delete";
    struct stat st;
    int fd = activity_file(O_WRONLY | O_CREAT | O_APPEND, &st);
    if (fd < 0)
        return;
    char line[DENEB_EVENT_SIZE];
    int n = snprintf(line, sizeof(line), "%lld %s %s %s", (long long)now.tv_sec,
                     denied ? "denied" : "routed", group, verb);
    if (n > 0 && n < DENEB_EVENT_SIZE - 1 &&
        ((st.st_size % DENEB_EVENT_SIZE == 0 &&
          st.st_size < DENEB_EVENT_SIZE * DENEB_EVENT_LIMIT) || !ftruncate(fd, 0))) {
        memset(line + n, ' ', sizeof(line) - n);
        line[sizeof(line) - 1] = '\n';
        (void)write(fd, line, sizeof(line));
    }
    close(fd);
}

enum { DENEB_ACTIVITY_ROWS = 5 };
typedef struct {
    long long age;
    enum { LAN_CLUSTER, LAN_JOB, LAN_PRINTER, LAN_SETTINGS } group;
    const char *method;
    bool denied;
} deneb_remote_event_t;

/* Read only the visible tail. Never return strings from the file. An
 * interrupted rotation or malformed record ends the usable history. */
static inline unsigned deneb_remote_history(deneb_remote_event_t events[DENEB_ACTIVITY_ROWS])
{
    struct stat st;
    int fd = activity_file(O_RDONLY, &st);
    if (fd < 0)
        return 0;
    char rows[DENEB_ACTIVITY_ROWS][DENEB_EVENT_SIZE];
    size_t bytes = st.st_size > (off_t)sizeof(rows) ? sizeof(rows) : (size_t)st.st_size;
    bool ok = st.st_size > 0 && st.st_size <= DENEB_EVENT_SIZE * DENEB_EVENT_LIMIT &&
              !(st.st_size % DENEB_EVENT_SIZE) &&
              pread(fd, rows, bytes, st.st_size - (off_t)bytes) == (ssize_t)bytes;
    close(fd);
    struct timespec now;
    if (!ok || clock_gettime(CLOCK_MONOTONIC, &now))
        return 0;

    unsigned count = 0;
    for (size_t i = bytes / DENEB_EVENT_SIZE; i > 0; i--) {
        char *line = rows[i - 1];
        if (line[DENEB_EVENT_SIZE - 1] != '\n')
            break;
        line[DENEB_EVENT_SIZE - 1] = '\0';
        size_t digits = strspn(line, "0123456789");
        if (!digits || digits > 18 || line[digits] != ' ')
            break;
        long long stamp = strtoll(line, NULL, 10);
        if (stamp > now.tv_sec)
            break;
        char *result = line + digits + 1;
        char *group = strchr(result, ' ');
        if (!group) break;
        *group++ = '\0';
        char *verb = strchr(group, ' ');
        if (!verb) break;
        *verb++ = '\0';
        char *pad = strchr(verb, ' ');
        if (!pad || pad + strspn(pad, " ") != line + DENEB_EVENT_SIZE - 1)
            break;
        *pad = '\0';
        deneb_remote_event_t event = { .age = now.tv_sec - stamp };
        if (!strcmp(result, "denied")) event.denied = true;
        else if (strcmp(result, "routed")) break;
        if (!strcmp(group, "cluster")) event.group = LAN_CLUSTER;
        else if (!strcmp(group, "settings")) event.group = LAN_SETTINGS;
        else if (!strcmp(group, "job")) event.group = LAN_JOB;
        else if (!strcmp(group, "printer")) event.group = LAN_PRINTER;
        else break;
        if (!strcmp(verb, "post")) event.method = "POST";
        else if (!strcmp(verb, "put")) event.method = "PUT";
        else if (!strcmp(verb, "delete")) event.method = "DELETE";
        else break;
        events[count++] = event;
    }
    return count;
}

static inline bool deneb_remote_recent(void)
{
    struct timespec now;
    struct stat st;
    if (clock_gettime(CLOCK_MONOTONIC, &now))
        return false;
    int fd = activity_file(O_RDONLY, &st);
    if (fd < 0)
        return false;
    char line[DENEB_EVENT_SIZE + 1] = {0};
    long long stamp = 0;
    bool recent = st.st_size >= DENEB_EVENT_SIZE &&
        st.st_size <= DENEB_EVENT_SIZE * DENEB_EVENT_LIMIT && !(st.st_size % DENEB_EVENT_SIZE) &&
        pread(fd, line, DENEB_EVENT_SIZE, st.st_size - DENEB_EVENT_SIZE) == DENEB_EVENT_SIZE &&
        line[DENEB_EVENT_SIZE - 1] == '\n' && sscanf(line, "%18lld", &stamp) == 1 && stamp >= 0 && stamp <= now.tv_sec &&
        now.tv_sec - stamp < 15;
    close(fd);
    return recent;
}
#endif
