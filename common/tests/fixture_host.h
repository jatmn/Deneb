/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_FIXTURE_HOST_H
#define DENEB_TEST_FIXTURE_HOST_H

/* POSIX host fixtures use assert for setup as well as observations. */
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <float.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* A call to a fixture probe is not a check on its own. Make the compiler
 * diagnose an observation that is discarded instead of tested or stored.
 * Keep a typed function and evaluate its arguments only once. */
#define FIXTURE_MEASUREMENT(signature, prepare, read_sample, expression) \
    static __attribute__((warn_unused_result)) signature { \
        prepare; \
        read_sample; \
        return (expression); \
    }
#define FIXTURE_READING(signature, read_sample, expression) \
    FIXTURE_MEASUREMENT(signature, (void)0, read_sample, (expression))
#define FIXTURE_PROBE(signature, expression) FIXTURE_READING(signature, (void)0, expression)

/* Require the resources that an action will use before it can change
 * the simulated environment. Identify the missing input at its source. */
#define FIXTURE_SEQUENCE(signature, ready, prepare, ...) \
    static signature { \
        CHECK_FIXTURE((ready), #signature, #ready); \
        prepare; \
        __VA_ARGS__; \
    }
#define FIXTURE_ACTION(signature, ready, action) FIXTURE_SEQUENCE(signature, ready, (void)0, action)

/* Each motion fixture starts its own repeatable stream in [0, 1). */
FIXTURE_MEASUREMENT(inline double fixture_sample(void),
    static unsigned long long seed = 1,
    seed = seed * 6364136223846793005ull + 1442695040888963407ull,
    (double)(seed >> 40) / (1 << 24))

/* Strip the grouping parentheses from a parameter list or table type. */
#define FIXTURE_UNPACK(...) __VA_ARGS__

/* Linker --wrap calls must agree with the real function, including
 * variadic and callback parameters. Give both symbols one signature. */
#define WRAP_HOST_CALL(result, name, ...) \
    CHECK_STUB_TYPE(result, name, (__VA_ARGS__)); \
    result __real_##name(__VA_ARGS__); \
    result __wrap_##name(__VA_ARGS__)

/* A linker wrapper can compile with the wrong argument or return type.
 * Check response-only doubles against the visible dependency declaration,
 * including variadic arguments. Evaluate the reply once per invocation. */
#define CHECK_STUB_TYPE(type, name, parameters) \
    _Static_assert(_Generic(&(name), type (*) parameters: 1, default: 0), #name " stub signature mismatch")
#define STUB_RESPONSE(type, name, parameters, reply) \
    CHECK_STUB_TYPE(type, name, parameters); \
    type name parameters { return (reply); }
#define WRAP_RESPONSE(type, name, parameters, reply) \
    WRAP_HOST_CALL(type, name, FIXTURE_UNPACK parameters) { return (reply); }

/* Apply the fixture's guard before delegating to the wrapped host call.
 * Keep both symbols tied to the same name. A simulated failure may return
 * from the guard without reaching the real dependency. */
#define INTERCEPT_CALL(type, name, parameters, arguments, guard) \
    WRAP_HOST_CALL(type, name, FIXTURE_UNPACK parameters) { \
        guard; \
        return __real_##name arguments; \
    }

/* Record callbacks only after their argument and state checks have passed. */
#define GUARDED_STUB(type, name, parameters, guard, record, finish) \
    CHECK_STUB_TYPE(type, name, parameters); \
    type name parameters { \
        guard; \
        record; \
        finish; \
    }
#define STUB_CALLBACK(name, parameters, check, record) \
    GUARDED_STUB(void, name, parameters, CHECK_FIXTURE((check), #name, #check), record, return)

/* As with STUB_CALLBACK, reject an unexpected call before recording
 * anything. The reply can depend on the updated fixture state. */
#define CHECKED_RESPONSE(type, name, parameters, check, record, reply) \
    GUARDED_STUB(type, name, parameters, CHECK_FIXTURE((check), #name, #check), record, return (reply))

/* The amount and destination can have different signedness. */
#define ADVANCE_THEN(field, amount, event) do { \
    __typeof__(&(field)) const target_ = &(field); \
    FAIL_FIXTURE_IF(__builtin_add_overflow(*target_, (amount), target_), \
                    "%s overflow advancing by %s before %s\n", #field, #amount, #event); \
    event; \
} while (0)

/* A conditional fixture step evaluates its guard once, before either action. */
#define STEP_WHEN(condition, ...) do { \
    if (condition) { \
        __VA_ARGS__; \
    } \
} while (0)
#define PAIR_WHEN(condition, first, ...) STEP_WHEN(condition, first; __VA_ARGS__)

/* Keep the overflow check on conditional packet counts and clock steps.
 * Only evaluate the destination and delta on the matching event. */
#define ADVANCE_WHEN(condition, field, amount) \
    STEP_WHEN(condition, ADVANCE_THEN(field, amount, (void)0))

/* Keep the event count exact even when the stored counter is narrow.
 * For single-writer fixtures only. Leave rollover scenarios explicit. */
#define COUNT_EVENT(counter, action) ADVANCE_THEN(counter, 1, action)

/* A scripted result may itself depend on the new count or output field. */
#define COUNTED_RESPONSE(type, name, parameters, counter, reply) \
    CHECK_STUB_TYPE(type, name, parameters); \
    type name parameters { COUNT_EVENT(counter, return (reply)); }
#define OUTPUT_RESPONSE(type, name, parameters, field, value, reply) \
    STUB_RESPONSE(type, name, parameters, ((field) = (value), (reply)))

/* Model resource exhaustion without creating a worker. POSIX thread
 * creation reports the error directly, without going through errno. */
#define FAIL_WORKER_START_WHEN(condition) \
    WRAP_RESPONSE(int, pthread_create, (pthread_t *thread, const pthread_attr_t *attr, \
                                       void *(*start)(void *), void *arg), \
                  (condition) ? EAGAIN : __real_pthread_create(thread, attr, start, arg))

/* A simulated clock read returns zero, with the subsecond part in ns. */
static inline int reply_clock_ms(struct timespec *out, int64_t ms)
{
    *out = (struct timespec){.tv_sec = ms / 1000, .tv_nsec = ms % 1000 * 1000000};
    return 0;
}

/* Zero leaves the selected clock running. Sample a changing clock only
 * once so the decision and the reported time use the same value. */
#define FIXTURE_CLOCK_OVERRIDE(id, seconds) \
    WRAP_HOST_CALL(int, clock_gettime, clockid_t clock, struct timespec *now) \
    { \
        const time_t stamp_ = clock == (id) ? (seconds) : 0; \
        if (!stamp_) \
            return __real_clock_gettime(clock, now); \
        *now = (struct timespec){.tv_sec = stamp_}; \
        return 0; \
    }

/* Only evaluate diagnostic arguments on failure. Include the caller even
 * when the same malformed input could be accepted in several scenarios. */
#define FAIL_FIXTURE_IF(fault, format, ...) \
    PAIR_WHEN(fault, \
        fprintf(stderr, "%s:%d: %s: " format, __FILE__, __LINE__, __func__, __VA_ARGS__), \
        abort())

/* Catalog and preview checks collect errors so that a single bad file
 * reports each independent mismatch. Keep formatting lazy on success. */
#define COUNT_FAULT_IF(count, failed, ...) \
    PAIR_WHEN(failed, fprintf(stderr, __VA_ARGS__), ++(count))

/* Include the selected branch in failures without evaluating it again. */
#define EXPECT_WHEN(condition, check) \
    STEP_WHEN(condition, assert((check) && "when " #condition))

/* Include the actual branch in failures. Only evaluate the selected
 * check, which may consume a resource or inspect errno from the probe. */
#define EXPECT_BRANCH(probe, yes, no) do { \
    if (probe) \
        assert((yes) && "when " #probe); \
    else \
        assert((no) && "unless " #probe); \
} while (0)

/* Check every element in [first, end), reporting the exact failing index.
 * Keep the counter type and re-evaluate the upper bound on every pass. */
#define EXPECT_RANGE(type, index, first, end, check) do { \
    for (type index = (first); index < (end); ++index) { \
        FAIL_FIXTURE_IF(!(check), "%s=%lld, expected %s\n", #index, (long long)index, #check); \
    } \
} while (0)

/* A pointer in place of the array would silently run only part of a
 * scenario, or even read past the last input. Check before iterating. */
#define REQUIRE_FIXTURE_ARRAY(table) \
    _Static_assert(!__builtin_types_compatible_p(__typeof__(table), __typeof__(&(table)[0])), \
                   #table " must be a fixture array")
#define EXPECT_TABLE(index, table, check) do { \
    REQUIRE_FIXTURE_ARRAY(table); \
    EXPECT_RANGE(size_t, index, 0, sizeof(table) / sizeof((table)[0]), check); \
} while (0)
/* A reply or a partial exchange may account for only part of the
 * fixture array. Check each index before using it, including on replay
 * when a step can change the count. A signed stop can mean no replies. */
#define RUN_SLICE(type, index, table, first, stop, action) do { \
    REQUIRE_FIXTURE_ARRAY(table); \
    for (type index = (first); index < (stop); ++index) { \
        FAIL_FIXTURE_IF((uintmax_t)index >= sizeof(table) / sizeof((table)[0]), \
                        "%s index %ju outside fixture\n", #table, (uintmax_t)index); \
        action; \
    } \
} while (0)

#define RUN_TABLE(index, table, action) do { \
    REQUIRE_FIXTURE_ARRAY(table); \
    for (size_t index = 0; index < sizeof(table) / sizeof((table)[0]); ++index) \
        action; \
} while (0)

/* Drive simulated time or service polls. Test the step limit first so that
 * the last step cannot trigger an extra read of a device or widget. */
#define STEP_WHILE(limit, pending, action) do { \
    for (int fixture_step = 0; fixture_step < (limit) && (pending); ++fixture_step) \
        action; \
} while (0)
#define RUN_STEPS(count, action) STEP_WHILE(count, true, action)

/* These loops use simulated time for job deadlines. A stalled clock
 * should fail at the first bad turn instead of hanging until CTest stops it. */
#define ADVANCE_WHILE(clock, pending, step) do { \
    while (pending) { \
        const __typeof__(clock) before_ = (clock); \
        step; \
        CHECK_FIXTURE((clock) > before_, #step " while " #pending, #clock " advanced"); \
    } \
} while (0)

/* Unlike STEP_WHILE, a completion deadline must inspect the result of
 * the last allowed step. A pending operation then fails without advancing. */
#define POLL_UNTIL(limit, done, step, timeout) do { \
    for (int fixture_turn = 0; !(done); ++fixture_turn) { \
        if (fixture_turn >= (limit)) { \
            timeout; \
            abort(); \
        } \
        step; \
    } \
} while (0)

/* A failed wait is not a wakeup. Test the predicate under the same lock
 * after each notification. Only use fall-through steps in WITH_FIXTURE_LOCK. */
#define WAIT_WHILE_LOCKED(lock, condition, pending) do { \
    while (pending) \
        assert(!pthread_cond_wait(&(condition), &(lock))); \
} while (0)
#define WITH_FIXTURE_LOCK(lock, action) do { \
    assert(!pthread_mutex_lock(&(lock))); \
    action; \
    assert(!pthread_mutex_unlock(&(lock))); \
} while (0)

/* Let the peer release the gate. A checked wait tests the intermediate
 * state or deadline before each sleep, including the first. */
#define SLEEP_WHILE(pending, usec) CHECK_DURING_WAIT(pending, usec, true)
#define CHECK_DURING_WAIT(pending, usec, check) do { \
    while (pending) { \
        assert((check) && "while " #pending); \
        usleep(usec); \
    } \
} while (0)

/* One local case table and its loop. The table supplies its own bound.
 * Parenthesize the element type to allow commas in anonymous records.
 * Keep qualifiers and storage duration at the call site. */
#define FOR_FIXTURE_ROWS(index, table, type, ...) \
    FIXTURE_UNPACK type table[] = {__VA_ARGS__}; \
    for (size_t index = 0; index < sizeof(table) / sizeof(*table); ++index)

/* Walk a table of strings once, including any NULL test inputs. */
#define FOR_EACH_TEXT(value, ...) \
    for (const char *const fixture_inputs[] = {__VA_ARGS__}, *const *fixture_cursor = fixture_inputs, *value; \
         fixture_cursor != fixture_inputs + sizeof(fixture_inputs) / sizeof(*fixture_inputs) && \
             ((value = *fixture_cursor), true); \
         ++fixture_cursor)

/* Identify even NULL and non-printing cases without logging the input. */
#define EXPECT_EACH_TEXT(item, check, ...) do { \
    FOR_EACH_TEXT(item, __VA_ARGS__) \
        FAIL_FIXTURE_IF(!(check), "%s on %s[%td]\n", #check, #item, fixture_cursor - fixture_inputs); \
} while (0)

/* Host callbacks keep the full interface even when the stub needs only part. */
#define STUB_UNUSED __attribute__((unused))

/* Inject a numeric test input before the action that uses it. Check the
 * assignment result, not a second read of a field a worker can consume.
 * For example a narrow fake clock must not silently wrap a deadline. */
#define CHECK_SAMPLE(field, value, label) do { \
    const __typeof__(value) requested_ = (value); \
    const long double applied_ = ((field) = requested_); \
    FAIL_FIXTURE_IF(applied_ != (long double)requested_, \
                    "%s received %.*Lg instead of %.*Lg in %s\n", #field, LDBL_DECIMAL_DIG, applied_, \
                    LDBL_DECIMAL_DIG, (long double)requested_, label); \
} while (0)

/* A conditional simulated input has to fit its destination just as an
 * unconditional one does. Read the sample only on the selected path. */
#define SAMPLE_WHEN(condition, field, value) \
    STEP_WHEN(condition, CHECK_SAMPLE(field, value, "case " #condition))

/* One-shot injections clear the trigger before invoking the callback.
 * Keep the original branch name in diagnostics even after that change. */
#define DRIVE_WHEN(condition, field, value, event) \
    PAIR_WHEN(condition, CHECK_SAMPLE(field, value, "when " #condition ", before " #event), event)

#define DRIVE_VALUE(field, value, event) do { \
    CHECK_SAMPLE(field, value, #event); \
    event; \
} while (0)

/* Check representability before publishing to another thread. The load
 * is only a type query. Keep one sequentially consistent store. */
#define DRIVE_ATOMIC(slot, value, event) do { \
    __typeof__(atomic_load(slot)) input_; \
    CHECK_SAMPLE(input_, value, #slot " before " #event); \
    atomic_store(slot, input_); \
    event; \
} while (0)

/* A pair may also span the driver and the simulated device. Install the
 * first input before evaluating the second, which may depend on it. */
#define SAMPLE_PAIR(a, first, b, second) do { \
    CHECK_SAMPLE(a, first, "input paired with " #b); \
    CHECK_SAMPLE(b, second, "input paired with " #a); \
} while (0)

/* Injections for one action have to fit both sides of the simulation,
 * for example a heater reading paired with the controller's timeout. */
#define DRIVE_PAIR(a, first, b, second, event) do { \
    SAMPLE_PAIR(a, first, b, second); \
    event; \
} while (0)

/* Check both inputs before exercising their combined effect, such as
 * a simulated device failure at a particular synchronization count. */
#define EXPECT_SAMPLES(a, first, b, second, effect) \
    EXPECT_AFTER(SAMPLE_PAIR(a, first, b, second), effect)

/* Preserve a baseline across a simulated event. Use the observation's
 * exact type, even when a counter grows wider than an unsigned int. */
#define SNAPSHOT_BEFORE(saved, reading, event) \
    const __auto_type saved = (reading); \
    event

/* Install two related readings on the same report, in order. Retain the
 * field names and check the representation of each reading separately. */
#define SAMPLE_FIELDS_WHEN(condition, report, a, first, b, second) do { \
    if (condition) { \
        __typeof__(&(report)) const sample_ = &(report); \
        CHECK_SAMPLE(sample_->a, first, #report " when " #condition); \
        CHECK_SAMPLE(sample_->b, second, #report " when " #condition); \
    } \
} while (0)
#define SAMPLE_FIELDS(...) SAMPLE_FIELDS_WHEN(true, __VA_ARGS__)

#define AFTER_DELAY(clock, delta, event) ADVANCE_THEN(clock, delta, event)

/* Deliver one simulated input before the event that consumes it. Pass this
 * step to EXPECT_AFTER, EXPECT_SCREEN or EXPECT_MOTION so that their failure
 * reports identify the injected field and value as well as the event. */
#define INPUT_STEP(field, value, event) do { \
    (field) = (value); \
    event; \
} while (0)

#define EXPECT_INPUT(field, value, event, effect) \
    EXPECT_AFTER(INPUT_STEP(field, value, event), effect)

/* Limit a simulated condition to one event. Supply the reset value explicitly:
 * some events consume the condition. Use a stable field and a step that falls
 * through to the reset. Check the effect while the override is still active. */
#define WITH_OVERRIDE(field, value, reset, event) do { \
    INPUT_STEP(field, value, event); \
    (field) = (reset); \
} while (0)
#define EXPECT_OVERRIDE(field, value, reset, effect) do { \
    EXPECT_AFTER((field) = (value), effect); \
    (field) = (reset); \
} while (0)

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

/* Establish the fixture state before observing a dependent result. Report
 * both the missing prerequisite and the observation it prevented. */
#define EXPECT_GIVEN(prerequisite, effect) do { \
    CHECK_FIXTURE((prerequisite), "before checking " #effect, #prerequisite); \
    CHECK_FIXTURE((effect), "given " #prerequisite, #effect); \
} while (0)

/* A state change has two independent failure points. An unexpected
 * starting state must prevent the event from reaching the fixture. */
#define EXPECT_TRANSITION(before, event, after) do { \
    CHECK_FIXTURE((before), "before " #event, #before); \
    EXPECT_AFTER(event, after); \
} while (0)

/* A positive byte count and a negative refusal have different contracts
 * from an exact return code. Check the return before touching any output. */
#define EXPECT_RESULT(call, expected, effect) EXPECT_RETURN((call), ==, (expected), (effect))
#define EXPECT_NEGATIVE(call, effect) EXPECT_RETURN((call), <, 0, (effect))
#define EXPECT_POSITIVE(call, effect) EXPECT_RETURN((call), >, 0, (effect))
#define EXPECT_NONZERO(call, effect) EXPECT_RETURN((call), !=, 0, (effect))

/* Inspect the effect only after the call succeeds. A failed comparison
 * and a missing effect both need the original call and its actual result. */
#define CHECK_RETURN(call, op, expected) CHECK_RETURN_OF(call, op, expected, #call, NULL)
#define EXPECT_RETURN(call, op, expected, effect) \
    CHECK_RETURN_OF(call, op, expected, #call, ((effect) ? NULL : #effect))
#define CHECK_RETURN_OF(call, op, expected, name, missing_effect) do { \
    const long long fixture_result = (call); \
    const long long fixture_expected = (expected); \
    const char *missing_ = fixture_result op fixture_expected ? (missing_effect) : #op " " #expected; \
    if (missing_) \
        fprintf(stderr, "%s:%d: %s: %s returned %lld, expected %s\n", \
                __FILE__, __LINE__, __func__, name, fixture_result, missing_); \
    assert(!missing_); \
} while (0)

/* Report the observed flag when a related field disagrees. */
#define EXPECT_FLAG(flag, expected, effect) EXPECT_RESULT(!!(flag), (expected), (effect))

/* Check each field independently. Report the exact expectation even for
 * replies with dozens of fields. Use literal fragments or stable buffers. */
#define CHECK_FRAGMENTS(text, present, ...) do { \
    const char *fixture_text_ = (text); \
    FOR_EACH_TEXT(fragment_, __VA_ARGS__) \
        FAIL_FIXTURE_IF(!!strstr(fixture_text_, fragment_) != (present), \
                        "%s %s in %s\n", (present) ? "missing" : "unexpected", fragment_, fixture_text_); \
} while (0)
#define EXPECT_FRAGMENTS(text, ...) CHECK_FRAGMENTS(text, true, __VA_ARGS__)
#define REJECT_FRAGMENTS(text, ...) CHECK_FRAGMENTS(text, false, __VA_ARGS__)

/* Locate the first wrong byte without dumping the reply or reading a
 * buffer again after a subsequent operation might have changed it. */
#define EXPECT_TEXT_EQ(field, expected) do { \
    const char *fixture_actual = (field); \
    const char *fixture_wanted = (expected); \
    size_t offset = 0; \
    while (fixture_actual[offset] && fixture_actual[offset] == fixture_wanted[offset]) \
        ++offset; \
    FAIL_FIXTURE_IF(fixture_actual[offset] != fixture_wanted[offset], \
                    "%s differs from %s at byte %zu\n", #field, #expected, offset); \
} while (0)
#define EXPECT_STRING(field, expected, effect) do { \
    EXPECT_TEXT_EQ(field, expected); \
    FAIL_FIXTURE_IF(!(effect), "with %s matching %s, expected %s\n", #field, #expected, #effect); \
} while (0)

/* Stringize the original predicate at the call site, before expansion of
 * constants such as SEEK_SET and protocol error codes. */
#define CHECK_FIXTURE(condition, source, expected) \
    FAIL_FIXTURE_IF(!(condition), "%s, expected %s\n", source, expected)

/* The next step can replace the UI, release a resource or consume a reply.
 * Report the blocked step only on a failure. Never repeat the probe. */
#define CHECK_THEN(check, step) do { \
    CHECK_FIXTURE((check), "before " #step, #check); \
    step; \
} while (0)

/* Report which conditional step failed, even for repeated setup or
 * cleanup actions. Keep the condition, check and action single-shot. */
#define REQUIRE_BEFORE_IF(condition, check, step) \
    PAIR_WHEN(condition, CHECK_FIXTURE((check), "when " #condition ", before " #step, #check), step)
#define EXPECT_AFTER_IF(condition, action, effect) \
    PAIR_WHEN(condition, action, CHECK_FIXTURE((effect), "when " #condition ", after " #action, #effect))

/* Preserve the return value for failures in setup and command admission. */
#define AFTER_OK(call, step) do { \
    const __typeof__(call) fixture_rc = (call); \
    FAIL_FIXTURE_IF(fixture_rc != 0, "%s returned %lld before %s\n", #call, (long long)fixture_rc, #step); \
    step; \
} while (0)

/* Validate the request before evaluating a fixture's reply. In particular,
 * a failed check must not advance a scripted peer or open a descriptor. */
#define FIXTURE_REPLY(check, reply) \
    (assert((check) && "before returning " #reply), (reply))

/* Keep a checked result in the calling block for later steps. The same
 * predicate can guard many different calls, so identify its producer on
 * failure. A check may consume the handle. Never inspect it afterwards. */
#define FIXTURE_RESULT(binding, operation, check) \
    binding = (operation); \
    CHECK_FIXTURE((check), #binding " from " #operation, #check)

/* For output parameters include the destination type and array bound in
 * failures. Retain automatic storage and do not prefill unread bytes. */
#define FIXTURE_OUTPUT(destination, check) \
    destination; \
    CHECK_FIXTURE((check), "writing " #destination, #check)

/* Keep a fresh fixture and its initializer together. The initializer
 * receives the final address, including for objects with internal pointers. */
#define FIXTURE_INIT(type, name, init) \
    type name; \
    init(&(name))

/* Declare local endpoints and sample clocks where the test installs its
 * syscall overrides. Only expose the result after a successful call. */
#define FIXTURE_PIPE(name) FIXTURE_OUTPUT(int name[2], pipe(name) == 0)
#define FIXTURE_SOCKET_PAIR(name, type) \
    FIXTURE_OUTPUT(int name[2], socketpair(AF_UNIX, (type), 0, name) == 0)
#define FIXTURE_CLOCK(name, clock_id) \
    FIXTURE_OUTPUT(struct timespec name, clock_gettime((clock_id), &(name)) == 0)

/* Only use for known open descriptors. Some negative tests deliberately
 * close unused slots, which can already be empty. */
#define CLOSE_FIXTURE_FDS(...) do { \
    FOR_FIXTURE_ROWS(i_, fds_, (const int), __VA_ARGS__) \
        FAIL_FIXTURE_IF(close(fds_[i_]) != 0, "closing fd %d: %s\n", fds_[i_], strerror(errno)); \
} while (0)

FIXTURE_ACTION(inline void close_fixture_pair(const int ends[2]), ends && ends[0] != ends[1],
    CLOSE_FIXTURE_FDS(ends[0], ends[1]))

/* A permissions or I/O failure is not evidence of removal. */
FIXTURE_PROBE(inline bool fixture_found(int rc), FIXTURE_REPLY(rc == 0 || (rc < 0 && errno == ENOENT), rc == 0))

FIXTURE_PROBE(inline bool fixture_missing(const char *path), !fixture_found(access(path, F_OK)))

FIXTURE_READING(inline bool fixture_entry(int dir, const char *name),
    struct stat st, fixture_found(fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW)))

FIXTURE_ACTION(inline void expect_presence(const char *path, bool present), path,
    assert(fixture_found(access(path, F_OK)) == present && (present || !fixture_entry(AT_FDCWD, path))))

/* Compare the host device as well as the inode, before applying a
 * simulated mount number. A missing or inaccessible path is no match. */
FIXTURE_READING(inline bool fixture_at(const struct stat *opened, const char *path),
    struct stat named,
    !stat(path, &named) && named.st_dev == opened->st_dev && named.st_ino == opened->st_ino)

/* A failed lookup must stop the test before a metadata check can read
 * the record. Keep calls here at the use site for tests overriding stat. */
#define EXPECT_METADATA(lookup, source, info, check) do { \
    struct stat info; \
    EXPECT_RESULT(lookup((source), &(info)), 0, check); \
} while (0)
#define EXPECT_PATH_INFO(path, info, check) EXPECT_METADATA(stat, path, info, check)
#define EXPECT_FD_INFO(fd, info, check) EXPECT_METADATA(fstat, fd, info, check)

/* A truncated path, command or expected reply would exercise the wrong case. */
static inline char * __attribute__((format(printf, 3, 4)))
checked_text(char *out, size_t size, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    int length = vsnprintf(out, size, format, args);
    va_end(args);
    return FIXTURE_REPLY(length >= 0 && (size_t)length < size, out);
}

/* Fill complete byte fixtures. Wider elements must not silently truncate. */
#define FIXTURE_BYTES(type, bytes, size, value) \
    type bytes[size]; \
    _Static_assert(sizeof((bytes)[0]) == 1, "not a byte array"); \
    memset(bytes, value, sizeof(bytes))

/* Reserve a final byte for a terminator or delimiter before writing it. */
#define FIXTURE_RECORD(write_op, array, source, count, last) do { \
    REQUIRE_FIXTURE_ARRAY(array); \
    _Static_assert(sizeof((array)[0]) == 1, "byte record required"); \
    const size_t used_ = (count); \
    FAIL_FIXTURE_IF(used_ >= sizeof(array), "no room after %zu bytes in %s\n", used_, #array); \
    __typeof__(&(array)[0]) const record_ = (array); \
    write_op(record_, (source), used_); \
    record_[used_] = (last); \
} while (0)
#define COPY_RECORD(array, data, size, last) FIXTURE_RECORD(memcpy, array, data, size, last)
#define FILL_RECORD(array, byte, size, last) FIXTURE_RECORD(memset, array, byte, size, last)

/* Pass an entire text destination to a host call. Selecting an array
 * type here prevents sizeof(pointer) from silently shortening a record.
 * Tests of a smaller limit still pass the explicit size. */
#define TEXT_BUFFER(array) (array), _Generic(&(array), char (*)[]: sizeof(array))

/* Check for a terminator before comparing text from a call.
 * Keep the return code separate from the expected contents. */
#define EXPECT_TEXT_RESULT(out, result, expected, call) do { \
    EXPECT_RESULT(call, result, memchr(out, '\0', sizeof(out))); \
    EXPECT_TEXT_EQ(out, expected); \
} while (0)
#define EXPECT_TEXT_FROM(out, result, expected, reader, ...) \
    EXPECT_TEXT_RESULT(out, result, expected, reader(__VA_ARGS__, TEXT_BUFFER(out)))
#define EXPECT_TEXT_AFTER(out, expected, writer, ...) do { \
    EXPECT_AFTER(writer(__VA_ARGS__, TEXT_BUFFER(out)), memchr(out, '\0', sizeof(out))); \
    EXPECT_TEXT_EQ(out, expected); \
} while (0)

/* Scratch text lives until the end of the calling block. Use fixture_format
 * for existing arrays, including fields that must be updated in place. */
#define fixture_text(size, ...) checked_text((char[size]){0}, (size), __VA_ARGS__)
#define fixture_format(array, ...) checked_text(TEXT_BUFFER(array), __VA_ARGS__)

/* Input strings must fit in the actual array before the event reads
 * them. In particular do not run a refusal test on a truncated request. */
#define DRIVE_TEXT(array, text, event) do { \
    fixture_format(array, "%s", text); \
    event; \
} while (0)

#define SAMPLE_TEXT(report, a, first, b, second) do { \
    __typeof__(&(report)) const sample_ = &(report); \
    fixture_format(sample_->a, "%s", first); \
    fixture_format(sample_->b, "%s", second); \
} while (0)

/* Some callers also need the emitted byte count for the next write. */
static inline int fixture_count(int length, size_t size)
{
    return FIXTURE_REPLY(length > 0 && (size_t)length < size, length);
}

#define fixture_length(array, ...) \
    fixture_count(snprintf(TEXT_BUFFER(array), __VA_ARGS__), sizeof(array))

/* Build a nonempty record in the caller's array. Keep the checked byte
 * count when the peer will send or compare exactly that much data. */
#define FIXTURE_MESSAGE(text, capacity, count, ...) \
    char text[capacity]; \
    int count = fixture_length(text, __VA_ARGS__)
#define FIXTURE_LINE(text, capacity, ...) \
    char text[capacity]; \
    fixture_length(text, __VA_ARGS__)
#define FIXTURE_SUFFIX(path, stem, suffix) \
    FIXTURE_LINE(path, sizeof(stem) + sizeof(suffix), "%s" suffix, stem)

/* PATH can exceed the fixed-size buffers used for individual filenames. */
static inline void prepend_tools(const char *dir, const char *path)
{
    size_t size = FIXTURE_REPLY(path, strlen(dir) + strlen(path) + 2);
    FIXTURE_RESULT(char *search, malloc(size), search);
    EXPECT_AFTER(checked_text(search, size, "%s:%s", dir, path), !setenv("PATH", search, 1));
    free(search);
}

/* Paths are stable names, resolved in order. A return to the parent
 * changes where subsequent entries are removed. Stop at the first error. */
#define CLEAN_PATHS(...) do { \
    FOR_FIXTURE_ROWS(i_, paths_, (const struct { int (*act)(const char *); const char *path; }), __VA_ARGS__) { \
        FAIL_FIXTURE_IF(paths_[i_].act(paths_[i_].path) != 0, \
                        "cleanup step %zu (%s) failed: %s\n", i_, paths_[i_].path, strerror(errno)); \
    } \
} while (0)

/* Create nested fixture directories in parent-first order. */
#define FIXTURE_DIRS(...) EXPECT_EACH_TEXT(folder_, !mkdir(folder_, 0700), __VA_ARGS__)
#define FIXTURE_TREE(name, prefix, ...) \
    char *name = fixture_workdir(prefix); \
    FIXTURE_DIRS(__VA_ARGS__)

/* The mutable template belongs to the calling block, including cleanup. */
#define fixture_dir(prefix) checked_dir(mkdtemp((char[]){prefix "-XXXXXX"}))
#define fixture_workdir(prefix) enter_workdir(fixture_dir(prefix))

FIXTURE_PROBE(inline char *checked_dir(char *dir), FIXTURE_REPLY(dir, dir))

FIXTURE_PROBE(inline char *enter_workdir(char *dir), FIXTURE_REPLY(!chdir(dir), dir))

/* A successful fixture must leave no files behind. Absolute workdirs
 * exit via "/", relative ones via "..". Remove any last file inside. */
static inline int finish_workdir(const char *parent, const char *dir, const char *last_file)
{
    EXPECT_WHEN(last_file, !unlink(last_file));
    CLEAN_PATHS({chdir, parent}, {rmdir, dir});
    return 0;
}

FIXTURE_READING(inline pid_t fixture_fork(void),
    FIXTURE_RESULT(pid_t pid, fork(), pid >= 0), pid)

/* A child must exec, terminate or be killed by its parent. Falling
 * through must never run the parent's checks or mutate its fixtures.
 * Reserve exit 125 for a child that returned unexpectedly. */
#define FIXTURE_CHILD(name) \
    pid_t name = fixture_fork(); \
    for (; name == 0; _exit(125))

FIXTURE_SEQUENCE(inline void expect_child_exit(pid_t pid, int code), pid > 0,
    FIXTURE_OUTPUT(int status, waitpid(pid, &status, 0) == pid),
    assert(WIFEXITED(status) && WEXITSTATUS(status) == code))

/* A scripted refusal must stay negative. A stale request or missing
 * lease represented by zero would silently simulate a successful reply. */
#define RETURN_ERROR_IF(condition, code) do { \
    _Static_assert((code) < 0, "expected an error from " #condition); \
    if (condition) \
        return (code); \
} while (0)

/* System call doubles return -1 and expose the injected error to the caller. */
FIXTURE_READING(inline int fail_syscall(int error),
    errno = error,
    -1)

/* The match can count calls or inspect a descriptor. Resolve it once,
 * before evaluating the error for the chosen device. */
#define FAIL_SYSCALL_WHEN(match, error) \
    STEP_WHEN(match, return fail_syscall(error))

/* A one-shot fault stays armed through unrelated calls. Consume it before
 * setting errno, and never inspect the match while the fault is disarmed. */
#define FAIL_ONCE_WHEN(armed, match, error) \
    PAIR_WHEN((armed) && (match), (armed) = false, return fail_syscall(error))

/* Keep the flags, permissions and choice of open function at the call site. */
#define checked_fd(operation) fixture_descriptor((operation), #operation, __FILE__, __LINE__)

FIXTURE_READING(inline int fixture_descriptor(int fd, const char *operation, const char *file, int line),
    STEP_WHEN(fd < 0, fprintf(stderr, "%s:%d: %s returned %d\n", file, line, operation, fd)),
    FIXTURE_REPLY(fd >= 0, fd))

/* Diagnose delayed I/O errors separately from the final operation. An
 * unsuccessful close still consumes the handle. Never retry it. */
#define FINISH_HANDLE(handle, check) do { \
    CHECK_FIXTURE((check), "before closing " #handle, #check); \
    FAIL_FIXTURE_IF(_Generic((handle), int: close, FILE *: fclose)(handle) != 0, \
                    "closing %s after %s: %s\n", #handle, #check, strerror(errno)); \
} while (0)

/* Inspect a result while its fixture still exists. Report which check
 * owned the file if removing it fails. */
#define CHECK_AND_UNLINK(path, check) do { \
    CHECK_FIXTURE((check), "before unlinking " #path, #check); \
    FAIL_FIXTURE_IF(unlink(path) != 0, "unlinking %s after %s: %s\n", #path, #check, strerror(errno)); \
} while (0)

/* Keep short writes visible, including on streams with injected errors. */
FIXTURE_ACTION(inline void fixture_write_fd(int fd, const void *bytes, size_t size),
    fd >= 0 && size <= SSIZE_MAX && (bytes || !size),
    FINISH_HANDLE(fd, write(fd, bytes, size) == (ssize_t)size))

FIXTURE_ACTION(inline void replace_fixture_fd(int fd, int target),
    fd >= 0 && target >= 0 && fd != target, FINISH_HANDLE(fd, dup2(fd, target) == target))

FIXTURE_READING(inline void *fixture_alloc(size_t size),
    FIXTURE_RESULT(void *data, malloc(size), data), data)

FIXTURE_READING(inline FILE *fixture_scratch(void),
    FIXTURE_RESULT(FILE *file, tmpfile(), file), file)

/* Acquire the competing writer before asking the service to use the resource. */
FIXTURE_PROBE(inline int hold_exclusive(int fd), FIXTURE_REPLY(fd >= 0 && !flock(fd, LOCK_EX | LOCK_NB), fd))

FIXTURE_READING(inline FILE *fixture_stream(const char *path, const char *mode),
    FIXTURE_RESULT(FILE *file, fopen(path, mode), file), file)

#endif
