/* SPDX-License-Identifier: MPL-2.0 */
#define _POSIX_C_SOURCE 200809L
#include "pending_job_file.h"
#include "file_write.h"
#include "command_format.h"
#include "json_field.h"
#include "json_file.h"
#include "print_state_rules.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>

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

    f = fopen(path, "rb");
    if (!f)
        return -1;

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
    if (*p++ != '"')
        return NULL;
    while (*p != '"') {
        if ((unsigned char)*p < 0x20 || size <= 1)
            return NULL;
        if (*p == '\\') {
            p++;
            if (*p != '"' && *p != '\\')
                return NULL;
        }
        *out++ = *p++;
        size--;
    }
    *out = '\0';
    return skip_space(p + 1);
}

/* Each change describes one extruder. Keep both names inside that object,
 * even if a name contains a quote, brace or the other change's type. */
static const char *read_change(const char *p, deneb_pending_job_file_t *job)
{
    char type[32] = "";
    deneb_pending_change_t change = {0};
    int typed = 0, loaded = 0, target = 0, indexed = 0;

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
        }
    } while (p && *p == ',');
    if (!p || *p != '}' || !loaded || !target)
        return NULL;

    change.required = 1;
    if (strcmp(type, "material_change") == 0 && !job->material.required)
        job->material = change;
    else if (strcmp(type, "print_core_change") == 0 && !job->nozzle.required)
        job->nozzle = change;
    else
        return NULL;
    return skip_space(p + 1);
}

static int read_changes(const char *json, deneb_pending_job_file_t *job)
{
    static const char key[] = "\"configuration_changes_required\"";
    const char *p = json;

    while ((p = strstr(p, key))) {
        const char *before = p;
        while (before > json && isspace((unsigned char)before[-1]))
            before--;
        p = skip_space(p + sizeof(key) - 1);
        /* A string value can have the same spelling as the key. */
        if (before > json && before[-1] == ':')
            continue;
        if (*p != ':')
            return -1;
        p = skip_space(p + 1);
        if (*p != '[')
            return -1;
        do {
            p = read_change(skip_space(p + 1), job);
        } while (p && *p == ',');
        /* The native single-job writer puts the change array last. Reject
         * partial writes and extra jobs to avoid showing a subset. */
        for (const char *end = "]}]"; p && *end; end++) {
            if (*p != *end)
                p = NULL;
            else
                p = skip_space(p + 1);
        }
        return p && !*p ? 0 : -1;
    }
    /* A pending user decision always has a nonempty change list. */
    char status[32];
    if (deneb_json_get_value(json, "status", status, sizeof(status)) == 0 &&
        strcmp(status, "wait_user_action") == 0)
        return -1;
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

    deneb_json_get_value(buf, "path", job->path, sizeof(job->path));
    deneb_json_get_value(buf, "name", job->name, sizeof(job->name));
    deneb_json_get_value(buf, "uuid", job->uuid, sizeof(job->uuid));
    deneb_json_get_value(buf, "source", job->source, sizeof(job->source));
    deneb_json_get_value(buf, "cloud_job_id", job->cloud_job_id,
                         sizeof(job->cloud_job_id));
    deneb_json_get_int_value(buf, "deneb_tracker", &job->tracker);
    if (memchr(buf, '\0', len) || read_changes(buf, job) < 0) {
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
           !strcmp(a->target, b->target);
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

int deneb_pending_job_file_lock(const char *path)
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
        st.st_uid != geteuid() || flock(fd, LOCK_EX | LOCK_NB) != 0) {
        close(fd);
        return -1;
    }
    return fd;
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

int deneb_pending_job_file_clear(const char *path)
{
    int fd = deneb_pending_job_file_lock(path);
    if (fd < 0)
        return -1;
    int result = clear_locked(path);
    close(fd);
    return result;
}

int deneb_pending_job_file_clear_default(void)
{
    return deneb_pending_job_file_clear(DENEB_PENDING_JOB_PATH);
}

static int write_replaced(FILE *f, const char **p,
                          const char *old_text, const char *new_text)
{
    size_t old_len = strlen(old_text);
    size_t new_len = strlen(new_text);

    if (strncmp(*p, old_text, old_len) != 0)
        return 0;
    if (fwrite(new_text, 1, new_len, f) != new_len)
        return -1;
    *p += old_len;
    return 1;
}

static int mark_handled_locked(const char *path)
{
    char buf[4096];
    FILE *f;
    const char *p;
    int wrote_change = 0;

    if (read_file(path, buf, sizeof(buf), NULL) < 0)
        return -1;

    if (!strstr(buf, "\"configuration_changes_required\"") &&
        !strstr(buf, "\"status\":\"wait_user_action\""))
        return 0;

    f = deneb_fopen_write(path, 0644);
    if (!f)
        return -1;

    p = buf;
    while (*p) {
        int r = write_replaced(f, &p,
            "\"configuration_changes_required\"",
            "\"configuration_changes_handled\"");
        if (r < 0) {
            fclose(f);
            return -1;
        }
        if (r > 0) {
            wrote_change = 1;
            continue;
        }

        r = write_replaced(f, &p,
            "\"status\":\"wait_user_action\"",
            "\"status\":\"" DENEB_PRINT_PHASE_NAME_PRE_PRINT "\"");
        if (r < 0) {
            fclose(f);
            return -1;
        }
        if (r > 0) {
            wrote_change = 1;
            continue;
        }

        if (fputc(*p++, f) == EOF) {
            fclose(f);
            return -1;
        }
    }

    if (fclose(f) != 0)
        return -1;
    return wrote_change ? 0 : -1;
}

int deneb_pending_job_file_finish_action(
    const char *path, const deneb_pending_job_file_t *expected,
    const deneb_pending_job_action_plan_t *plan)
{
    const char *target = path && path[0] ? path : DENEB_PENDING_JOB_PATH;
    deneb_pending_job_file_t current;

    if (!expected || !plan || expected->tracker != plan->tracker)
        return -1;
    int fd = deneb_pending_job_file_lock(target);
    if (fd < 0)
        return -1;

    /* The RPC succeeded. If another job arrived, leave its metadata alone.
     * Registration, direct clear and both finish paths use this same lock. */
    int result = 0;
    if (deneb_pending_job_file_load(target, &current) == 0 &&
        deneb_pending_job_file_matches(&current, expected)) {
        if (plan->clear_after_success ||
            (plan->mark_handled_after_success && mark_handled_locked(target) < 0))
            result = clear_locked(target);
    }
    close(fd);
    return result;
}
