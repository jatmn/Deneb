/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "admin_usb.h"
#include "admin_settings.h"
#include "print_job_file.h"
#include "print_utf8.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef DENEB_ADMIN_ROOT
#define DENEB_ADMIN_ROOT ""
#endif
#define USB_OWNER DENEB_ADMIN_ROOT "/usr/bin/deneb-ui"
#ifndef DENEB_USB_LIST_MS
#define DENEB_USB_LIST_MS 7000
#endif
#ifndef DENEB_USB_SAVE_MS
#define DENEB_USB_SAVE_MS 25000
#endif
#ifndef DENEB_USB_UPDATES_MS
#define DENEB_USB_UPDATES_MS 25000
#endif
#define CANCEL_MS 500
/* A save child inherits the handler's queue reservation here. */
#define QUEUE_FD 3
_Static_assert(DENEB_USB_SAVE_MS > CANCEL_MS, "USB save deadline must allow cancellation");
#define HEX "0123456789abcdef"
#define DIGITS "0123456789"

bool admin_usb_available(enum admin_action action)
{
    const char *marker;
    switch (action) {
    case ADMIN_USB_LIST:
    case ADMIN_USB_SAVE: marker = DENEB_ADMIN_ROOT "/usr/share/deneb/usb-jobs"; break;
    case ADMIN_USB_UPDATES: marker = DENEB_ADMIN_ROOT "/usr/share/deneb/usb-updates"; break;
    case ADMIN_USB_VERSIONS: marker = DENEB_ADMIN_ROOT "/usr/share/deneb/usb-versions"; break;
    default: return false;
    }
    return deneb_web_pages_enabled() == 1 && !access(marker, F_OK) && !access(USB_OWNER, X_OK);
}

static bool printable(const char *name)
{
    return deneb_print_job_file_has_extension(name, ".gcode") ||
           deneb_print_job_file_has_extension(name, ".ufp");
}

static bool relative_path(const char *path)
{
    if (!*path || strlen(path) > 127) return false;
    for (const unsigned char *p = (const unsigned char *)path; *p;) {
        if (*p < 32 || *p == 127 || *p == '\\' ||
            ((p == (const unsigned char *)path || p[-1] == '/') && (*p == '.' || *p == '/')))
            return false;
        size_t n = *p < 128 ? 1 : utf8_character_length(p);
        if (!n || (*p == '/' && !p[1])) return false;
        p += n;
    }
    return true;
}

bool admin_usb_valid(bool save, const char *request)
{
    size_t n = strspn(request, save ? HEX : DIGITS);
    if (!n || request[n] != '\n') return false;
    const char *path = request + n + 1;
    if (save) return n == 64 && relative_path(path) && printable(path);
    return n <= 5 && (n == 1 || *request != '0') && atoi(request) % 8 == 0 &&
           (!*path || relative_path(path));
}

/* Accept only the media owner's compact records, in its fixed field
 * order. Do not forward arbitrary output or partial directory listings. */
static bool take(const char **text, const char *prefix)
{
    size_t length = strlen(prefix);
    if (strncmp(*text, prefix, length)) return false;
    *text += length;
    return true;
}

static bool leaf(const char **text, char name[128])
{
    size_t n = 0;
    if (!take(text, "\"")) return false;
    while (**text && **text != '"') {
        if (n == 127) return false;
        if (take(text, "\\") && **text != '"') return false;
        name[n++] = *(*text)++;
    }
    name[n] = '\0';
    return take(text, "\"") && !strchr(name, '/') && relative_path(name);
}

/* The first six counters cover at most 128 root entries. A version
 * review must also classify every signed image exactly once. */
static bool valid_updates(const char *text, bool versions)
{
    enum { FILE_COUNTS = 6 };
    static const char *const fields[] = {
        "{\"signed\":", ",\"bad_signature\":", ",\"wrong_board\":",
        ",\"stock\":", ",\"raw\":", ",\"legacy\":",
        ",\"newer\":", ",\"same\":", ",\"older\":", ",\"unordered\":"
    };
    size_t count = versions ? sizeof(fields) / sizeof(*fields) : FILE_COUNTS;
    unsigned total = 0, signed_images = 0, reviewed = 0;
    for (size_t i = 0; i < count; ++i) {
        if (!take(&text, fields[i])) return false;
        size_t n = strspn(text, DIGITS);
        if (!n || n > 3 || (n > 1 && *text == '0')) return false;
        unsigned value = atoi(text);
        if (!i) signed_images = value;
        if (i < FILE_COUNTS) total += value;
        else reviewed += value;
        text += n;
    }
    return total <= 128 && (!versions || reviewed == signed_images) && !strcmp(text, "}");
}

static bool valid_reply(const char *text, const char *request, bool save)
{
    char name[128];
    const char *path = strchr(request, '\n') + 1;
    if (save) {
        const char *base = strrchr(path, '/');
        base = base ? base + 1 : path;
        char converted[128];
        if (deneb_print_job_file_has_extension(base, ".ufp")) {
            if (deneb_print_job_file_replace_extension(base, ".gcode", converted, sizeof(converted)))
                return false;
            base = converted;
        }
        return take(&text, "{\"saved\":true,\"name\":") && leaf(&text, name) &&
               !strcmp(name, base) && !strcmp(text, "}");
    }
    if (!take(&text, "{\"files\":[")) return false;
    unsigned count = 0;
    while (*text != ']') {
        if (count == 8 || (count && !take(&text, ",")) ||
            !take(&text, "{\"name\":") || !leaf(&text, name) ||
            strlen(name) + (*path ? strlen(path) + 1 : 0) > 127)
            return false;
        ++count;
        if (take(&text, ",\"folder\":true}")) continue;
        if (!printable(name) || !take(&text, ",\"bytes\":") || *text == '0')
            return false;
        size_t digits = strspn(text, DIGITS);
        if (!digits || digits > 15) return false;
        text += digits;
        if (!take(&text, ",\"id\":\"") || strspn(text, HEX) != 64) return false;
        text += 64;
        if (!take(&text, "\"}")) return false;
    }
    return !strcmp(text, "],\"more\":false}") ||
           (count == 8 && !strcmp(text, "],\"more\":true}"));
}

/* An uninterruptible media read can outlive SIGKILL. Keep at most one
 * such child, never block on waitpid, and reap it before the next scan. */
static pid_t child;

static bool reap(int *status)
{
    if (!child) return true;
    pid_t pid;
    do {
        pid = waitpid(child, status, WNOHANG);
    } while (pid < 0 && errno == EINTR);
    if (pid != child) return false;
    child = 0;
    return true;
}

static int run_owner(http_response_t *resp, char reply[4096])
{
    bool save = resp->admin_action == ADMIN_USB_SAVE;
    bool versions = resp->admin_action == ADMIN_USB_VERSIONS;
    bool updates = versions || resp->admin_action == ADMIN_USB_UPDATES;
    char *request = versions ? "versions" : updates ? "updates" : resp->file_request;
    int status, channel[2];
    if (!reap(&status)) return 3;
    if (pipe2(channel, O_CLOEXEC | O_NONBLOCK)) return -1;
    pid_t pid = fork();
    if (!pid) {
        char *command = versions ? "--web-usb-versions" : updates ? "--web-usb-updates" :
                        save ? "--web-usb-save" : "--web-usb-list";
        char *const args[] = {USB_OWNER, command, request, NULL};
        char *const env[] = {"PATH=/usr/sbin:/usr/bin:/sbin:/bin", NULL};
        int sink = open("/dev/null", O_RDWR);
        if (setpgid(0, 0) || sink < 0 || dup2(channel[1], STDOUT_FILENO) < 0 ||
            fcntl(STDOUT_FILENO, F_SETFD, 0) || dup2(sink, STDIN_FILENO) < 0 ||
            dup2(sink, STDERR_FILENO) < 0 ||
            (save && (dup2(resp->queue_lock, QUEUE_FD) < 0 || fcntl(QUEUE_FD, F_SETFD, 0))) ||
            syscall(SYS_close_range, save ? QUEUE_FD + 1U : 3U, ~0U, 0))
            _exit(1);
        execve(args[0], args, env);
        _exit(1);
    }
    close(channel[1]);
    int result = pid < 0 ? -1 : 1;
    if (pid > 0) {
        child = pid;
        struct pollfd pfd = {.fd = syscall(SYS_pidfd_open, pid, 0), .events = POLLIN};
        int deadline = updates ? DENEB_USB_UPDATES_MS :
                       save ? DENEB_USB_SAVE_MS - CANCEL_MS : DENEB_USB_LIST_MS;
        if (pfd.fd < 0 || poll(&pfd, 1, deadline) != 1 || !(pfd.revents & POLLIN)) {
            /* Let the importer remove partial staging first. The outcome
             * remains unknown even if it exits cleanly during cancellation. */
            if (save && pfd.fd >= 0) {
                kill(pid, SIGTERM);
                (void)poll(&pfd, 1, CANCEL_MS);
            }
            kill(-pid, SIGKILL);
            kill(pid, SIGKILL);
            if (pfd.fd >= 0) (void)poll(&pfd, 1, 100);
            (void)reap(&status);
        } else if (reap(&status) && WIFEXITED(status)) {
            /* One complete response fits in a Linux pipe. Require EOF. */
            ssize_t n = read(channel[0], reply, 4096);
            int code = WEXITSTATUS(status);
            char extra;
            if (!n && code >= 2 && code <= (updates ? 3 : 7)) result = code;
            if (!code && n > 0 && n < 4096 && !memchr(reply, 0, n) &&
                read(channel[0], &extra, 1) == 0) {
                reply[n] = '\0';
                if (updates ? valid_updates(reply, versions) : valid_reply(reply, request, save)) result = 0;
            }
        }
        if (pfd.fd >= 0) close(pfd.fd);
    }
    close(channel[0]);
    return result;
}

void admin_usb_execute(http_response_t *resp)
{
    static const char *const reasons[] = {"absent", "busy", "changed", "exists", "space", "size"};
    char body[4096];
    int result = run_owner(resp, body);
    /* A child stuck in media I/O keeps the queue reserved until it exits. */
    if (resp->admin_action == ADMIN_USB_SAVE) close(resp->queue_lock);
    if (result < 0 || result == 1) {
        resp->status_code = 503;
        api_http_set_body_str(resp, result < 0 ? "{\"outcome\":\"rejected\"}" :
                                                "{\"outcome\":\"unknown\"}");
        return;
    }
    if (result) {
        resp->status_code = 409;
        snprintf(body, sizeof(body), "{\"outcome\":\"rejected\",\"reason\":\"%s\"}",
                 reasons[result - 2]);
    }
    api_http_set_body_str(resp, body);
}
