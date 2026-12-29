/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_FIXTURE_FD_H
#define DENEB_TEST_FIXTURE_FD_H

#include "fixture_host.h"
#include <dirent.h>

FIXTURE_READING(inline FILE *fixture_stream(const char *path, const char *mode),
    FIXTURE_RESULT(FILE *file, fopen(path, mode), file), file)

/* Blocking controller streams can split a frame. Retry only interrupted
 * calls. EOF or a write that makes no progress is a failed exchange. */
static inline void transfer_exact(int fd, unsigned char *dst, const unsigned char *src, size_t len)
{
    for (size_t pos = 0; pos < len;) {
        ssize_t n = dst ? read(fd, dst + pos, len - pos) : write(fd, src + pos, len - pos);
        if (n < 0 && errno == EINTR)
            continue;
        FAIL_FIXTURE_IF(n <= 0, "%s on fd %d stopped after %zu/%zu bytes: %s\n",
                        dst ? "read" : "write", fd, pos, len, n ? strerror(errno) : "no progress");
        pos += (size_t)n;
    }
}

FIXTURE_ACTION(inline void read_exact(int fd, void *data, size_t len), data || !len,
    transfer_exact(fd, data, NULL, len))
FIXTURE_ACTION(inline void write_exact(int fd, const void *data, size_t len), data || !len,
    transfer_exact(fd, NULL, data, len))

/* Check arguments before touching the host, then act on a single result.
 * An observer may alter the returned data, but cannot overwrite the count
 * or pointer. A simulated error can still explicitly return early. */
#define OBSERVE_IO(type, name, parameters, arguments, sample, before, ...) \
    WRAP_HOST_CALL(type, name, FIXTURE_UNPACK parameters) { \
        before; \
        type const sample = __real_##name arguments; \
        __VA_ARGS__; \
        return sample; \
    }

/* A one-shot fault consumes no entries, even when another read follows. */
#define FAIL_DIRECTORY_READ_ONCE(armed) \
    PAIR_WHEN(armed, (armed) = false, errno = EIO; return NULL)

/* A refused request must not open the directory. Some callers simulate
 * an absent volume on open failure, others require a real test directory. */
#define STUB_VOLUME_LEASE(name, prepare, operation, finish) \
    GUARDED_STUB(int, name, (deneb_sd_lease_t *lease), assert(lease); prepare, \
                 CHECK_SAMPLE(lease->volume, operation, #name), finish)

/* Take the space sample between the scripted checks and the competing
 * write. Keep all unreported filesystem fields zero. */
#define WRAP_VOLUME_SPACE(unit, available, before, after) \
    WRAP_HOST_CALL(int, fstatvfs, int fd, struct statvfs *fs) { \
        before; \
        *fs = (struct statvfs){.f_frsize = (unit), .f_bavail = (available)}; \
        after; \
        return 0; \
    }

/* The loop body may leave errno set. Only a clean end of directory
 * finishes a scan. The name is borrowed until the next read or close. */
FIXTURE_MEASUREMENT(inline const char *next_fixture_name(DIR *dir),
    errno = 0;
    struct dirent *entry = readdir(dir),
    FAIL_FIXTURE_IF(!entry && errno, "reading directory fd %d: %s\n", dirfd(dir), strerror(errno)),
    entry ? entry->d_name : NULL)

/* The scan itself holds a descriptor. Only the absolute resource report
 * subtracts it. Leak checks compare samples taken in the same way. */
FIXTURE_MEASUREMENT(inline unsigned count_fd_entries(bool include_dot_entries),
    FIXTURE_RESULT(DIR *dir, opendir("/proc/self/fd"), dir),
    unsigned count = 0;
    for (const char *name; (name = next_fixture_name(dir));)
        ADVANCE_WHEN(include_dot_entries || name[0] != '.', count, 1),
    FIXTURE_REPLY(!closedir(dir), count))

FIXTURE_ACTION(inline void put_at(int dir, const char *name, const char *text),
    (dir == AT_FDCWD || dir >= 0) && name && text,
    fixture_write_fd(openat(dir, name, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600), text, strlen(text)))

/* Compare descriptor counts before and after releasing a volume or job. */
FIXTURE_PROBE(inline unsigned open_fds(void), count_fd_entries(true))

/* A job may finish before its last service poll. Check for a lost
 * storage lease, open stream or controller endpoint before the next
 * fixture can reuse it. Keep the probe from changing a caller's errno. */
FIXTURE_MEASUREMENT(inline unsigned fixture_fd_count(void),
    int previous = errno,
    unsigned count = open_fds(),
    (errno = previous, count))

/* Only split the list of function names on failure. */
static inline void fail_case_fds(const char *label, const char *tests, size_t index, unsigned expected, unsigned after)
{
    for (size_t i = 0; i < index; ++i) {
        const char *next = strchr(tests, ',');
        if (!next) break;
        tests = next + 1;
    }
    tests += strspn(tests, " ");
    fprintf(stderr, "%s%.*s left %u descriptors, expected %u\n", label,
            (int)strcspn(tests, ","), tests, after, expected);
    abort();
}

typedef void (*fixture_case_t)(void);
#define CHECK_FD_CASES(...) CHECK_FD_CASES_WITH(run_fixture_case, __VA_ARGS__)
static inline void run_fixture_case(fixture_case_t run) { run(); }

#define CHECK_FD_CASES_WITH(invoke, ...) CHECK_FD_RUNS(invoke, fixture_case_t, "", __VA_ARGS__)
#define CHECK_FD_INPUTS(run, type, ...) CHECK_FD_RUNS(run, type, #run " with ", __VA_ARGS__)

#define CHECK_FD_RUNS(invoke, type, label, ...) do { \
    const unsigned initial_ = fixture_fd_count(); \
    FOR_FIXTURE_ROWS(i_, cases_, (static const type), __VA_ARGS__) { \
        invoke(cases_[i_]); \
        const unsigned after_ = fixture_fd_count(); \
        if (after_ != initial_) \
            fail_case_fds(label, #__VA_ARGS__, i_, initial_, after_); \
    } \
} while (0)

#endif
