/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "config.h"
#include "diagnostics_log.h"
#include "print_control.h"
#include "print_state_rules.h"
#include "diagnostics_sd.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define DENEB_DIAG_HEARTBEAT_IDLE_MS 60000LL
#define DENEB_DIAG_HEARTBEAT_ACTIVE_MS 60000LL
#define DENEB_DIAG_MAX_LOG_BYTES (1024L * 1024L)
#define DENEB_DIAG_GENERATION_BYTES (DENEB_DIAG_MAX_LOG_BYTES / 2)
#ifdef DENEB_PRINTSVC_SD_LOG
#define LOG_PREFIX_BYTES ((off_t)(sizeof(DENEB_SD_LOG_HEADER) - 1))
#else
#define LOG_PREFIX_BYTES ((off_t)0)
#endif
#define DENEB_DIAG_RECHECK_MS 60000LL

typedef struct {
    deneb_print_state_t state;
    char req[32];
    char file[128];
    char firmware[64];
    char machine_type[16];
    int pcb_id;
    int pcb_id_valid;
    unsigned int flow_ack;
    unsigned int flow_resend;
    unsigned int flow_reject;
    unsigned int flow_inflight;
    char flow_last_response[96];
    unsigned int job_queue_depth;
    unsigned int job_line_number;
    unsigned int command_latency_ms;
    unsigned int planner_starvation_count;
    char error_detail[128];
} deneb_diag_snapshot_t;

#ifndef DENEB_PRINTSVC_SD_LOG
static const char primary_path[] = DENEB_PRINTSVC_DIAGNOSTIC_LOG;
static const char fallback_path[] = DENEB_PRINTSVC_DIAGNOSTIC_LOG_FALLBACK;
static char *custom_path;
#endif
/* Only the writer touches these. Image writes are relative to a leased
 * log directory for the duration of one event, including any rotation. */
static int log_dir = AT_FDCWD;
static const char *diag_path;
static int diag_fd = -1;
static off_t diag_bytes;
static long long next_check_ms;

static long long monotonic_ms(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static int append_bytes(int fd, const char *data, size_t length, size_t *written)
{
    while (length > 0) {
        ssize_t n = write(fd, data, length);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        *written += (size_t)n;
        data += n;
        length -= (size_t)n;
    }
    return 0;
}

static int log_name(char *out, size_t capacity, const char *path, const char *suffix)
{
    int n = snprintf(out, capacity, "%s%s", path, suffix);
    return n >= 0 && (size_t)n < capacity ? 0 : -1;
}

static int read_log(int fd, char *buf, size_t count, off_t offset)
{
    ssize_t n;
    do {
        n = pread(fd, buf, count, offset);
    } while (n < 0 && errno == EINTR);
    return n == (ssize_t)count ? 0 : -1;
}

static int find_log_end(int fd, off_t start, off_t *end)
{
    char buf[2048];
    off_t offset = *end;
    while (offset > start) {
        size_t count = offset - start < (off_t)sizeof(buf) ?
            (size_t)(offset - start) : sizeof(buf);
        offset -= (off_t)count;
        if (read_log(fd, buf, count, offset) != 0)
            return -1;
        for (size_t i = count; i > 0; i--) {
            if (buf[i - 1] == '\n') {
                *end = offset + (off_t)i;
                return 0;
            }
        }
    }
    *end = start;
    return 0;
}

static int find_log_start(int fd, off_t *start, off_t end)
{
    char buf[2048];
    /* Include the preceding byte in case the limit lands on a line boundary. */
    off_t offset = *start - 1;
    while (offset < end) {
        size_t count = end - offset < (off_t)sizeof(buf) ?
            (size_t)(end - offset) : sizeof(buf);
        if (read_log(fd, buf, count, offset) != 0)
            return -1;
        const char *newline = memchr(buf, '\n', count);
        if (newline) {
            *start = offset + (newline - buf) + 1;
            return 0;
        }
        offset += (off_t)count;
    }
    *start = end;
    return 0;
}

/* Copy forward so in-place recovery never overwrites the next source chunk. */
static int copy_log_tail(int source, int dest, off_t start, off_t end, int *moved)
{
    char buf[2048];
    off_t target = LOG_PREFIX_BYTES;
    while (start < end) {
        size_t count = end - start < (off_t)sizeof(buf) ?
            (size_t)(end - start) : sizeof(buf);
        if (read_log(source, buf, count, start) != 0)
            return -1;
        size_t copied = 0;
        while (copied < count) {
            ssize_t n = pwrite(dest, buf + copied, count - copied,
                               target + (off_t)copied);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                return -1;
            *moved = 1;
            copied += (size_t)n;
        }
        start += (off_t)count;
        target += (off_t)count;
    }
    return 0;
}

static int truncate_log(int fd, off_t original, off_t length)
{
    struct stat current;
    if (fstat(fd, &current) != 0 || current.st_size != original)
        return -1;
    return ftruncate(fd, length);
}

#ifndef DENEB_PRINTSVC_SD_LOG
/* The legacy logger recovers complete lines in place. */
static int clip_log(int fd, off_t *size, int *moved)
{
    int oversized = *size > DENEB_DIAG_GENERATION_BYTES;
    off_t start = oversized ? *size - (DENEB_DIAG_GENERATION_BYTES - LOG_PREFIX_BYTES) : 0;
    off_t end = *size;
    if (find_log_end(fd, start, &end) != 0 ||
        (oversized && find_log_start(fd, &start, end) != 0))
        return -1;
    off_t length = oversized ? LOG_PREFIX_BYTES + (end - start) : end;
    if (length == *size)
        return 0;
    if ((oversized && copy_log_tail(fd, fd, start, end, moved) != 0) ||
        truncate_log(fd, *size, length) != 0)
        return -1;
    *size = length;
    return 0;
}

static int normalize_log(int fd, off_t *size)
{
    int moved = 0;
    if (clip_log(fd, size, &moved) == 0)
        return 0;
    struct stat current;
    if (!moved && fstat(fd, &current) == 0 && current.st_size != *size) {
        /* The file changed before any record moved; clip what is there now. */
        *size = current.st_size;
        if (clip_log(fd, size, &moved) == 0)
            return 0;
    }
    if (*size <= DENEB_DIAG_GENERATION_BYTES || ftruncate(fd, LOG_PREFIX_BYTES) != 0)
        return -1;
    *size = LOG_PREFIX_BYTES;
    return 0;
}

#else
/* The writer holds the log directory lock through publication. */
static char stage[sizeof("." DENEB_SD_LOG_NAME ".00.tmp")];

/* Pin both slots through the write, including the absence of a backup.
 * Never authorize a replacement just because it also carries our header. */
static int current_pin = -1, previous_pin = -1;

/* unlinkat cannot condition deletion on an inode. Keep other users out
 * of the directory's writer set. The service and probe share its flock. */
static bool protected_directory(int dir)
{
    struct stat st;
    return !fstat(dir, &st) && S_ISDIR(st.st_mode) && st.st_uid == geteuid() &&
           !(st.st_mode & (S_IWGRP | S_IWOTH));
}

static bool pin_slot(int dir, const char *name, int *pin)
{
    struct stat st;
    if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW))
        return errno == ENOENT;
    if (!S_ISREG(st.st_mode))
        return false;
    int fd = openat(dir, name, O_RDWR | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return false;
    struct stat opened;
    bool ok = !fstat(fd, &opened) && opened.st_dev == st.st_dev &&
              opened.st_ino == st.st_ino && deneb_sd_log_file_valid(dir, fd, &opened, false);
    if (ok)
        *pin = fd;
    else
        close(fd);
    return ok;
}

static bool same_file(int fd, const char *name)
{
    struct stat opened, named;
    return protected_directory(log_dir) && !fstat(fd, &opened) && opened.st_nlink == 1 &&
           !fstatat(log_dir, name, &named, AT_SYMLINK_NOFOLLOW) &&
           opened.st_dev == named.st_dev && opened.st_ino == named.st_ino;
}

/* Stage a clipped tail or the first event of a new generation before
 * moving either live name. Every move, including rollback, refuses an
 * occupied destination. The directory lease and lock cover all steps. */
#define SD_PREVIOUS DENEB_SD_LOG_NAME DENEB_DIAG_PREVIOUS_SUFFIX
#define SD_SCRATCH "." DENEB_SD_LOG_NAME ".%02x."
struct log_move {
    int fd;
    const char *from, *to;
};

static bool install_log(const struct log_move *moves, size_t count)
{
    size_t done = 0;
    while (done < count) {
        const struct log_move *m = &moves[done];
        if (!same_file(m->fd, m->from) ||
            renameat2(log_dir, m->from, log_dir, m->to, RENAME_NOREPLACE))
            goto rollback;
        ++done;
        if (!same_file(m->fd, m->to))
            goto rollback;
    }
    if (fsync(log_dir))
        goto rollback;
    for (size_t i = 0; i < count; ++i)
        if (!same_file(moves[i].fd, moves[i].to))
            goto rollback;
    return true;

rollback:
    while (done) {
        const struct log_move *m = &moves[--done];
        if (!same_file(m->fd, m->to) ||
            renameat2(log_dir, m->to, log_dir, m->from, RENAME_NOREPLACE)) {
            fputs("deneb-printsvc: log recovery incomplete, check deneb-logs\n", stderr);
            break;
        }
    }
    (void)fsync(log_dir);
    return false;
}

static bool valid_slot(int fd, const char *name, off_t size)
{
    struct stat st;
    return !fstat(fd, &st) && st.st_size == size &&
           deneb_sd_log_file_valid(log_dir, fd, &st, false) && same_file(fd, name);
}

/* A non-null event rotates current to previous without copying it.
 * Otherwise replace only the oversized file, keeping complete lines. */
static int replace_generation(int source, const char *name, off_t *size,
                              const deneb_diag_event_t *event)
{
    off_t end = *size, start = 0;
    if (!event) {
        start = end - (DENEB_DIAG_GENERATION_BYTES - LOG_PREFIX_BYTES);
        if (find_log_end(source, start, &end) || find_log_start(source, &start, end))
            return -1;
    } else if (fsync(source) || !valid_slot(source, name, *size) ||
               !event->length || event->length >= sizeof(event->text)) {
        return -1;
    }

    char next[sizeof(SD_SCRATCH "next")], old[sizeof(SD_SCRATCH "old")];
    int fd = -1;
    for (unsigned i = 0; i < 16; ++i) {
        snprintf(old, sizeof(old), SD_SCRATCH "old", i);
        snprintf(next, sizeof(next), SD_SCRATCH "next", i);
        struct stat st;
        if (!fstatat(log_dir, old, &st, AT_SYMLINK_NOFOLLOW))
            continue;
        if (errno != ENOENT)
            return -1;
        fd = openat(log_dir, next, O_RDWR | O_NOFOLLOW | O_CLOEXEC | O_CREAT | O_EXCL, 0600);
        if (fd >= 0 || errno != EEXIST)
            break;
    }
    if (fd < 0)
        return -1;

    size_t written = 0;
    int moved = 0;
    off_t length = LOG_PREFIX_BYTES + (event ? (off_t)event->length : end - start);
    if (append_bytes(fd, DENEB_SD_LOG_HEADER, LOG_PREFIX_BYTES, &written) ||
        (event ? append_bytes(fd, event->text, event->length, &written)
               : copy_log_tail(source, fd, start, end, &moved)) ||
        fsync(fd) || !valid_slot(fd, next, length) || !valid_slot(source, name, *size))
        goto fail;

    int retired = event ? previous_pin : source;
    if (event && retired >= 0) {
        struct stat st;
        if (fstat(retired, &st) || !deneb_sd_log_file_valid(log_dir, retired, &st, false))
            goto fail;
    }
    struct log_move moves[3];
    size_t count = 0;
    if (retired >= 0)
        moves[count++] = (struct log_move){retired, event ? SD_PREVIOUS : name, old};
    if (event)
        moves[count++] = (struct log_move){source, name, SD_PREVIOUS};
    moves[count++] = (struct log_move){fd, next, name};
    if (!install_log(moves, count))
        goto fail;
    if (retired >= 0 && same_file(retired, old) && unlinkat(log_dir, old, 0))
        fputs("deneb-printsvc: retained old diagnostics in deneb-logs\n", stderr);
    *size = length;
    return fd;

fail:
    if (same_file(fd, next))
        (void)unlinkat(log_dir, next, 0);
    close(fd);
    return -1;
}

static int publish_stage(int fd)
{
    if (fsync(fd) || !same_file(fd, stage) ||
        renameat2(log_dir, stage, log_dir, DENEB_SD_LOG_NAME, RENAME_NOREPLACE))
        return -1;
    stage[0] = '\0';
    return fsync(log_dir) ? DENEB_SD_LOG_UNCONFIRMED : 0;
}

/* Recover a complete first record stranded before rename. Empty, partial
 * and unrelated files cannot establish ownership and stay untouched. */
static bool recoverable_stage(int fd)
{
    struct stat st;
    deneb_diag_event_t record;
    const off_t offset = LOG_PREFIX_BYTES;
    if (fstat(fd, &st) || st.st_size <= offset || st.st_size - offset >= (off_t)sizeof(record.text) ||
        !deneb_sd_log_file_valid(log_dir, fd, &st, false))
        return false;
    size_t length = (size_t)(st.st_size - offset);
    return !read_log(fd, record.text, length, offset) && !memchr(record.text, '\0', length) &&
           memchr(record.text, '\n', length) == record.text + length - 1;
}

/* Recovery can publish a record before the directory sync fails. Return
 * that status separately and only hand out a descriptor on success. */
static int stage_log(int flags, int *opened)
{
    static bool warned;
    unsigned i;
    for (i = 0; i < 16; ++i) {
        snprintf(stage, sizeof(stage), "." DENEB_SD_LOG_NAME ".%02x.tmp", i);
        int fd = openat(log_dir, stage, flags | O_CREAT | O_EXCL, 0600);
        if (fd >= 0) {
            warned = false;
            *opened = fd;
            return 0;
        }
        if (errno != EEXIST)
            break;
        struct stat st;
        if (fstatat(log_dir, stage, &st, AT_SYMLINK_NOFOLLOW) || !S_ISREG(st.st_mode))
            continue;
        fd = openat(log_dir, stage, flags);
        if (fd < 0)
            continue;
        if (recoverable_stage(fd)) {
            int rc = publish_stage(fd);
            if (!rc) {
                warned = false;
                *opened = fd;
                return 0;
            }
            close(fd);
            stage[0] = '\0';
            return rc == DENEB_SD_LOG_UNCONFIRMED ? DENEB_SD_LOG_RECOVERY_UNCONFIRMED : rc;
        }
        close(fd);
    }
    if (i == 16 && !warned) {
        fputs("deneb-printsvc: no free log staging slot, check hidden files in deneb-logs\n", stderr);
        warned = true;
    }
    stage[0] = '\0';
    return -1;
}

static void discard_stage(int fd)
{
    if (stage[0] && same_file(fd, stage))
        (void)unlinkat(log_dir, stage, 0);
    stage[0] = '\0';
}

/* Oversized files have already been replaced through a private stage.
 * An ordinary unfinished last line only needs a single truncate. */
static int normalize_log(int fd, off_t *size)
{
    off_t end = *size;
    if (end > DENEB_DIAG_GENERATION_BYTES || find_log_end(fd, 0, &end) ||
        (end < *size && truncate_log(fd, *size, end)))
        return -1;
    *size = end;
    return 0;
}
#endif

static int open_log_file(const char *path, int create, off_t *size, int *opened)
{
    int flags = O_RDWR | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC;
#ifdef DENEB_PRINTSVC_SD_LOG
    /* Only an exclusive create proves an empty file belongs to this write. */
    int *pin = create ? &current_pin : &previous_pin;
    int fd;
    bool created = false;
    if (*pin >= 0) {
        struct stat original;
        if (!same_file(*pin, path) || fstat(*pin, &original))
            return -1;
        if (original.st_size > DENEB_DIAG_GENERATION_BYTES) {
            int clipped = replace_generation(*pin, path, &original.st_size, NULL);
            if (clipped < 0)
                return -1;
            close(*pin);
            *pin = clipped;
        }
        fd = fcntl(*pin, F_DUPFD_CLOEXEC, 0);
    } else if (create) {
        int rc = stage_log(flags, &fd);
        if (rc)
            return rc;
        created = stage[0] != '\0';
    } else {
        return -1;
    }
#else
    int fd = openat(log_dir, path, flags | (create ? O_CREAT : 0), 0664);
#endif
    if (fd < 0)
        return -1;

    struct stat st;
    /* Linux pwrite appends despite its offset when O_APPEND is set. */
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
#ifdef DENEB_PRINTSVC_SD_LOG
        !deneb_sd_log_file_valid(log_dir, fd, &st, created) ||
#endif
        normalize_log(fd, &st.st_size) != 0 ||
        (create && fcntl(fd, F_SETFL, O_APPEND | O_NONBLOCK) != 0)) {
#ifdef DENEB_PRINTSVC_SD_LOG
        if (created)
            discard_stage(fd);
#endif
        close(fd);
        return -1;
    }
    *size = st.st_size;
#ifdef DENEB_PRINTSVC_SD_LOG
    if (created) {
        size_t written = 0;
        if (append_bytes(fd, DENEB_SD_LOG_HEADER, sizeof(DENEB_SD_LOG_HEADER) - 1, &written)) {
            discard_stage(fd);
            close(fd);
            return -1;
        }
        *size = (off_t)written;
    }
#endif
    *opened = fd;
    return 0;
}

static void close_log_file(void)
{
    if (diag_fd >= 0)
        close(diag_fd);
    diag_fd = -1;
}

static int open_log_location(const char *path, long long now)
{
    char previous[PATH_MAX];
    struct stat st;
    if (log_name(previous, sizeof(previous), path, DENEB_DIAG_PREVIOUS_SUFFIX) != 0)
        return -1;
    if (fstatat(log_dir, previous, &st, AT_SYMLINK_NOFOLLOW) == 0 &&
        st.st_size > DENEB_DIAG_GENERATION_BYTES) {
        off_t size;
        int fd;
        if (open_log_file(previous, 0, &size, &fd))
            return -1;
        close(fd);
    }
    int rc = open_log_file(path, 1, &diag_bytes, &diag_fd);
    if (rc)
        return rc;
    diag_path = path;
    next_check_ms = now + DENEB_DIAG_RECHECK_MS;
    return 0;
}

static int refresh_log(long long now)
{
    struct stat current;
    struct stat named;
    if (fstat(diag_fd, &current) != 0)
        return -1;
    if (fstatat(log_dir, diag_path, &named, AT_SYMLINK_NOFOLLOW) == 0 &&
        current.st_dev == named.st_dev && current.st_ino == named.st_ino &&
        current.st_size <= DENEB_DIAG_GENERATION_BYTES) {
        diag_bytes = current.st_size;
        next_check_ms = now + DENEB_DIAG_RECHECK_MS;
        return 0;
    }
#ifdef DENEB_PRINTSVC_SD_LOG
    return -1;
#else
    close_log_file();
    return open_log_location(diag_path, now);
#endif
}

#ifndef DENEB_PRINTSVC_SD_LOG
static int rotate_log(long long now)
{
    char previous[PATH_MAX];
    if (log_name(previous, sizeof(previous), diag_path, DENEB_DIAG_PREVIOUS_SUFFIX) != 0)
        return -1;
    if (renameat(log_dir, diag_path, log_dir, previous) != 0)
        return -1;
    close_log_file();
    return open_log_location(diag_path, now);
}
#endif

static int write_event(const deneb_diag_event_t *event, long long now)
{
    if ((now >= next_check_ms ||
         diag_bytes + (off_t)event->length > DENEB_DIAG_GENERATION_BYTES) &&
        refresh_log(now) != 0)
        return -1;
    if (diag_bytes + (off_t)event->length > DENEB_DIAG_GENERATION_BYTES) {
#ifdef DENEB_PRINTSVC_SD_LOG
        off_t next_bytes = diag_bytes;
        int next = replace_generation(diag_fd, diag_path, &next_bytes, event);
        if (next < 0)
            return -1;
        close_log_file();
        diag_fd = next;
        diag_bytes = next_bytes;
        return 0;
#else
        if (rotate_log(now) || diag_bytes + (off_t)event->length > DENEB_DIAG_GENERATION_BYTES)
            return -1;
#endif
    }
#ifdef DENEB_PRINTSVC_SD_LOG
    /* A pinned descriptor can outlive its name even within one event. */
    if (!same_file(diag_fd, stage[0] ? stage : diag_path))
        return -1;
#endif
    size_t written = 0;
    if (append_bytes(diag_fd, event->text, event->length, &written) != 0) {
        struct stat st;
        if (written && fstat(diag_fd, &st) == 0 &&
            st.st_size <= DENEB_DIAG_GENERATION_BYTES) {
            off_t end = st.st_size;
            if (find_log_end(diag_fd, 0, &end) == 0 && end < st.st_size)
                (void)truncate_log(diag_fd, st.st_size, end);
        }
        return -1;
    }
    diag_bytes += (off_t)event->length;
    return 0;
}

#ifdef DENEB_PRINTSVC_SD_LOG
int deneb_diagnostics_write_sd_record(int dir, const deneb_diag_event_t *event, bool verify_write)
{
    if (!protected_directory(dir))
        return -1;
    long long now = monotonic_ms();
    log_dir = dir;
    int rc = -1;
    if (pin_slot(dir, DENEB_SD_LOG_NAME, &current_pin) &&
        pin_slot(dir, DENEB_SD_LOG_NAME DENEB_DIAG_PREVIOUS_SUFFIX, &previous_pin))
        rc = open_log_location(DENEB_SD_LOG_NAME, now);
    if (!rc) {
        rc = write_event(event, now);
        bool staged = stage[0] != '\0';
        if (staged) {
            rc = (rc || !event->length) ? -1 : publish_stage(diag_fd);
            if (rc < 0)
                discard_stage(diag_fd);
        }
        if (!rc && !verify_write && !same_file(diag_fd, diag_path))
            rc = DENEB_SD_LOG_UNCONFIRMED;
        if (!rc && verify_write) {
            char tail[sizeof(event->text)];
            struct stat written, named;
            if ((!staged && (fsync(diag_fd) || fsync(dir))) || fstat(diag_fd, &written) ||
                !deneb_sd_log_file_valid(dir, diag_fd, &written, false) ||
                written.st_size != diag_bytes ||
                fstatat(dir, DENEB_SD_LOG_NAME, &named, AT_SYMLINK_NOFOLLOW) ||
                written.st_dev != named.st_dev || written.st_ino != named.st_ino ||
                read_log(diag_fd, tail, event->length, diag_bytes - (off_t)event->length) ||
                memcmp(tail, event->text, event->length))
                rc = DENEB_SD_LOG_UNCONFIRMED;
        }
    }
    if (diag_fd >= 0 && close(diag_fd) && !rc)
        rc = DENEB_SD_LOG_UNCONFIRMED;
    diag_fd = -1;
    /* A later pin or open can fail after earlier pins succeeded. */
    if (current_pin >= 0)
        close(current_pin);
    if (previous_pin >= 0)
        close(previous_pin);
    current_pin = previous_pin = -1;
    log_dir = AT_FDCWD;
    return rc;
}
#endif

#ifndef DENEB_STORAGE_SESSION
static deneb_diag_snapshot_t last_snapshot;
static int have_snapshot;
static long long last_status_ms;

static void event_printf(deneb_diag_event_t *event, const char *format, ...)
{
    size_t space = sizeof(event->text) - event->length;
    if (space == 0)
        return;
    va_list args;
    va_start(args, format);
    int n = vsnprintf(event->text + event->length, space, format, args);
    va_end(args);
    if (n < 0 || (size_t)n >= space)
        event->length = sizeof(event->text);
    else
        event->length += (size_t)n;
}

static void event_char(deneb_diag_event_t *event, char c)
{
    if (event->length < sizeof(event->text))
        event->text[event->length++] = c;
}

static void write_timestamp(deneb_diag_event_t *event)
{
    time_t now = time(NULL);
    struct tm tm_now;
    char buf[32];

    if (localtime_r(&now, &tm_now) &&
        strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S%z", &tm_now))
        event_printf(event, "ts=\"%s\" ", buf);
}

static void write_quoted(deneb_diag_event_t *event, const char *key, const char *value)
{
    event_printf(event, "%s=\"", key);
    for (const char *p = value ? value : ""; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\')
            event_char(event, '\\');
        if (c >= 0x20)
            event_char(event, (char)c);
    }
    event_printf(event, "\" ");
}

static int snapshot_changed(const deneb_diag_snapshot_t *next)
{
    if (!have_snapshot)
        return 1;

    return last_snapshot.state != next->state ||
           strcmp(last_snapshot.req, next->req) != 0 ||
           strcmp(last_snapshot.file, next->file) != 0 ||
           strcmp(last_snapshot.firmware, next->firmware) != 0 ||
           strcmp(last_snapshot.machine_type, next->machine_type) != 0 ||
           last_snapshot.pcb_id != next->pcb_id ||
           last_snapshot.pcb_id_valid != next->pcb_id_valid ||
           last_snapshot.flow_resend != next->flow_resend ||
           last_snapshot.flow_reject != next->flow_reject ||
           strcmp(last_snapshot.error_detail, next->error_detail) != 0;
}

#ifdef DENEB_PRINTSVC_SD_LOG
/* Producer only. The writer owns next_check_ms for file rechecks. */
static long long retry_start_ms;

static int log_ready(long long now)
{
    if (deneb_sd_log_running())
        return 1;
    return retry_start_ms && now >= retry_start_ms && !deneb_diagnostics_log_open(NULL);
}

static bool publish_event(const deneb_diag_event_t *event, long long now)
{
    (void)now;
    return event->length < sizeof(event->text) && deneb_sd_log_enqueue(event);
}
#else
static int open_selected_log(const char *path, long long now)
{
    if (open_log_location(path, now) == 0)
        return 0;
    return path == primary_path ? open_log_location(fallback_path, now) : -1;
}

static int log_ready(long long now)
{
    if (diag_fd >= 0)
        return 1;
    if (!diag_path || now < next_check_ms)
        return 0;
    if (open_selected_log(custom_path ? custom_path : primary_path, now) == 0)
        return 1;
    next_check_ms = now + DENEB_DIAG_RECHECK_MS;
    return 0;
}

static void publish_event(const deneb_diag_event_t *event, long long now)
{
    if (event->length >= sizeof(event->text) || write_event(event, now) == 0)
        return;
    int try_fallback = diag_path == primary_path;
    close_log_file();
    if (try_fallback && open_log_location(fallback_path, now) == 0 &&
        write_event(event, now) == 0)
        return;
    close_log_file();
    next_check_ms = now + DENEB_DIAG_RECHECK_MS;
}
#endif /* DENEB_PRINTSVC_SD_LOG */

static void lifecycle_event(const char *name, long long now)
{
    deneb_diag_event_t event;
    event.length = 0;
    write_timestamp(&event);
    event_printf(&event, "event=%s component=deneb-printsvc\n", name);
    publish_event(&event, now);
}

int deneb_diagnostics_log_open(const char *path)
{
#ifdef DENEB_PRINTSVC_SD_LOG
    if (path)
        return -1;
    if (deneb_sd_log_running())
        return 0;
    /* Limit attempts to one per minute even if the receiver exits just
     * after startup. Explicit close disarms automatic retries. */
    retry_start_ms = monotonic_ms() + DENEB_DIAG_RECHECK_MS;
    if (deneb_sd_log_start())
        return -1;
    have_snapshot = 0;
    lifecycle_event("log_open", monotonic_ms());
    return 0;
#else
    if (diag_fd >= 0)
        return 0;
    int is_default = !path || strcmp(path, primary_path) == 0;
    diag_path = NULL;
    free(custom_path);
    custom_path = is_default ? NULL : strdup(path);
    if (!is_default && !custom_path)
        return -1;

    long long now = monotonic_ms();
    diag_path = is_default ? primary_path : custom_path;
    if (open_selected_log(diag_path, now) != 0) {
        next_check_ms = now + DENEB_DIAG_RECHECK_MS;
        return -1;
    }

    lifecycle_event("log_open", now);
    return diag_fd >= 0 ? 0 : -1;
#endif
}

void deneb_diagnostics_log_close(void)
{
#ifdef DENEB_PRINTSVC_SD_LOG
    retry_start_ms = 0;
    if (deneb_sd_log_running())
        lifecycle_event("log_close", monotonic_ms());
    deneb_sd_log_stop();
#else
    if (diag_fd >= 0)
        lifecycle_event("log_close", monotonic_ms());
    close_log_file();
    free(custom_path);
    custom_path = NULL;
    diag_path = NULL;
#endif
    have_snapshot = 0;
    last_status_ms = 0;
    memset(&last_snapshot, 0, sizeof(last_snapshot));
}

void deneb_diagnostics_log_status(const deneb_status_t *status, int force)
{
    deneb_diag_snapshot_t next;
    deneb_print_phase_t phase;
    long long now_ms;
    long long heartbeat_ms;
    int changed;

    if (!status)
        return;
    now_ms = monotonic_ms();
    if (!log_ready(now_ms))
        return;

    memset(&next, 0, sizeof(next));
    next.state = status->state;
    snprintf(next.req, sizeof(next.req), "%s", status->req);
    snprintf(next.file, sizeof(next.file), "%s", status->file);
    snprintf(next.firmware, sizeof(next.firmware), "%s", status->firmware);
    snprintf(next.machine_type, sizeof(next.machine_type), "%s",
             status->machine_type);
    next.pcb_id = status->pcb_id;
    next.pcb_id_valid = status->pcb_id_valid ? 1 : 0;
    next.flow_ack = status->flow_ack;
    next.flow_resend = status->flow_resend;
    next.flow_reject = status->flow_reject;
    next.flow_inflight = status->flow_inflight;
    snprintf(next.flow_last_response, sizeof(next.flow_last_response), "%s",
             status->flow_last_response);
    next.job_queue_depth = status->job_queue_depth;
    next.job_line_number = status->job_line_number;
    next.command_latency_ms = status->command_latency_ms;
    next.planner_starvation_count = status->planner_starvation_count;
    snprintf(next.error_detail, sizeof(next.error_detail), "%s",
             status->error.detail);

    phase = deneb_print_control_phase_from_state(status->state);
    heartbeat_ms = phase == DENEB_PRINT_PHASE_IDLE ?
        DENEB_DIAG_HEARTBEAT_IDLE_MS : DENEB_DIAG_HEARTBEAT_ACTIVE_MS;
    changed = snapshot_changed(&next);
    if (!force && !changed &&
        last_status_ms > 0 && now_ms - last_status_ms < heartbeat_ms)
        return;

    deneb_diag_event_t event;
    event.length = 0;
    write_timestamp(&event);
    event_printf(&event, "event=status component=deneb-printsvc ");
    write_quoted(&event, "stock.req", status->req[0] ? status->req :
                 deneb_status_state_name(status->state));
    write_quoted(&event, "stock.file", status->file);
    write_quoted(&event, "stock.firmware", status->firmware);
    write_quoted(&event, "stock.machineType", status->machine_type);
    event_printf(&event,
            "stock.pcbId=%d stock.pcbIdValid=%d "
            "stock.headTcur=%.1f stock.headTset=%.1f "
            "stock.bedTcur=%.1f stock.bedTset=%.1f "
            "stock.x=%.3f stock.y=%.3f stock.z=%.3f stock.fault=%d "
            "native.phase=%s native.active=%d native.stopAllowed=%d "
            "serial.flowInflight=%u serial.ack=%u serial.resend=%u serial.reject=%u "
            "native.queueDepth=%u native.jobLine=%u native.commandLatencyMs=%u "
            "native.plannerStarvation=%u native.positionReports=%u "
            "native.finishDrainTicks=%u native.finishStableReports=%u ",
            status->pcb_id, status->pcb_id_valid ? 1 : 0,
            status->head_t_cur, status->head_t_set,
            status->bed_t_cur, status->bed_t_set,
            status->x, status->y, status->z, status->fault ? 1 : 0,
            deneb_print_control_phase_name(phase),
            deneb_status_has_active_print(status) ? 1 : 0,
            deneb_print_control_phase_stop_allowed(phase) ? 1 : 0,
            status->flow_inflight, status->flow_ack,
            status->flow_resend, status->flow_reject,
            status->job_queue_depth, status->job_line_number,
            status->command_latency_ms, status->planner_starvation_count,
            status->position_report_count, status->finish_drain_ticks,
            status->finish_stable_reports);
    write_quoted(&event, "serial.lastFlowResponse",
                 status->flow_last_response);
    write_quoted(&event, "native.errorKey", status->error.key ?
                 status->error.key : DENEB_PRINT_NONE_VALUE);
    write_quoted(&event, "native.errorDetail", status->error.detail);
    event_char(&event, '\n');
#ifdef DENEB_PRINTSVC_SD_LOG
    if (!publish_event(&event, now_ms))
        return;
#else
    publish_event(&event, now_ms);
#endif

    last_snapshot = next;
    have_snapshot = 1;
    last_status_ms = now_ms;
}

void deneb_diagnostics_log_command(const deneb_command_t *cmd, int rc,
                                   unsigned int latency_ms)
{
    if (!cmd)
        return;
    long long now = monotonic_ms();
    if (!log_ready(now))
        return;

    deneb_diag_event_t event;
    event.length = 0;
    write_timestamp(&event);
    event_printf(&event, "event=command component=deneb-printsvc ");
    write_quoted(&event, "command.verb", deneb_command_type_name(cmd->type));
    write_quoted(&event, "command.file", cmd->file);
    write_quoted(&event, "command.macro", cmd->macro);
    event_printf(&event, "command.gcodeCount=%u result=%s rc=%d latencyMs=%u\n",
            (unsigned int)cmd->gcode_count, rc == 0 ? "ok" : "error", rc,
            latency_ms);
    publish_event(&event, now);
}
#endif /* !DENEB_STORAGE_SESSION */
