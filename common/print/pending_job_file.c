/* SPDX-License-Identifier: MPL-2.0 */
#define _POSIX_C_SOURCE 200809L
#include "pending_job_file.h"
#include "command_format.h"
#include "json_file.h"
#include "print_state_rules.h"
#include "sha256.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/random.h>
#include <unistd.h>

void deneb_pending_job_file_init(deneb_pending_job_file_t *job)
{
    if (!job)
        return;
    memset(job, 0, sizeof(*job));
    job->tracker = -1;
}

void deneb_pending_job_action_plan_init(deneb_pending_job_action_plan_t *plan)
{
    if (!plan)
        return;
    memset(plan, 0, sizeof(*plan));
    plan->kind = DENEB_PENDING_JOB_ACTION_NONE;
    plan->tracker = -1;
}

void deneb_pending_job_upload_check_init(deneb_pending_job_upload_check_t *check)
{
    if (!check)
        return;
    memset(check, 0, sizeof(*check));
    check->status = DENEB_PENDING_JOB_UPLOAD_CLEAR;
    check->tracker = -1;
}

void deneb_pending_job_conflict_prompt_init(
    deneb_pending_job_conflict_prompt_t *prompt)
{
    if (!prompt)
        return;
    memset(prompt, 0, sizeof(*prompt));
    snprintf(prompt->job_name, sizeof(prompt->job_name), "%s",
             "network print");
}

static int read_file(const char *path, char *buf, size_t buf_sz, size_t *out_len)
{
    FILE *f;
    size_t n;

    if (!path || !buf || buf_sz < 2)
        return -1;

    int fd = open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return -1;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || !(f = fdopen(fd, "rb"))) {
        close(fd);
        return -1;
    }

    n = fread(buf, 1, buf_sz - 1, f);
    if (ferror(f) || !feof(f)) {
        fclose(f);
        return -1;
    }
    fclose(f);

    if (n == 0)
        return -1;
    buf[n] = '\0';
    if (out_len)
        *out_len = n;
    return 0;
}

int deneb_pending_job_file_read_raw_array(const char *path,
                                          char *out,
                                          size_t out_sz,
                                          size_t *out_len)
{
    char *p;
    size_t n = 0;

    if (read_file(path, out, out_sz, &n) < 0)
        return -1;

    p = out;
    while (*p && isspace((unsigned char)*p))
        p++;
    if (*p != '[')
        return -1;

    if (out_len)
        *out_len = n;
    return 0;
}

int deneb_pending_job_file_read_default_raw_array(char *out,
                                                  size_t out_sz,
                                                  size_t *out_len)
{
    return deneb_pending_job_file_read_raw_array(DENEB_PENDING_JOB_PATH, out,
                                                out_sz, out_len);
}

void deneb_pending_job_file_read_default_array_or_empty(char *out,
                                                        size_t out_sz)
{
    deneb_json_file_read_array_or_empty(DENEB_PENDING_JOB_PATH, out, out_sz);
}

static const char *skip_space(const char *p)
{
    return p + strspn(p, " \t\n\r");
}

/* Native pending files use the escaping from deneb_json_escape_string. */
static const char *read_string(const char *p, char *out, size_t size)
{
    if (*p != '"')
        return NULL;
    ++p;
    while (*p && *p != '"') {
        if ((unsigned char)*p < 0x20 || (out && size <= 1))
            return NULL;
        if (*p == '\\') {
            p++;
            if (*p != '"' && *p != '\\')
                return NULL;
        }
        if (out) {
            *out++ = *p;
            --size;
        }
        ++p;
    }
    if (!*p)
        return NULL;
    if (out)
        *out = '\0';
    return skip_space(p + 1);
}

/* Each change describes one extruder. Keep both names inside that object,
 * even if a name contains a quote, brace or the other change's type. */
static const char *read_change(const char *p, deneb_pending_job_file_t *job)
{
    char type[32] = "";
    deneb_pending_change_t change = {0};
    int typed = 0, loaded = 0, target = 0, indexed = 0, unconfirmed = 0;

    if (*p != '{')
        return NULL;
    do {
        char key[32], value[96];
        p = read_string(skip_space(p + 1), key, sizeof(key));
        if (!p || *p != ':')
            return NULL;
        p = skip_space(p + 1);
        if (strcmp(key, "index") == 0) {
            if (indexed++ || *p != '0')
                return NULL;
            p = skip_space(p + 1);
        } else if (strcmp(key, "type_of_change") == 0) {
            if (typed++)
                return NULL;
            p = read_string(p, type, sizeof(type));
        } else if (strcmp(key, "origin_name") == 0) {
            if (loaded++)
                return NULL;
            p = read_string(p, change.loaded, sizeof(change.loaded));
        } else if (strcmp(key, "target_name") == 0) {
            if (target++)
                return NULL;
            p = read_string(p, change.target, sizeof(change.target));
        } else {
            p = read_string(p, value, sizeof(value));
            if (p && !strcmp(key, "origin_id"))
                unconfirmed = !value[0];
            else if (p && !strcmp(key, "target_id"))
                snprintf(change.target_id, sizeof(change.target_id), "%.63s", value);
        }
    } while (p && *p == ',');
    if (!p || *p != '}' || !loaded || !target)
        return NULL;
    if (unconfirmed)
        change.loaded[0] = '\0';

    change.required = 1;
    if (strcmp(type, "material_change") == 0 && !job->material.required)
        job->material = change;
    else if (strcmp(type, "print_core_change") == 0 && !job->nozzle.required)
        job->nozzle = change;
    else
        return NULL;
    return skip_space(p + 1);
}

/* Walk unused native metadata (configuration, constraints, etc.) without
 * mistaking a nested field or quoted text for a member of the queued job.
 * The writer emits only strings, integers, booleans and small containers. */
static const char *skip_metadata(const char *p, unsigned depth)
{
    if (*p == '"')
        return read_string(p, NULL, 0);
    if (*p == '[' || *p == '{') {
        if (depth == 0)
            return NULL;
        char end = *p == '[' ? ']' : '}';
        p = skip_space(p + 1);
        if (*p == end)
            return skip_space(p + 1);
        for (;;) {
            if (end == '}') {
                p = read_string(p, NULL, 0);
                if (!p || *p != ':')
                    return NULL;
                p = skip_space(p + 1);
            }
            p = skip_metadata(p, depth - 1);
            if (!p)
                return NULL;
            if (*p == end)
                return skip_space(p + 1);
            if (*p != ',')
                return NULL;
            p = skip_space(p + 1);
        }
    }
    if (!strncmp(p, "true", 4) || !strncmp(p, "null", 4))
        return skip_space(p + 4);
    if (!strncmp(p, "false", 5))
        return skip_space(p + 5);
    if (*p == '-')
        ++p;
    if (!isdigit((unsigned char)*p))
        return NULL;
    return skip_space(p + (*p == '0' ? 1 : strspn(p, "0123456789")));
}

typedef struct {
    const char *changes_key;
    const char *waiting_value;
} pending_fields_t;

/* The native queue holds exactly one record. Keep identity, requirements
 * and the two spans used for post-action cleanup in that same object. */
static int read_job(const char *json, deneb_pending_job_file_t *job,
                    pending_fields_t *fields)
{
    char status[32] = "";
    struct {
        const char *name;
        char *out;
        size_t size;
        int seen;
    } strings[] = {
        {"name", job->name, sizeof(job->name), 0},
        {"path", job->path, sizeof(job->path), 0},
        {"source", job->source, sizeof(job->source), 0},
        {"uuid", job->uuid, sizeof(job->uuid), 0},
        {"cloud_job_id", job->cloud_job_id, sizeof(job->cloud_job_id), 0},
        {"status", status, sizeof(status), 0},
    };
    const char *p = skip_space(json);
    *fields = (pending_fields_t){0};
    if (*p != '[' || *(p = skip_space(p + 1)) != '{')
        return -1;
    do {
        char key[64];
        const char *start = skip_space(p + 1);
        p = read_string(start, key, sizeof(key));
        if (!p || *p != ':')
            return -1;
        p = skip_space(p + 1);
        if (!strcmp(key, "configuration_changes_required")) {
            if (fields->changes_key || *p != '[')
                return -1;
            fields->changes_key = start;
            do {
                p = read_change(skip_space(p + 1), job);
            } while (p && *p == ',');
            if (!p || *p != ']')
                return -1;
            p = skip_space(p + 1);
        } else if (!strcmp(key, "deneb_tracker")) {
            if (job->tracker >= 0 || !isdigit((unsigned char)*p))
                return -1;
            char *end;
            errno = 0;
            long tracker = strtol(p, &end, 10);
            if (errno || tracker > INT_MAX || (*p == '0' && end > p + 1))
                return -1;
            job->tracker = (int)tracker;
            p = skip_space(end);
        } else {
            size_t i = 0;
            size_t count = sizeof(strings) / sizeof(strings[0]);
            while (i < count && strcmp(key, strings[i].name))
                ++i;
            if (i == count) {
                p = skip_metadata(p, 8);
            } else {
                if (strings[i].seen++)
                    return -1;
                const char *value = p;
                p = read_string(p, strings[i].out, strings[i].size);
                if (p && strings[i].out == status && !strcmp(status, "wait_user_action"))
                    fields->waiting_value = value;
            }
        }
    } while (p && *p == ',');
    if (!p || *p != '}' || (fields->waiting_value && !fields->changes_key))
        return -1;
    p = skip_space(p + 1);
    return *p == ']' && !*skip_space(p + 1) ? 0 : -1;
}

int deneb_pending_job_file_review(const char *json, deneb_pending_job_file_t *job,
                                  char id[65])
{
    pending_fields_t fields;
    deneb_pending_job_file_init(job);
    if (!json || !job || !id || read_job(json, job, &fields) ||
        !fields.waiting_value || !deneb_pending_job_file_has_conflict(job) ||
        !deneb_print_is_job_uuid(job->uuid) || !job->name[0] || !job->path[0])
        return -1;

    deneb_sha256_t hash;
    uint8_t digest[32];
    deneb_sha256_init(&hash);
    deneb_sha256_update(&hash, (const uint8_t *)json, strlen(json));
    deneb_sha256_final(&hash, digest);
    deneb_sha256_hex(digest, id);
    return 0;
}

int deneb_pending_job_file_load(const char *path,
                                deneb_pending_job_file_t *job)
{
    char buf[8192];
    size_t len;

    if (!job)
        return -1;

    deneb_pending_job_file_init(job);
    if (deneb_pending_job_file_read_raw_array(path, buf, sizeof(buf), &len) < 0)
        return -1;

    pending_fields_t fields;
    if (read_job(buf, job, &fields) < 0 || memchr(buf, '\0', len)) {
        if (job->tracker < 0)
            return -1;
        job->invalid_changes = 1;
        job->material = (deneb_pending_change_t){0};
        job->nozzle = (deneb_pending_change_t){0};
    }
    return 0;
}

int deneb_pending_job_file_load_default(deneb_pending_job_file_t *job)
{
    return deneb_pending_job_file_load(DENEB_PENDING_JOB_PATH, job);
}

int deneb_pending_job_file_load_pending_default(deneb_pending_job_file_t *job)
{
    return deneb_pending_job_file_load_default(job) == 0 &&
           deneb_pending_job_file_is_pending(job) ? 0 : -1;
}

int deneb_pending_job_file_load_conflict_default(deneb_pending_job_file_t *job)
{
    return deneb_pending_job_file_load_default(job) == 0 &&
           deneb_pending_job_file_has_conflict(job) ? 0 : -1;
}

int deneb_pending_job_file_has_pending_default(void)
{
    deneb_pending_job_file_t job;
    return deneb_pending_job_file_load_pending_default(&job) == 0;
}

deneb_pending_job_file_state_t deneb_pending_job_file_state_default(void)
{
    struct stat st;
    if (lstat(DENEB_PENDING_JOB_PATH, &st) < 0)
        return errno == ENOENT ? DENEB_PENDING_JOB_ABSENT : DENEB_PENDING_JOB_UNTRACKED;
    if (!S_ISREG(st.st_mode) || !deneb_pending_job_file_has_pending_default())
        return DENEB_PENDING_JOB_UNTRACKED;
    return DENEB_PENDING_JOB_TRACKED;
}

int deneb_pending_job_file_has_conflict_default(void)
{
    struct stat st;

    if (stat(DENEB_PENDING_JOB_PATH, &st) != 0 &&
        (errno == ENOENT || errno == ENOTDIR))
        return 0;

    deneb_pending_job_file_t job;
    return deneb_pending_job_file_load_conflict_default(&job) == 0;
}

int deneb_pending_job_file_plan_action(const deneb_pending_job_file_t *job,
                                       const char *instruction,
                                       deneb_pending_job_action_plan_t *plan)
{
    if (!job || !instruction || !plan || !deneb_pending_job_file_is_pending(job))
        return -1;

    deneb_pending_job_action_plan_init(plan);
    plan->tracker = job->tracker;

    if (strcmp(instruction, DENEB_PRINT_REQ_PREPARE) == 0) {
        if (job->invalid_changes || !job->path[0])
            return -1;
        plan->kind = DENEB_PENDING_JOB_ACTION_START;
        snprintf(plan->command, sizeof(plan->command), "%s",
                 DENEB_COMMAND_VERB_JOB);
        snprintf(plan->path, sizeof(plan->path), "%s", job->path);
        snprintf(plan->source, sizeof(plan->source), "%s",
                 deneb_print_job_source_or_default(job->source));
        snprintf(plan->uuid, sizeof(plan->uuid), "%s",
                 deneb_print_job_uuid_or_default(job->uuid));
        snprintf(plan->cloud_job_id, sizeof(plan->cloud_job_id), "%s",
                 job->cloud_job_id);
        plan->mark_handled_after_success = 1;
        return 0;
    }

    if (strcmp(instruction, DENEB_COMMAND_VERB_ABORT) == 0) {
        plan->kind = DENEB_PENDING_JOB_ACTION_ABORT;
        snprintf(plan->command, sizeof(plan->command), "%s",
                 DENEB_COMMAND_VERB_ABORT);
        plan->clear_after_success = 1;
        return 0;
    }

    return -1;
}

static int same_change(const deneb_pending_change_t *a, const deneb_pending_change_t *b)
{
    return a->required == b->required && !strcmp(a->loaded, b->loaded) &&
           !strcmp(a->target, b->target) && !strcmp(a->target_id, b->target_id);
}

int deneb_pending_job_file_matches(const deneb_pending_job_file_t *a,
                                   const deneb_pending_job_file_t *b)
{
    return a && b && a->tracker == b->tracker &&
           a->invalid_changes == b->invalid_changes &&
           !strcmp(a->uuid, b->uuid) && !strcmp(a->path, b->path) &&
           !strcmp(a->name, b->name) && !strcmp(a->source, b->source) &&
           !strcmp(a->cloud_job_id, b->cloud_job_id) &&
           same_change(&a->material, &b->material) && same_change(&a->nozzle, &b->nozzle);
}

static int open_lock(const char *path)
{
    char name[1024];
    struct stat st;
    if (!path || !*path)
        return -1;
    int n = snprintf(name, sizeof(name), "%s.lock", path);
    if (n < 0 || (size_t)n >= sizeof(name))
        return -1;

    /* A replace or clear must leave the lock inode in place. Fail closed
     * on contention rather than blocking the UI or API event loop. */
    int fd = open(name, O_RDWR | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
    if (fd < 0)
        return -1;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1 ||
        st.st_uid != geteuid()) {
        close(fd);
        return -1;
    }
    return fd;
}

int deneb_pending_job_file_lock(const char *path)
{
    int fd = open_lock(path);
    if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) != 0) {
        int error = errno;
        close(fd);
        errno = error;
        return -1;
    }
    return fd;
}

int deneb_pending_job_file_lock_empty_default(void)
{
    int fd = deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH);
    if (fd >= 0 && deneb_pending_job_file_state_default() != DENEB_PENDING_JOB_ABSENT) {
        close(fd);
        return -1;
    }
    return fd;
}

int deneb_pending_job_file_adopt_empty_default(int fd)
{
    /* The descriptor shares the parent's open lock. Taking the same lock
     * again through it is a no-op; any other holder makes this fail. */
    struct stat held, named;
    int named_fd = open_lock(DENEB_PENDING_JOB_PATH);
    int same = named_fd >= 0 && !fstat(fd, &held) && !fstat(named_fd, &named) &&
               held.st_dev == named.st_dev && held.st_ino == named.st_ino;
    if (named_fd >= 0)
        close(named_fd);
    if (!same || fcntl(fd, F_SETFD, FD_CLOEXEC) || flock(fd, LOCK_EX | LOCK_NB) ||
        deneb_pending_job_file_state_default() != DENEB_PENDING_JOB_ABSENT)
        return -1;
    return fd;
}

/* The existing lock file lives beside exactly one queue. Store the tracker
 * plus one (zero means unset), never the printer job contents. A distinct
 * Stop slot lets an accepted emergency abort invalidate the queued start
 * even when another process owns the metadata lock. Registration resets
 * all three slots only after replacing the record. */
enum { START_SLOT, CANCEL_SLOT, STOP_SLOT, SLOT_COUNT };

/* The sender holds the queue flock through the RPC. Only the sender
 * writes the verifier. Only the serial command loop writes the consumed
 * digest, at a separate offset so a late receipt cannot replace a claim. */
#define ATTEMPT_OFFSET (SLOT_COUNT * sizeof(unsigned))
#define CONSUMED_OFFSET (ATTEMPT_OFFSET + 32)

static void start_digest(deneb_start_attempt_t attempt, int tracker,
                         const char *uuid, const char *path, uint8_t digest[32])
{
    deneb_sha256_t hash;
    deneb_sha256_init(&hash);
    deneb_sha256_update(&hash, (const uint8_t *)&attempt.high, sizeof(attempt.high));
    deneb_sha256_update(&hash, (const uint8_t *)&attempt.low, sizeof(attempt.low));
    deneb_sha256_update(&hash, (const uint8_t *)&tracker, sizeof(tracker));
    deneb_sha256_update(&hash, (const uint8_t *)uuid, strlen(uuid) + 1);
    deneb_sha256_update(&hash, (const uint8_t *)path, strlen(path) + 1);
    deneb_sha256_final(&hash, digest);
}

static int match_start(int fd, const deneb_pending_job_key_t *key, uint8_t digest[32])
{
    uint8_t stored[32];
    ssize_t n = pread(fd, stored, sizeof(stored), ATTEMPT_OFFSET);
    if (!n)
        return DENEB_COMMAND_STALE;
    if (n != sizeof(stored))
        return -1;
    start_digest(key->attempt, key->tracker, key->uuid, key->path, digest);
    return memcmp(stored, digest, sizeof(stored)) ? DENEB_COMMAND_STALE : 0;
}

static int consume_start(int fd, const deneb_pending_job_key_t *key)
{
    unsigned claims[SLOT_COUNT];
    ssize_t n = pread(fd, claims, sizeof(claims), 0);
    if (!n)
        return DENEB_COMMAND_STALE;
    if (n != sizeof(claims))
        return -1;
    if (claims[START_SLOT] != (unsigned)key->tracker + 1 ||
        claims[CANCEL_SLOT] == claims[START_SLOT] || claims[STOP_SLOT] == claims[START_SLOT])
        return DENEB_COMMAND_STALE;

    uint8_t digest[32], consumed[32];
    int rc = match_start(fd, key, digest);
    if (rc)
        return rc;
    n = pread(fd, consumed, sizeof(consumed), CONSUMED_OFFSET);
    if (n != 0 && n != sizeof(consumed))
        return -1;
    if (n && !memcmp(digest, consumed, sizeof(consumed)))
        return DENEB_COMMAND_STALE;
    return pwrite(fd, digest, sizeof(digest), CONSUMED_OFFSET) == sizeof(digest) ? 0 : -1;
}

int deneb_pending_job_file_consume_start(const deneb_pending_job_key_t *key)
{
    int fd = open_lock(DENEB_PENDING_JOB_PATH);
    if (fd < 0)
        return -1;
    int rc = consume_start(fd, key);
    close(fd);
    return rc;
}

static int set_slot(int fd, size_t slot, unsigned value)
{
    return pwrite(fd, &value, sizeof(value), slot * sizeof(value)) == sizeof(value)
        ? 0 : -1;
}

static int check_claim(int fd, int job_tracker, int start)
{
    if (job_tracker < 0)
        return -1;
    unsigned claims[SLOT_COUNT] = {0};
    ssize_t n = pread(fd, claims, sizeof(claims), 0);
    if (n < 0 || n % sizeof(unsigned) != 0)
        return -1;

    unsigned tracker = (unsigned)job_tracker + 1;
    if (claims[CANCEL_SLOT] == tracker || claims[STOP_SLOT] == tracker ||
        (start && claims[START_SLOT] == tracker))
        return 1;

    return 0;
}

int deneb_pending_job_file_claim_start(int fd, int tracker, const char *uuid,
                                       const char *path, deneb_start_attempt_t *out)
{
    if (!uuid || !path || !out)
        return -1;
    int rc = check_claim(fd, tracker, 1);
    if (rc)
        return rc;

    deneb_start_attempt_t attempt;
    uint8_t digest[32];
    if (getrandom(&attempt, sizeof(attempt), GRND_NONBLOCK) != sizeof(attempt) ||
        !attempt.high)
        return -1;
    start_digest(attempt, tracker, uuid, path, digest);
    if (pwrite(fd, digest, sizeof(digest), ATTEMPT_OFFSET) != sizeof(digest) ||
        set_slot(fd, START_SLOT, (unsigned)tracker + 1))
        return -1;
    *out = attempt;
    return 0;
}

int deneb_pending_job_file_claim(int fd, deneb_pending_job_action_plan_t *plan)
{
    if (!plan)
        return -1;
    if (plan->kind == DENEB_PENDING_JOB_ACTION_START)
        return deneb_pending_job_file_claim_start(fd, plan->tracker, plan->uuid,
                                                  plan->path, &plan->attempt);
    int rc = check_claim(fd, plan->tracker, 0);
    return rc ? rc : set_slot(fd, CANCEL_SLOT, (unsigned)plan->tracker + 1);
}

void deneb_pending_job_file_release_claim(int fd, const deneb_pending_job_action_plan_t *plan)
{
    /* A failed rollback deliberately leaves a conservative block. */
    (void)set_slot(fd, plan->kind == DENEB_PENDING_JOB_ACTION_START ? START_SLOT : CANCEL_SLOT, 0);
}

int deneb_pending_job_file_check_upload(const deneb_pending_job_file_t *job,
                                        const char *candidate_path,
                                        const char *fallback_name,
                                        deneb_pending_job_upload_check_t *check)
{
    if (!check)
        return -1;

    deneb_pending_job_upload_check_init(check);
    if (!deneb_pending_job_file_has_path(job))
        return 0;

    check->tracker = job->tracker;
    snprintf(check->uuid, sizeof(check->uuid), "%s", job->uuid);
    snprintf(check->path, sizeof(check->path), "%s", job->path);
    if (deneb_pending_job_file_display_name(job, check->display_name,
                                            sizeof(check->display_name)) != 0 &&
        fallback_name) {
        snprintf(check->display_name, sizeof(check->display_name), "%s",
                 fallback_name);
    }

    if (candidate_path &&
        deneb_pending_job_file_same_path(job->path, candidate_path)) {
        check->status = DENEB_PENDING_JOB_UPLOAD_DUPLICATE;
    } else {
        check->status = DENEB_PENDING_JOB_UPLOAD_BLOCKED;
    }

    return 0;
}

int deneb_pending_job_file_check_upload_default(
    const char *candidate_path,
    const char *fallback_name,
    deneb_pending_job_upload_check_t *check)
{
    deneb_pending_job_file_t job;

    if (!check)
        return -1;

    deneb_pending_job_upload_check_init(check);
    if (deneb_pending_job_file_load_pending_default(&job) != 0)
        return 0;

    return deneb_pending_job_file_check_upload(&job, candidate_path,
                                               fallback_name, check);
}

int deneb_pending_job_file_conflict_prompt(
    const deneb_pending_job_file_t *job,
    deneb_pending_job_conflict_prompt_t *prompt)
{
    if (!prompt)
        return -1;

    deneb_pending_job_conflict_prompt_init(prompt);
    if (!job)
        return -1;

    if (job->name[0])
        snprintf(prompt->job_name, sizeof(prompt->job_name), "%s",
                 job->name);
    prompt->invalid_changes = job->invalid_changes;
    if (job->invalid_changes) {
        /* Show placeholders for both rows. Neither pair can be trusted. */
        prompt->material.required = 1;
        prompt->nozzle.required = 1;
    } else {
        prompt->material = job->material;
        /* Older pending jobs used the Cura ID as the display name. */
        if (deneb_print_is_cluster_guid(prompt->material.loaded))
            prompt->material.loaded[0] = '\0';
        if (deneb_print_is_cluster_guid(prompt->material.target))
            prompt->material.target[0] = '\0';
        prompt->nozzle = job->nozzle;
    }
    prompt->is_pending = deneb_pending_job_file_is_pending(job);
    prompt->has_conflict = deneb_pending_job_file_has_conflict(job);
    return prompt->has_conflict ? 0 : -1;
}

int deneb_pending_job_file_conflict_prompt_default(
    deneb_pending_job_conflict_prompt_t *prompt)
{
    deneb_pending_job_file_t job;

    if (!prompt)
        return -1;
    deneb_pending_job_conflict_prompt_init(prompt);
    if (deneb_pending_job_file_load_default(&job) != 0)
        return -1;
    return deneb_pending_job_file_conflict_prompt(&job, prompt);
}

int deneb_pending_job_file_display_value(const char *value, char *out, size_t out_sz)
{
    const char *base;
    const char *backslash;

    if (!out || out_sz == 0)
        return -1;
    out[0] = '\0';

    if (!value || !*value || strcmp(value, DENEB_PRINT_NONE_VALUE) == 0)
        return -1;

    base = strrchr(value, '/');
    backslash = strrchr(value, '\\');
    if (backslash && (!base || backslash > base))
        base = backslash;
    base = base ? base + 1 : value;
    if (!base || !*base || strcmp(base, DENEB_PRINT_NONE_VALUE) == 0)
        return -1;

    snprintf(out, out_sz, "%s", base);
    return out[0] ? 0 : -1;
}

int deneb_pending_job_file_display_name(const deneb_pending_job_file_t *job,
                                        char *out, size_t out_sz)
{
    if (!job || !out || out_sz == 0)
        return -1;

    if (deneb_pending_job_file_display_value(job->name, out, out_sz) == 0)
        return 0;
    return deneb_pending_job_file_display_value(job->path, out, out_sz);
}

int deneb_pending_job_file_default_display_name(char *out, size_t out_sz)
{
    deneb_pending_job_file_t job;

    if (!out || out_sz == 0)
        return -1;
    out[0] = '\0';

    if (deneb_pending_job_file_load_default(&job) != 0)
        return -1;

    return deneb_pending_job_file_display_name(&job, out, out_sz);
}

int deneb_pending_job_file_has_conflict(const deneb_pending_job_file_t *job)
{
    return deneb_pending_job_file_is_pending(job) &&
           (job->invalid_changes || job->material.required || job->nozzle.required);
}

int deneb_pending_job_file_is_pending(const deneb_pending_job_file_t *job)
{
    return job && job->tracker >= 0;
}

int deneb_pending_job_file_has_path(const deneb_pending_job_file_t *job)
{
    return deneb_pending_job_file_is_pending(job) && job->path[0] != '\0';
}

int deneb_pending_job_file_same_path(const char *pending_path,
                                     const char *candidate_path)
{
    const char *pp;
    const char *cp;

    if (!pending_path || !candidate_path)
        return 0;
    if (strcmp(pending_path, candidate_path) == 0)
        return 1;

    pp = strrchr(pending_path, '/');
    cp = strrchr(candidate_path, '/');
    pp = pp ? pp + 1 : pending_path;
    cp = cp ? cp + 1 : candidate_path;
    return strcmp(pp, cp) == 0;
}

static int clear_locked(const char *path)
{
    if (remove(path) == 0)
        return 0;
    return errno == ENOENT ? 0 : -1;
}

static int clear_matching_locked(int fd, const char *path, const char *uuid,
                                 int (*confirm_idle)(void), const deneb_pending_job_key_t *expected)
{
    if (uuid) {
        deneb_pending_job_file_t job;
        if (deneb_pending_job_file_load(path, &job) != 0 ||
            !deneb_pending_job_file_is_pending(&job)) {
            struct stat st;
            int missing = lstat(path, &st) != 0 && errno == ENOENT;
            return missing ? DENEB_COMMAND_STALE : -1;
        }
        if (strcmp(job.uuid, uuid) ||
            (expected && (job.tracker != expected->tracker || strcmp(job.path, expected->path))))
            return DENEB_COMMAND_STALE;
        if (expected) {
            uint8_t digest[32];
            int rc = match_start(fd, expected, digest);
            if (rc)
                return rc;
        }
    }
    int result = confirm_idle ? confirm_idle() : 0;
    if (result == 0)
        result = clear_locked(path);
    if (result == 0)
        result = ftruncate(fd, 0);
    return result;
}

static int clear_matching(const char *path, const char *uuid, int (*confirm_idle)(void),
                          const deneb_pending_job_key_t *expected)
{
    int fd = deneb_pending_job_file_lock(path);
    if (fd < 0)
        return expected && (errno == EWOULDBLOCK || errno == EINTR) ? 1 : -1;
    int result = clear_matching_locked(fd, path, uuid, confirm_idle, expected);
    close(fd);
    return result;
}

int deneb_pending_job_file_rollback_locked(int fd, const char *uuid)
{
    if (fd < 0 || !deneb_print_is_job_uuid(uuid))
        return -1;
    return clear_matching_locked(fd, DENEB_PENDING_JOB_PATH, uuid, NULL, NULL);
}

int deneb_pending_job_file_clear(const char *path)
{
    return clear_matching(path, NULL, NULL, NULL);
}

int deneb_pending_job_file_clear_if_idle(const char *uuid, int (*confirm_idle)(void))
{
    if (!confirm_idle || !deneb_print_is_job_uuid(uuid))
        return DENEB_COMMAND_STALE;
    return clear_matching(DENEB_PENDING_JOB_PATH, uuid, confirm_idle, NULL);
}

int deneb_pending_job_file_clear_default(void)
{
    return deneb_pending_job_file_clear(DENEB_PENDING_JOB_PATH);
}

int deneb_pending_job_file_rollback_upload(const char *uuid)
{
    if (!deneb_print_is_job_uuid(uuid))
        return -1;
    return clear_matching(DENEB_PENDING_JOB_PATH, uuid, NULL, NULL);
}

int deneb_pending_job_file_clear_key(const deneb_pending_job_key_t *key)
{
    if (!key || !key->attempt.high || !deneb_print_is_job_uuid(key->uuid) ||
        !key->path[0] || key->tracker < 0)
        return -1;
    return clear_matching(DENEB_PENDING_JOB_PATH, key->uuid, NULL, key);
}

int deneb_pending_job_file_clear_started(const char *uuid)
{
    if (!deneb_print_is_job_uuid(uuid))
        return -1;
    int fd = deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH);
    if (fd < 0)
        return errno == EWOULDBLOCK || errno == EINTR ? 1 : -1;
    deneb_pending_job_file_t job;
    int claimed = 1;
    if (deneb_pending_job_file_load(DENEB_PENDING_JOB_PATH, &job) == 0 && !strcmp(job.uuid, uuid))
        claimed = check_claim(fd, job.tracker, 1);
    int result = claimed > 0 ? clear_matching_locked(fd, DENEB_PENDING_JOB_PATH, uuid, NULL, NULL) :
                 claimed ? -1 : DENEB_COMMAND_STALE;
    close(fd);
    return result;
}

int deneb_pending_job_file_clear_after_stop_uuid(const char *uuid)
{
    int rc = clear_matching(DENEB_PENDING_JOB_PATH, uuid, NULL, NULL);
    if (rc == 0 || rc == DENEB_COMMAND_STALE)
        return 0;

    /* Do not delay an active Stop for a queue lock. If removal failed,
     * block both clients from continuing this record after the lock drops. */
    deneb_pending_job_file_t job;
    if (deneb_pending_job_file_load_pending_default(&job) == 0 &&
        (!uuid || !strcmp(uuid, job.uuid))) {
        int fd = open_lock(DENEB_PENDING_JOB_PATH);
        if (fd >= 0) {
            (void)set_slot(fd, STOP_SLOT, (unsigned)job.tracker + 1);
            close(fd);
        }
    }
    return -1;
}

int deneb_pending_job_file_clear_after_stop(void)
{
    return deneb_pending_job_file_clear_after_stop_uuid(NULL);
}

int deneb_pending_job_file_write_locked(const char *path, const char *json, size_t len)
{
    char tmp_path[1024];
    int n = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    if (n < 0 || (size_t)n >= sizeof(tmp_path))
        return -1;

    struct stat previous;
    int preserve_mode = 0;
    if (lstat(path, &previous) == 0)
        preserve_mode = S_ISREG(previous.st_mode);
    else if (errno != ENOENT)
        return -1;

    /* Registration and completion use the same lock and staging file. */
    if (unlink(tmp_path) != 0 && errno != ENOENT)
        return -1;
    int fd = open(tmp_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC,
                  preserve_mode ? 0600 : 0664);
    if (fd < 0)
        return -1;
    FILE *f = fdopen(fd, "wb");
    if (!f) {
        close(fd);
        unlink(tmp_path);
        return -1;
    }

    /* Keep replacement data private while writing and exclude other-write. */
    int written = fwrite(json, 1, len, f) == len &&
                  (!preserve_mode ||
                   (fflush(f) == 0 && fchmod(fd, previous.st_mode & 0775) == 0));
    if (fclose(f) == 0 && written && rename(tmp_path, path) == 0)
        return 0;
    unlink(tmp_path);
    return -1;
}

static int mark_handled_locked(const char *path)
{
    char buf[8192];
    size_t len;
    pending_fields_t fields;
    deneb_pending_job_file_t job;
    deneb_pending_job_file_init(&job);
    if (read_file(path, buf, sizeof(buf), &len) < 0 || memchr(buf, '\0', len) ||
        read_job(buf, &job, &fields) < 0)
        return -1;
    if (!fields.changes_key)
        return 0;

    /* Both substitutions shrink the JSON. Compact the private buffer in
     * one pass, regardless of the order of the two fields. */
    char *out = buf;
    for (const char *p = buf; *p;) {
        const char *replacement;
        if (p == fields.changes_key) {
            replacement = "\"configuration_changes_handled\"";
            p += sizeof("\"configuration_changes_required\"") - 1;
        } else if (p == fields.waiting_value) {
            replacement = "\"" DENEB_PRINT_PHASE_NAME_PRE_PRINT "\"";
            p += sizeof("\"wait_user_action\"") - 1;
        } else {
            *out++ = *p++;
            continue;
        }
        size_t count = strlen(replacement);
        if (count > (size_t)(p - out))
            return -1;
        memcpy(out, replacement, count);
        out += count;
    }
    return deneb_pending_job_file_write_locked(path, buf, (size_t)(out - buf));
}

int deneb_pending_job_file_finish_locked(
    const char *target, const deneb_pending_job_file_t *expected,
    const deneb_pending_job_action_plan_t *plan)
{
    deneb_pending_job_file_t current;
    struct stat st;
    if (!expected || !plan || expected->tracker != plan->tracker)
        return -1;

    /* An external edit can bypass the advisory lock. Only disappearance or
     * an identifiable replacement permits us to skip a successful cleanup. */
    if (deneb_pending_job_file_load(target, &current) != 0)
        return lstat(target, &st) < 0 && errno == ENOENT ? 0 : -1;
    if (!deneb_pending_job_file_matches(&current, expected))
        return !deneb_pending_job_file_is_pending(&current) || current.invalid_changes ? -1 : 0;
    if (plan->clear_after_success)
        return clear_locked(target);
    return plan->mark_handled_after_success ? mark_handled_locked(target) : 0;
}

int deneb_pending_job_file_finish_action(
    const char *path, const deneb_pending_job_file_t *expected,
    const deneb_pending_job_action_plan_t *plan)
{
    const char *target = path && path[0] ? path : DENEB_PENDING_JOB_PATH;
    int fd = deneb_pending_job_file_lock(target);
    if (fd < 0)
        return -1;
    int result = deneb_pending_job_file_finish_locked(target, expected, plan);
    close(fd);
    return result;
}
