/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Print job endpoint implementations.
 */

#define _GNU_SOURCE
#include "api_print_job.h"
#include "print_spool_space.h"
#include "api_multipart.h"
#include "backend_zmq.h"
#include "command_format.h"
#include "pending_job_file.h"
#include "pending_job_registration.h"
#include "print_action_dispatch.h"
#include "print_job_file.h"
#include "print_job_summary.h"
#include "print_state_rules.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void log_print_job_state_cmd(const char *cmd, const char *body)
{
    fprintf(stderr, "deneb-api: print_job/state command=%s body=%s\n",
            cmd ? cmd : "(none)", body ? body : "{}");
}

static void set_message_response(http_response_t *resp, int status_code,
                                 const char *message)
{
    char buf[192];

    resp->status_code = status_code;
    snprintf(buf, sizeof(buf), "{\"message\":\"%s\"}",
             message ? message : "");
    api_http_set_body_str(resp, buf);
}

static void write_pending_job_response(http_response_t *resp, const char *job_name,
                                       const char *uuid, int status_code)
{
    char buf[512];

    deneb_print_job_summary_format_queued_response(
        "Print job already queued", job_name, uuid, buf, sizeof(buf));
    api_http_set_body_str(resp, buf);
    resp->status_code = status_code;
}

static int dispatch_pause(void *ctx)
{
    (void)ctx;
    return backend_zmq_pause();
}

static int dispatch_resume(void *ctx)
{
    (void)ctx;
    return backend_zmq_resume();
}

static int dispatch_abort(void *ctx)
{
    (void)ctx;
    return backend_zmq_abort();
}

static int dispatch_stop(void *ctx)
{
    (void)ctx;
    return backend_zmq_stop_print(NULL);
}

static int dispatch_clear_pending(void *ctx)
{
    const deneb_print_action_plan_t *plan = ctx;
    if (plan->kind == DENEB_PRINT_ACTION_PLAN_CLEAR_PENDING)
        return deneb_pending_job_file_clear_default();
    return deneb_pending_job_file_clear_after_stop();
}

static int registration_start_allowed(void *ctx)
{
    (void)ctx;
    return backend_zmq_print_start_allowed();
}

static int registration_send_job(void *ctx,
                                 const deneb_print_job_start_plan_t *plan)
{
    (void)ctx;
    if (!plan)
        return -1;
    return backend_zmq_send_job(plan);
}

/* Only the API loop publishes and serves a preview. The shared panel file
 * can be replaced by other job sources and carries no identity. */
enum { BMP_HEADER = 66, PIXEL_BYTES = DENEB_THUMB_TARGET_SIZE * DENEB_THUMB_TARGET_SIZE * 2 };
struct cura_preview {
    char uuid[64], path[256], source[32];
    int tracker;
    bool seen_active;
    unsigned char bmp[BMP_HEADER + PIXEL_BYTES];
};
static struct cura_preview *published_preview;
static void publish_preview(struct cura_preview *next);

static bool preview_matches_active(const struct cura_preview *p, const printer_state_t *state)
{
    char name[128];
    return state->has_native_active && state->native_active && !state->cloud_job_id[0] &&
           !strcmp(state->uuid, p->uuid) && !strcmp(state->source, p->source) &&
           !deneb_pending_job_file_display_value(p->path, name, sizeof(name)) &&
           !strcmp(state->filename, name);
}

static void observe_preview_job(const printer_state_t *state)
{
    /* An unrelated print can run while this job waits for approval. Only
     * retire on an observed end or replacement of this particular print.
     * Status expiry alone hides the image until a fresh report arrives. */
    if (preview_matches_active(published_preview, state))
        published_preview->seen_active = true;
    else if (published_preview->seen_active)
        publish_preview(NULL);
}

static void publish_preview(struct cura_preview *next)
{
    free(published_preview);
    published_preview = next;
    backend_zmq_set_job_observer(next ? observe_preview_job : NULL);
}

bool api_print_job_cura_preview(const char *uuid, http_response_t *resp)
{
    const struct cura_preview *p = published_preview;
    if (!p || strcmp(uuid, p->uuid))
        return false;
    const printer_state_t *state = backend_zmq_get_state();
    if (!state->connected)
        return false;
    deneb_print_job_summary_t current;
    backend_zmq_get_job_summary(&current);
    if (current.active) {
        if (!preview_matches_active(p, state))
            return false;
    } else {
        deneb_pending_job_file_t job;
        if (deneb_pending_job_file_load_pending_default(&job) || job.invalid_changes ||
            job.tracker != p->tracker || strcmp(job.uuid, uuid) ||
            strcmp(job.path, p->path) || job.cloud_job_id[0] ||
            (job.source[0] && strcmp(job.source, p->source)))
            return false;
    }
    api_http_set_body(resp, (const char *)p->bmp, sizeof(p->bmp));
    if (!resp->body)
        return false;
    strcpy(resp->content_type, "image/bmp");
    return true;
}

static int register_native_print(const api_print_upload_t *upload,
                                 const char *source,
                                 const char *uuid,
                                 const char *cloud_job_id,
                                 char *failure_message,
                                 size_t failure_message_sz,
                                 int *failure_status_code)
{
    const char *path = upload->storage.dest_path;
    deneb_pending_job_registration_t registration;
    deneb_pending_job_registration_dispatch_ops_t ops = {
        NULL,
        registration_start_allowed,
        registration_send_job
    };

    fprintf(stderr, "deneb-api: registering print path natively: %s\n", path);

    if (deneb_pending_job_registration_from_metadata(
            path, &upload->metadata, source, uuid, cloud_job_id,
            (long long)time(NULL), &registration) < 0) {
        if (failure_message && failure_message_sz > 0) {
            snprintf(failure_message, failure_message_sz, "%s",
                     registration.failure_message[0] ?
                     registration.failure_message :
                     "Failed to validate print job");
        }
        if (failure_status_code) {
            *failure_status_code = registration.failure_status_code > 0 ?
                registration.failure_status_code : 400;
        }
        fprintf(stderr, "deneb-api: failed to validate print metadata for %s: %s\n",
                path, registration.failure_message[0] ?
                registration.failure_message : "unknown validation error");
        return -1;
    }

#ifdef DENEB_IMAGE_STORAGE
    if (!api_upload_spool_current(upload))
        return -1;
#endif
    if (upload->preview) {
        struct cura_preview *preview = upload->preview;
        snprintf(preview->uuid, sizeof(preview->uuid), "%s", registration.job.uuid);
        snprintf(preview->path, sizeof(preview->path), "%s", registration.job.path);
        /* Deferred starts read the queue, which omits the sender's source. */
        snprintf(preview->source, sizeof(preview->source), "%s",
                 registration.should_start_immediately ?
                 registration.job.source : DENEB_PRINT_DEFAULT_JOB_SOURCE);
        preview->tracker = registration.job.tracker;
    }
    int result = -1;
    int start_lock = -1;
    int published = deneb_pending_job_registration_write_default(&registration, &start_lock);
    if (published < 0) {
        fprintf(stderr, "deneb-api: failed to write pending print metadata for %s\n", path);
        if (published != DENEB_COMMAND_UNCONFIRMED)
            return -1;
        goto rollback;
    }

#ifdef DENEB_IMAGE_STORAGE
    if (!api_upload_spool_current(upload))
        goto rollback;
#endif
    if (!registration.should_start_immediately) {
        fprintf(stderr, "deneb-api: pending print waits for user action changes=%d\n",
                registration.change_count);
        return 0;
    }

    result = deneb_pending_job_registration_dispatch_start(&registration, &ops);
    /* A sent JOB may still be waiting for printsvc to open the file. */
    if (result < 0 && result != DENEB_COMMAND_UNCONFIRMED) {
        fprintf(stderr, "deneb-api: failed to send native JOB for %s\n", path);
        goto rollback;
    }
    close(start_lock);
    if (result == DENEB_COMMAND_UNCONFIRMED)
        return result;

    fprintf(stderr, "deneb-api: native print registration accepted for %s\n", path);
    return 0;

rollback:
    /* Roll back before unlocking. The service also retires a rejected
     * start if this sender exits without receiving the reply. */
    if (start_lock >= 0) {
        int rc = deneb_pending_job_file_rollback_locked(start_lock, uuid);
        close(start_lock);
        return rc ? DENEB_COMMAND_UNCONFIRMED : result;
    }
    if (deneb_pending_job_file_rollback_upload(uuid) != 0)
        return DENEB_COMMAND_UNCONFIRMED;
    return result;
}

void api_print_job_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    deneb_print_job_summary_t summary;

    backend_zmq_get_job_summary(&summary);
    if (!summary.active) {
        resp->status_code = 404;
        api_http_set_body_str(resp, "{\"message\":\"Not found\"}");
        return;
    }

    char buf[512];
    if (deneb_print_job_summary_format_um_response(&summary, buf,
                                                   sizeof(buf)) < 0) {
        resp->status_code = 500;
        api_http_set_body_str(resp,
                              "{\"message\":\"Print job response too large\"}");
        return;
    }
    api_http_set_body_str(resp, buf);
}

void api_print_job_state_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    deneb_print_job_summary_t summary;
    backend_zmq_get_job_summary(&summary);
    if (!summary.active) {
        resp->status_code = 404;
        api_http_set_body_str(resp, "{\"message\":\"Not found\"}");
        return;
    }
    char buf[32];
    deneb_print_job_summary_format_string_field(
        &summary, DENEB_PRINT_JOB_SUMMARY_FIELD_STATE, buf, sizeof(buf));
    api_http_set_body_str(resp, buf);
}

void api_print_job_progress_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    deneb_print_job_summary_t summary;
    char buf[16];
    backend_zmq_get_job_summary(&summary);
    deneb_print_job_summary_format_progress_fraction(&summary, buf,
                                                     sizeof(buf));
    api_http_set_body_str(resp, buf);
}

void api_print_job_time_elapsed_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    deneb_print_job_summary_t summary;
    char buf[16];
    backend_zmq_get_job_summary(&summary);
    deneb_print_job_summary_format_time_elapsed(&summary, buf, sizeof(buf));
    api_http_set_body_str(resp, buf);
}

void api_print_job_time_total_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    deneb_print_job_summary_t summary;
    char buf[16];
    backend_zmq_get_job_summary(&summary);
    deneb_print_job_summary_format_time_total(&summary, buf, sizeof(buf));
    api_http_set_body_str(resp, buf);
}

void api_print_job_name_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    deneb_print_job_summary_t summary;
    char buf[196];
    backend_zmq_get_job_summary(&summary);
    deneb_print_job_summary_format_string_field(
        &summary, DENEB_PRINT_JOB_SUMMARY_FIELD_NAME, buf, sizeof(buf));
    api_http_set_body_str(resp, buf);
}

void api_print_job_uuid_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    deneb_print_job_summary_t summary;
    char buf[96];
    backend_zmq_get_job_summary(&summary);
    deneb_print_job_summary_format_string_field(
        &summary, DENEB_PRINT_JOB_SUMMARY_FIELD_UUID, buf, sizeof(buf));
    api_http_set_body_str(resp, buf);
}

void api_print_job_source_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    deneb_print_job_summary_t summary;
    char buf[64];
    backend_zmq_get_job_summary(&summary);
    deneb_print_job_summary_format_string_field(
        &summary, DENEB_PRINT_JOB_SUMMARY_FIELD_SOURCE, buf, sizeof(buf));
    api_http_set_body_str(resp, buf);
}

void api_print_job_datetime_started_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    deneb_print_job_summary_t summary;
    char buf[4];
    backend_zmq_get_job_summary(&summary);
    deneb_print_job_summary_format_string_field(
        &summary, DENEB_PRINT_JOB_SUMMARY_FIELD_DATETIME_STARTED, buf,
        sizeof(buf));
    api_http_set_body_str(resp, buf);
}

void api_print_job_datetime_finished_get(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    deneb_print_job_summary_t summary;
    char buf[4];
    backend_zmq_get_job_summary(&summary);
    deneb_print_job_summary_format_string_field(
        &summary, DENEB_PRINT_JOB_SUMMARY_FIELD_DATETIME_FINISHED, buf,
        sizeof(buf));
    api_http_set_body_str(resp, buf);
}

/* ========== M7 Write Endpoints ========== */

int api_print_job_dispatch_plan(const deneb_print_action_plan_t *plan,
                                http_response_t *resp)
{
    deneb_print_action_dispatch_ops_t ops = {
        (void *)plan,
        dispatch_pause,
        dispatch_resume,
        dispatch_abort,
        dispatch_stop,
        dispatch_clear_pending
    };

    if (!plan) {
        resp->status_code = 400;
        api_http_set_body_str(resp, deneb_print_action_unknown_response());
        return -1;
    }

    int result = deneb_print_action_dispatch(plan, &ops);
    if (result == DENEB_PRINT_ACTION_CLEANUP_FAILED) {
        resp->status_code = 200;
        api_http_set_body_str(resp, plan->kind == DENEB_PRINT_ACTION_PLAN_ABORT ?
            "{\"accepted\":true,\"queue_cleared\":false,\"message\":"
            "\"Cancel accepted. Queue not cleared. Check job status. Do not retry.\"}" :
            "{\"message\":\"Stop accepted. Queue not cleared. Check job status. Do not retry.\"}");
        return result;
    }
    if (result == DENEB_COMMAND_PREPARING) {
        set_message_response(resp, 409, DENEB_COMMAND_PREPARING_MESSAGE);
        return -1;
    }
    if (result == DENEB_COMMAND_MATERIAL || result == DENEB_COMMAND_CHANGING) {
        set_message_response(resp, 409, DENEB_COMMAND_MATERIAL_MESSAGE);
        return -1;
    }
    if (result < 0) {
        set_message_response(resp, 503, plan->failure_message);
        return -1;
    }

    api_http_set_body_str(resp, "{\"message\":\"OK\"}");
    return 0;
}

int api_print_job_dispatch_action(const char *action, http_response_t *resp,
                                  const char *unknown_message)
{
    deneb_print_action_plan_t plan;

    if (deneb_print_action_plan(action, &plan) != 0) {
        resp->status_code = 400;
        api_http_set_body_str(resp, unknown_message ?
                              unknown_message :
                              deneb_print_action_unknown_response());
        return -1;
    }

    return api_print_job_dispatch_plan(&plan, resp);
}

void api_print_job_state_put(const http_request_t *req, http_response_t *resp)
{
    /* Body is a plain string: "pause", "print", or "abort" */
    char cmd[16];
    const char *action =
        deneb_print_action_parse(req->body, cmd, sizeof(cmd)) == 0 ? cmd : NULL;
    log_print_job_state_cmd(action, req->body);

    api_print_job_dispatch_action(action, resp,
                                  deneb_print_state_unknown_response());
}

void api_print_job_post(const http_request_t *req, http_response_t *resp)
{
    if (req->upload_path[0] == '\0') {
        fprintf(stderr, "deneb-api: print upload rejected: no upload_path\n");
        set_message_response(resp, 400, "No file uploaded");
        return;
    }
    if (!req->multipart_boundary[0]) {
        set_message_response(resp, 400, "No file field in upload");
        return;
    }

    /* The router has already applied the route's authorization policy. */
    resp->prepare_print_upload = 1;
}

static int write_upload_range(int input, const multipart_range_t *file,
                              const char *path, const atomic_bool *cancelled)
{
    int output = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (output < 0)
        return -1;
    int rc = copy_multipart_range(input, output, file, cancelled);
    if (close(output) < 0)
        rc = -1;
    return rc;
}

static void write_le32(unsigned char *out, uint32_t value)
{
    for (int i = 0; i < 4; ++i)
        out[i] = (unsigned char)(value >> (8 * i));
}

/* Qt accepts a top-down BMP with RGB565 masks. Keep only the decoded
 * panel pixels, without the original PNG, metadata or an extra encoder. */
static struct cura_preview *prepare_cura_preview(int stage)
{
    _Static_assert(DENEB_THUMB_TARGET_SIZE % 2 == 0, "BMP rows must be word aligned");
    struct cura_preview *p = calloc(1, sizeof(*p));
    if (!p || pread(stage, p->bmp + BMP_HEADER, PIXEL_BYTES, 0) != PIXEL_BYTES) {
        free(p);
        return NULL;
    }
    memcpy(p->bmp, "BM", 2);
    write_le32(p->bmp + 2, sizeof(p->bmp));
    p->bmp[10] = BMP_HEADER;
    p->bmp[14] = 40; /* BITMAPINFOHEADER */
    write_le32(p->bmp + 18, DENEB_THUMB_TARGET_SIZE);
    write_le32(p->bmp + 22, -DENEB_THUMB_TARGET_SIZE);
    p->bmp[26] = 1;
    p->bmp[28] = 16;
    p->bmp[30] = 3; /* BI_BITFIELDS */
    write_le32(p->bmp + 34, PIXEL_BYTES);
    write_le32(p->bmp + 54, 0xf800);
    write_le32(p->bmp + 58, 0x07e0);
    write_le32(p->bmp + 62, 0x001f);
    return p;
}

static void prepare_upload_thumbnail(int archive, api_print_upload_t *upload)
{
    char path[] = DENEB_UPLOAD_TEMP_DIR "/deneb-ufp-thumb-upload-XXXXXX";
    int fd = mkostemp(path, O_CLOEXEC);
    if (fd < 0)
        return;
    if (deneb_print_job_file_extract_ufp_thumbnail_fd(archive, fd) == 0) {
        snprintf(upload->staged_thumbnail, sizeof(upload->staged_thumbnail), "%s", path);
        if (upload->cluster_upload && !upload->cloud_job_id[0] && strcmp(upload->owner, "Digital Factory"))
            upload->preview = prepare_cura_preview(fd);
    } else {
        unlink(path);
    }
    close(fd);
}

int api_upload_room(int volume_fd, long long *units, unsigned long *unit)
{
    return deneb_print_spool_room(volume_fd, units, unit);
}

#ifdef DENEB_IMAGE_STORAGE
static bool room_for_upload(const api_print_upload_t *upload, size_t bytes, http_response_t *resp)
{
    int room = api_upload_spool_space(upload, bytes);
    if (room < 0) set_message_response(resp, 503, "Print storage unavailable");
    if (!room) set_message_response(resp, 507, "Insufficient print storage");
    return room > 0;
}
#endif

/* A saved .ufp becomes a .gcode, which is two bytes longer. */
static const char rename_message[] =
    "Rename the file. Its name must end in .gcode (at most 127 bytes) or .ufp (at most 125 bytes), "
    "must not start with a dot, and can only have visible UTF-8 text";

int api_print_job_prepare_upload(const char *boundary, const char *upload_path,
                                 api_print_upload_t *upload,
                                 http_response_t *resp,
                                 const atomic_bool *cancelled)
{
    char extracted_name[sizeof(upload->storage.filename)];
    /* One byte more than a job name can have: a name that fills it was cut. */
    char filename[sizeof(extracted_name) + 1];
    char validation_message[256] = "";
    multipart_range_t file;
    multipart_field_t fields[] = {
        { .name = "job_instance_uuid", .value = upload->job_instance_uuid,
          .capacity = sizeof(upload->job_instance_uuid) },
        { .name = "cloud_job_id", .value = upload->cloud_job_id,
          .capacity = sizeof(upload->cloud_job_id) },
        { .name = "owner", .value = upload->owner,
          .capacity = sizeof(upload->owner) },
    };
    int input = open(upload_path, O_RDWR | O_CLOEXEC);
    int result = -1;
    if (input < 0 || parse_multipart_upload(input, boundary, &file,
            filename, sizeof(filename), fields, sizeof(fields) / sizeof(fields[0]),
            cancelled) < 0) {
        fprintf(stderr, "deneb-api: print upload rejected: failed to extract multipart file\n");
        set_message_response(resp, 400, "Failed to extract file from upload");
        goto done;
    }

    bool ufp = deneb_print_job_file_has_extension(filename, ".ufp");
    const char *job_name = filename;
    if (strlen(filename) >= sizeof(extracted_name) ||
        (ufp && deneb_print_job_file_replace_extension(filename, ".gcode", extracted_name,
                                                       sizeof(extracted_name)) < 0)) {
        set_message_response(resp, 400, rename_message);
        goto done;
    }
    if (ufp)
        job_name = extracted_name;
    if (atomic_load(cancelled))
        goto done;

    if (deneb_print_job_file_upload_storage_plan(job_name, &upload->storage) < 0) {
        fprintf(stderr, "deneb-api: failed to prepare print spool path for %s: %s\n",
                job_name, strerror(errno));
        set_message_response(resp, 500, "Failed to prepare print storage");
        goto done;
    }
    if (!deneb_print_job_file_listed(upload->storage.filename)) {
        set_message_response(resp, 400, rename_message);
        goto done;
    }

    /* The private directory keeps publication atomic and bulk scratch off /tmp. */
#ifdef DENEB_IMAGE_STORAGE
    if (api_upload_spool_stage(upload) < 0) {
        set_message_response(resp, 503, "Print storage unavailable");
        goto done;
    }
    if (!ufp && !room_for_upload(upload, (size_t)file.length, resp))
        goto done;
#else
    char dir[] = DENEB_PRINT_JOB_SPOOL_DIR "/.upload-XXXXXX";
    if ((mkdir(DENEB_PRINT_JOB_SPOOL_DIR, 0755) < 0 && errno != EEXIST) || !mkdtemp(dir)) {
        fprintf(stderr, "deneb-api: failed to stage print file for %s: %s\n",
                upload->storage.dest_path, strerror(errno));
        set_message_response(resp, 500, "Failed to save file");
        goto done;
    }
    snprintf(upload->staged_directory, sizeof(upload->staged_directory), "%s", dir);
    snprintf(upload->staged_gcode, sizeof(upload->staged_gcode), "%s/job", dir);
#endif

    if (ufp) {
        /* The worker owns these bytes until join. Move the archive toward
         * offset zero using forward positioned reads before each write. */
        if (lseek(input, 0, SEEK_SET) < 0 ||
            copy_multipart_range(input, input, &file, cancelled) < 0 ||
            ftruncate(input, file.length) < 0) {
            set_message_response(resp, 500, "Failed to save file");
            goto done;
        }
        size_t model_size = deneb_print_job_file_ufp_model_size(upload_path);
        if (!model_size) {
            set_message_response(resp, 400, "Missing or unsupported UFP model size");
            goto done;
        }
#ifdef DENEB_IMAGE_STORAGE
        if (!room_for_upload(upload, model_size, resp))
            goto done;
#endif
        deneb_ufp_model_result_t extracted = deneb_print_job_file_extract_ufp_model_gcode(
            upload_path, upload->staged_gcode, model_size, cancelled);
        if (extracted == DENEB_UFP_MODEL_STORAGE_FAILED) {
            fprintf(stderr, "deneb-api: failed to stage extracted UFP for %s\n",
                    upload->storage.dest_path);
            set_message_response(resp, 500, "Failed to save file");
            goto done;
        }
        if (extracted != DENEB_UFP_MODEL_OK) {
            if (!atomic_load(cancelled))
                fprintf(stderr, "deneb-api: print upload rejected: failed to extract UFP model.gcode from %s\n",
                        filename);
            set_message_response(resp, 400, "Failed to extract UFP model.gcode");
            goto done;
        }
        if (!atomic_load(cancelled))
            prepare_upload_thumbnail(input, upload);
        upload->ufp_normalized = 1;
        fprintf(stderr, "deneb-api: normalized UFP upload to extracted G-code %s\n", job_name);
    } else if (write_upload_range(input, &file, upload->staged_gcode, cancelled) < 0) {
        fprintf(stderr, "deneb-api: failed to stage print file for %s: %s\n",
                upload->storage.dest_path, strerror(errno));
        set_message_response(resp, 500, "Failed to save file");
        goto done;
    }

    if (atomic_load(cancelled))
        goto done;
#ifdef DENEB_IMAGE_STORAGE
    /* Unrelated writers may have consumed blocks since the first check. */
    if (!room_for_upload(upload, 0, resp))
        goto done;
#endif
    /* Read only the worker's private staging file. Registration consumes this
     * snapshot, so it never has to reopen the published upload by name. */
    deneb_print_job_file_metadata_init(&upload->metadata);
    if (deneb_print_job_file_metadata_load(upload->staged_gcode, &upload->metadata) < 0) {
        set_message_response(resp, 503, "Failed to read staged print job");
        goto done;
    }
    if (deneb_print_job_file_check_build_volume(
            &upload->metadata, validation_message, sizeof(validation_message)) < 0) {
        fprintf(stderr,
                "deneb-api: print upload build-volume validation failed for %s: %s\n",
                job_name, validation_message[0] ? validation_message : "Invalid print job metadata");
        set_message_response(resp, 422,
                             validation_message[0] ? validation_message : "Invalid print job metadata");
        goto done;
    }

#ifdef DENEB_IMAGE_STORAGE
    /* Catch delayed media errors in the worker before publication. */
    int staged = open(upload->staged_gcode, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    int synced = staged >= 0 && fsync(staged) == 0;
    if (staged >= 0 && close(staged) < 0)
        synced = 0;
    if (!synced) {
        set_message_response(resp, 503, "Print storage unavailable");
        goto done;
    }
#endif
    result = 0;
done:
    if (input >= 0)
        close(input);
    return result;
}

void api_print_job_release_upload(const api_print_upload_t *upload)
{
    free(upload->preview);
    api_upload_spool_release(upload);
    if (upload->staged_thumbnail[0])
        unlink(upload->staged_thumbnail);
}

static upload_result_t cleanup_failed(http_response_t *resp)
{
    set_message_response(resp, 503, "Print file cleanup failed. Check storage.");
    return UPLOAD_RETRYABLE;
}

upload_result_t api_print_job_commit_upload(api_print_upload_t *upload,
                                  http_response_t *resp)
{
    const deneb_print_job_upload_storage_plan_t *storage = &upload->storage;
    if (upload->reprint) {
        if (!api_upload_spool_reprint_current(upload) ||
            !backend_zmq_print_start_allowed() || backend_zmq_has_active_job() ||
            deneb_pending_job_file_state_default() != DENEB_PENDING_JOB_ABSENT) {
            set_message_response(resp, 409, "Check printer and refresh saved files");
            return UPLOAD_RETRYABLE;
        }
    } else if (!upload->staged_gcode[0]) {
        set_message_response(resp, 500, "Failed to save file");
        return UPLOAD_RETRYABLE;
    }

    deneb_pending_job_upload_check_t pending_upload;
    if (deneb_pending_job_file_check_upload_default(storage->dest_path,
                                                    storage->filename,
                                                    &pending_upload) == 0 &&
        pending_upload.status != DENEB_PENDING_JOB_UPLOAD_CLEAR) {
        if (pending_upload.status == DENEB_PENDING_JOB_UPLOAD_DUPLICATE) {
            fprintf(stderr, "deneb-api: print upload deduped to existing pending job path=%s\n",
                    pending_upload.path);
            write_pending_job_response(resp, pending_upload.display_name, pending_upload.uuid, 200);
            return UPLOAD_ALREADY_QUEUED;
        }

        fprintf(stderr,
                "deneb-api: print upload rejected because another pending print exists: %s\n",
                pending_upload.path);
        set_message_response(resp, 409, "Another print job is already pending");
        return UPLOAD_RETRYABLE;
    }

    /* GET, upload replies and command dispatch must identify the same job.
     * A shared placeholder would let yesterday's client control today's job. */
    const char *uuid = upload->job_instance_uuid;
    char generated[37] = "";
    if (!deneb_print_is_job_uuid(uuid)) {
        int fd = open("/proc/sys/kernel/random/uuid", O_RDONLY | O_CLOEXEC);
        ssize_t n = fd < 0 ? -1 : read(fd, generated, sizeof(generated) - 1);
        if (fd >= 0)
            close(fd);
        if (n != 36 || !deneb_print_is_job_uuid(generated)) {
            set_message_response(resp, 503, "Cannot assign print job UUID");
            return UPLOAD_RETRYABLE;
        }
        uuid = generated;
    }

    upload_publish_result_t published = upload->reprint ? UPLOAD_PUBLISHED :
        api_upload_spool_publish(upload);
    if (published == UPLOAD_ROLLBACK_FAILED)
        return cleanup_failed(resp);
    if (published != UPLOAD_PUBLISHED) {
#ifdef DENEB_IMAGE_STORAGE
        set_message_response(resp, 503, "Print storage unavailable");
#else
        fprintf(stderr, "deneb-api: failed to save print file to %s\n", storage->dest_path);
        set_message_response(resp, 500, "Failed to save file");
#endif
        return UPLOAD_RETRYABLE;
    }
    fprintf(stderr, "deneb-api: print file at %s%s\n", storage->dest_path,
            upload->ufp_normalized ? " (extracted from UFP)" : "");
    fprintf(stderr, "deneb-api: registration request sent for %s (%s)\n",
            storage->filename, storage->dest_path);

    char validation_message[256] = "";
    int validation_status_code = 0;
    int result = register_native_print(upload,
                              upload->owner[0] ? upload->owner : NULL,
                              uuid,
                              upload->cloud_job_id[0] ? upload->cloud_job_id : NULL,
                              validation_message, sizeof(validation_message),
                              &validation_status_code);
    /* An accepted or ambiguous replacement retires the previous image
     * even if the sender reused its UUID or provided no thumbnail. */
    if (result == DENEB_COMMAND_UNCONFIRMED) {
        publish_preview(NULL);
        resp->status_code = 503;
        api_http_set_body_str(resp, "{\"outcome\":\"unknown\"}");
        return UPLOAD_UNCONFIRMED;
    }
    if (result < 0) {
        fprintf(stderr, "deneb-api: failed to register print natively for %s\n",
                storage->dest_path);
        if (!upload->reprint && api_upload_spool_rollback(upload) < 0)
            return cleanup_failed(resp);
        set_message_response(resp, validation_status_code > 0 ? validation_status_code : 503,
                             validation_message[0] ? validation_message : "Failed to start print");
        return UPLOAD_RETRYABLE;
    }
    if (upload->staged_thumbnail[0])
        (void)rename(upload->staged_thumbnail, DENEB_ACTIVE_THUMB_PATH);
    publish_preview(upload->preview);
    upload->preview = NULL;
    fprintf(stderr, "deneb-api: native registration accepted and print metadata prepared for %s\n",
            storage->filename);

    char buf[512];
    deneb_print_job_summary_format_queued_response(
        "Print job accepted", storage->filename, uuid, buf, sizeof(buf));
    api_http_set_body_str(resp, buf);
    resp->status_code = 201;
    return UPLOAD_REGISTERED;
}
