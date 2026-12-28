/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_FIXTURE_HOST_H
#define DENEB_TEST_FIXTURE_HOST_H

/* POSIX host fixtures use assert for setup as well as observations. */
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* Check a fixture's precondition before yielding the value. Include the
 * proposed result in a failure and never evaluate it on the failure path. */
#define CHECKED_VALUE(condition, result) \
    (assert((condition) && "before returning " #result), (result))

/* Linker --wrap calls must agree with the real function, including
 * variadic and callback parameters. Give both symbols one signature. */
#define WRAP_HOST_CALL(result, name, ...) \
    result __real_##name(__VA_ARGS__); \
    result __wrap_##name(__VA_ARGS__)

/* Include the selected branch in failures without evaluating it again. */
#define EXPECT_WHEN(condition, check) do { \
    if (condition) \
        assert((check) && "when " #condition); \
} while (0)

/* Check every element in [first, end), reporting the exact failing index.
 * Keep the counter type and re-evaluate the upper bound on every pass. */
#define EXPECT_RANGE(type, index, first, end, check) do { \
    for (type index = (first); index < (end); ++index) { \
        if (!(check)) { \
            fprintf(stderr, "%s:%d: %s: %s=%lld, expected %s\n", \
                    __FILE__, __LINE__, __func__, #index, (long long)index, #check); \
            abort(); \
        } \
    } \
} while (0)

#define EXPECT_TABLE(index, table, check) \
    EXPECT_RANGE(size_t, index, 0, sizeof(table) / sizeof((table)[0]), check)

/* Drive simulated time or service polls. Test the step limit first so that
 * the last step cannot trigger an extra read of a device or widget. */
#define STEP_WHILE(limit, pending, action) do { \
    for (int fixture_step = 0; fixture_step < (limit) && (pending); ++fixture_step) \
        action; \
} while (0)
#define RUN_STEPS(count, action) STEP_WHILE(count, true, action)

/* Let the peer release the gate. A checked wait tests the intermediate
 * state or deadline before each sleep, including the first. */
#define SLEEP_WHILE(pending, usec) do { \
    while (pending) \
        usleep(usec); \
} while (0)
#define CHECK_DURING_WAIT(pending, usec, check) do { \
    while (pending) { \
        assert((check) && "while " #pending); \
        usleep(usec); \
    } \
} while (0)

/* One local case table and its loop. The table supplies its own bound.
 * Parenthesize the element type to allow commas in anonymous records.
 * Keep qualifiers and storage duration at the call site. */
#define FIXTURE_ROW_TYPE(...) __VA_ARGS__
#ifdef DENEB_TEST_TRACE_INPUTS
static inline bool trace_fixture_row(const char *file, int line, const char *table, size_t index)
{
    int saved = errno;
    fprintf(stderr, "%s:%d: %s[%zu]\n", file, line, table, index);
    errno = saved;
    return true;
}
#define FIXTURE_ROW(table, index) trace_fixture_row(__FILE__, __LINE__, #table, index)
#else
#define FIXTURE_ROW(table, index) true
#endif

#define FOR_FIXTURE_ROWS(index, table, type, ...) \
    FIXTURE_ROW_TYPE type table[] = {__VA_ARGS__}; \
    for (size_t index = 0; index < sizeof(table) / sizeof(*table) && FIXTURE_ROW(table, index); ++index)

/* Drive an indexed stimulus rather than checking an expression as in
 * EXPECT_RANGE. Report the index before entering a callback or wait.
 * Use the caller's counter type. Bounds can change during the test. */
#define RUN_RANGE(type, index, first, end, step) do { \
    for (type index = (first); index < (end) && FIXTURE_ROW(step, index); ++index) \
        step; \
} while (0)
#define RUN_TABLE(index, table, step) \
    RUN_RANGE(size_t, index, 0, sizeof(table) / sizeof(*(table)), step)

/* Unbounded simulations have their own deadline or peer. Trace the wait
 * once, without adding a limit or taking an extra sample of the condition. */
#define DRIVE_WHILE(pending, step) do { \
    TRACE_INPUT("while " #pending " run " #step); \
    while (pending) \
        step; \
} while (0)

/* Walk a table of strings once, including any NULL test inputs. */
#define FOR_EACH_TEXT(value, ...) \
    for (const char *const fixture_inputs[] = {__VA_ARGS__}, *const *fixture_cursor = fixture_inputs, *value; \
         fixture_cursor != fixture_inputs + sizeof(fixture_inputs) / sizeof(*fixture_inputs) && \
             ((value = *fixture_cursor), true); \
         ++fixture_cursor)

/* Host callbacks keep the full interface even when the stub needs only part. */
#define STUB_UNUSED __attribute__((unused))

/* A callback can fail inside the simulated event, before the caller checks
 * its effect. Build with -DDENEB_TEST_TRACE_INPUTS to see which input led
 * there. Log expressions only. Never sample the device or the clock twice. */
#ifdef DENEB_TEST_TRACE_INPUTS
#define TRACE_INPUT(message) do { \
    int saved_input_errno = errno; \
    fprintf(stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, __func__, (message)); \
    errno = saved_input_errno; \
} while (0)
#else
#define TRACE_INPUT(message) ((void)0)
#endif

#define INPUT_STEP(field, value, event) do { \
    TRACE_INPUT(#field " = " #value " before " #event); \
    (field) = (value); \
    event; \
} while (0)

/* One report can change both halves of a reading (for example the
 * reported temperature and its setpoint). Trace them as one sample,
 * update in wire order and keep every other field from the last sample.
 * Use the address once, including when selecting a particular record. */
#define REPORT_PAIR(record, first, second) do { \
    __typeof__(&(record)) fixture_record = &(record); \
    TRACE_INPUT(#record ": " #first ", " #second); \
    fixture_record->first; \
    fixture_record->second; \
} while (0)

/* Read a corresponding pair from one report. Check the first member
 * before reading the second, and name the source in both diagnostics. */
#define EXPECT_REPORT_PAIR(record, first, second) do { \
    __typeof__(&(record)) fixture_record = &(record); \
    CHECK_FIXTURE(fixture_record->first, #record, #first); \
    CHECK_FIXTURE(fixture_record->second, #record, #second); \
} while (0)

/* A probe can itself wait, consume a reply or verify several fields. Show
 * whether we entered the probe or stalled in the initiating operation. */
#define OBSERVE_AFTER(operation, probe) do { \
    TRACE_INPUT("start " #operation); \
    operation; \
    TRACE_INPUT("checking " #probe); \
    probe; \
} while (0)

/* Retain the real function signature, even for a fixed reply. Trace the
 * callback before evaluating the reply (it can call another fixture). */
#define FIXTURE_REPLY(signature, result) \
    signature { \
        TRACE_INPUT("reply with " #result); \
        return (result); \
    }
#define FIXTURE_ACTION(signature, effect) \
    signature { \
        TRACE_INPUT("perform " #effect); \
        effect; \
    }

/* Record which optional event or failure actually fired. Never re-run a
 * trigger: some remove a marker, consume input or advance a fault counter. */
#define INJECT_WHEN(trigger, event) do { \
    if (trigger) { \
        TRACE_INPUT("when " #trigger " run " #event); \
        event; \
    } \
} while (0)
#define RETURN_WHEN(trigger, reply) INJECT_WHEN(trigger, return (reply))

/* Keep the operation in the failure report. The same output buffer or
 * simulated device often survives many steps of one scenario. */
#define EXPECT_AFTER(action, effect) do { \
    action; \
    const bool fixture_effect = !!(effect); \
    if (!fixture_effect) \
        fprintf(stderr, "%s:%d: %s: after %s, expected %s\n", \
                __FILE__, __LINE__, __func__, #action, #effect); \
    assert(fixture_effect); \
} while (0)

/* A positive byte count and a negative refusal have different contracts
 * from an exact return code. Check the return before touching any output. */
#define EXPECT_RESULT(call, expected, effect) EXPECT_RETURN((call), ==, (expected), (effect))
#define EXPECT_NEGATIVE(call, effect) EXPECT_RETURN((call), <, 0, (effect))
#define EXPECT_POSITIVE(call, effect) EXPECT_RETURN((call), >, 0, (effect))
#define EXPECT_NONZERO(call, effect) EXPECT_RETURN((call), !=, 0, (effect))

#define EXPECT_RETURN(call, op, expected, effect) do { \
    const long long fixture_result = (call); \
    const long long fixture_expected = (expected); \
    if (!(fixture_result op fixture_expected)) \
        fprintf(stderr, "%s:%d: %s: %s returned %lld, expected %s\n", \
                __FILE__, __LINE__, __func__, #call, fixture_result, #op " " #expected); \
    assert(fixture_result op fixture_expected); \
    const bool fixture_effect = !!(effect); \
    if (!fixture_effect) \
        fprintf(stderr, "%s:%d: %s: %s returned %lld, expected %s\n", \
                __FILE__, __LINE__, __func__, #call, fixture_result, #effect); \
    assert(fixture_effect); \
} while (0)

/* Report the observed flag when a related field disagrees. */
#define EXPECT_FLAG(flag, expected, effect) EXPECT_RESULT(!!(flag), (expected), (effect))

/* Do not print through a mismatched buffer or revisit it after the next check. */
#define EXPECT_STRING(field, expected, effect) do { \
    const char *fixture_text_value = (field); \
    const char *fixture_text_expected = (expected); \
    const bool fixture_matches = !strcmp(fixture_text_value, fixture_text_expected); \
    if (!fixture_matches) \
        fprintf(stderr, "%s:%d: %s: %s did not match %s\n", \
                __FILE__, __LINE__, __func__, #field, #expected); \
    assert(fixture_matches); \
    const bool fixture_effect = !!(effect); \
    if (!fixture_effect) \
        fprintf(stderr, "%s:%d: %s: with %s matching %s, expected %s\n", \
                __FILE__, __LINE__, __func__, #field, #expected, #effect); \
    assert(fixture_effect); \
} while (0)

/* Stringize the original predicate at the call site, before expansion of
 * constants such as SEEK_SET and protocol error codes. */
#define CHECK_FIXTURE(condition, source, expected) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s:%d: %s: %s, expected %s\n", \
                __FILE__, __LINE__, __func__, source, expected); \
        abort(); \
    } \
} while (0)

/* Keep a checked result in the calling block for later steps. The same
 * predicate can guard many different calls, so identify its producer on
 * failure. A check may consume the handle. Never inspect it afterwards. */
#define FIXTURE_RESULT(binding, operation, check) \
    binding = (operation); \
    CHECK_FIXTURE((check), #binding " from " #operation, #check)

/* Unchecked initializers (e.g. array snapshots and widget bounds) can
 * themselves enter callbacks. Trace the producer with its destination. */
#define PREPARE_FIXTURE(destination, producer) \
    destination; \
    TRACE_INPUT("prepare " #destination " with " #producer); \
    producer

#define FIXTURE_FILL(type, name, size, byte) \
    PREPARE_FIXTURE(type name[size], memset(name, byte, sizeof(name)))
#define FIXTURE_COPY(type, name, size, from) \
    PREPARE_FIXTURE(type name[size], memcpy(name, from, sizeof(name)))

/* For output parameters include the destination type and array bound in
 * failures. Retain automatic storage and do not prefill unread bytes. */
#define FIXTURE_OUTPUT(destination, check) \
    destination; \
    CHECK_FIXTURE((check), "writing " #destination, #check)

/* Declare local endpoints and sample clocks where the test installs its
 * syscall overrides. Only expose the result after a successful call. */
#define FIXTURE_PIPE(name) \
    int name[2]; \
    assert(pipe(name) == 0)
#define FIXTURE_SOCKET_PAIR(name, type) \
    int name[2]; \
    assert(socketpair(AF_UNIX, (type), 0, name) == 0)
#define FIXTURE_CLOCK(name, clock_id) \
    struct timespec name; \
    assert(clock_gettime((clock_id), &(name)) == 0)

static inline void close_fixture_pair(const int ends[2])
{
    close(ends[0]);
    close(ends[1]);
}

/* A failed lookup must stop the test before a metadata check can read
 * the record. Keep calls here at the use site for tests overriding stat. */
#define EXPECT_PATH_INFO(path, info, check) do { \
    struct stat info; \
    EXPECT_RESULT(stat((path), &(info)), 0, check); \
} while (0)
#define EXPECT_FD_INFO(fd, info, check) do { \
    struct stat info; \
    EXPECT_RESULT(fstat((fd), &(info)), 0, check); \
} while (0)

/* A truncated path, command or expected reply would exercise the wrong case. */
static inline char * __attribute__((format(printf, 3, 4)))
checked_text(char *out, size_t size, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int length = vsnprintf(out, size, format, args);
    va_end(args);
    return CHECKED_VALUE(length >= 0 && (size_t)length < size, out);
}

/* Scratch text lives until the end of the calling block. Use fixture_format
 * for existing arrays, including fields that must be updated in place. */
#define fixture_text(size, ...) checked_text((char[size]){0}, (size), __VA_ARGS__)
#define fixture_format(array, ...) checked_text((array), sizeof(array), __VA_ARGS__)

/* Some callers also need the emitted byte count for the next write. */
static inline int fixture_count(int length, size_t size)
{
    return CHECKED_VALUE(length > 0 && (size_t)length < size, length);
}

#define fixture_length(array, ...) \
    fixture_count(snprintf((array), sizeof(array), __VA_ARGS__), sizeof(array))

/* PATH can exceed the fixed-size buffers used for individual filenames. */
static inline void prepend_tools(const char *dir, const char *path)
{
    assert(path);
    size_t size = strlen(dir) + strlen(path) + 2;
    FIXTURE_RESULT(char *search, malloc(size), search);
    checked_text(search, size, "%s:%s", dir, path);
    assert(!setenv("PATH", search, 1));
    free(search);
}

/* The mutable template belongs to the calling block, including cleanup. */
#define fixture_dir(prefix) checked_dir(mkdtemp((char[]){prefix "-XXXXXX"}))
#define fixture_workdir(prefix) enter_workdir(fixture_dir(prefix))

static inline char *checked_dir(char *dir)
{
    return CHECKED_VALUE(dir, dir);
}

static inline char *enter_workdir(char *dir)
{
    return CHECKED_VALUE(!chdir(dir), dir);
}

static inline pid_t fixture_fork(void)
{
    FIXTURE_RESULT(pid_t pid, fork(), pid >= 0);
    return pid;
}

static inline void expect_child_exit(pid_t pid, int code)
{
    FIXTURE_OUTPUT(int status, waitpid(pid, &status, 0) == pid);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == code);
}

/* System call doubles return -1 and expose the injected error to the caller. */
static inline int fail_syscall(int error)
{
    errno = error;
    return -1;
}

/* Keep the flags, permissions and choice of open function at the call site. */
#define checked_fd(operation) fixture_descriptor((operation), #operation, __FILE__, __LINE__)

static inline int fixture_descriptor(int fd, const char *operation, const char *file, int line)
{
    if (fd < 0)
        fprintf(stderr, "%s:%d: %s returned %d\n", file, line, operation, fd);
    return CHECKED_VALUE(fd >= 0, fd);
}

/* Keep short writes visible, including on streams with injected errors. */
static inline void fixture_write_fd(int fd, const void *bytes, size_t size)
{
    assert(fd >= 0);
    assert(write(fd, bytes, size) == (ssize_t)size);
    assert(!close(fd));
}

static inline void replace_fixture_fd(int fd, int target)
{
    assert(fd >= 0);
    assert(dup2(fd, target) == target);
    assert(!close(fd));
}

static inline void *fixture_alloc(size_t size)
{
    FIXTURE_RESULT(void *data, malloc(size), data);
    return data;
}

static inline FILE *fixture_scratch(void)
{
    FIXTURE_RESULT(FILE *file, tmpfile(), file);
    return file;
}

/* Acquire the competing writer before asking the service to use the resource. */
static inline int hold_exclusive(int fd)
{
    return CHECKED_VALUE(fd >= 0 && !flock(fd, LOCK_EX | LOCK_NB), fd);
}

static inline FILE *fixture_stream(const char *path, const char *mode)
{
    FIXTURE_RESULT(FILE *file, fopen(path, mode), file);
    return file;
}

#endif
