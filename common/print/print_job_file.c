/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "print_job_file.h"
#include "crc32.h"
#include "file_write.h"

#include "lodepng.h"
#include "print_state_rules.h"
#include "print_utf8.h"

#include <ctype.h>
#include <errno.h>
#include <float.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define DENEB_THUMB_RGB565_BYTES \
    (DENEB_THUMB_TARGET_SIZE * DENEB_THUMB_TARGET_SIZE * 2)
#define DENEB_UFP_THUMB_MAX_CANDIDATES 16
/* Bound optional preview discovery even when no entries qualify. */
#define DENEB_UFP_THUMB_MAX_RECORDS 256
#define DENEB_UFP_MEMBER_MAX 256
#define DENEB_UFP_THUMB_MAX_BYTES (2U * 1024U * 1024U)
/* Allow DEFLATE overhead for previews near the uncompressed size limit. */
#define DENEB_UFP_THUMB_MAX_COMPRESSED_BYTES (DENEB_UFP_THUMB_MAX_BYTES + 64U * 1024U)
/*
 * Include one filter byte per row and admit 1024 x 1024 RGBA. The pinned
 * LodePNG can reserve for a final 65,535-byte stored block before checking
 * max_output_size. It adds half the old capacity on growth, so even a
 * moving realloc keeps both scanline allocations below 10.2 MiB combined.
 * This bound is for the inflater's output buffers, separate from input and
 * decoder workspace. Recheck it when changing the inflater or this limit.
 */
#define DENEB_THUMB_MAX_SCANLINE_BYTES ((1024U * 4U + 1U) * 1024U)

typedef struct {
    char name[DENEB_UFP_MEMBER_MAX]; /* The end of a longer one, if cut */
    bool cut;
    uint16_t method;
    uint32_t crc;
    uint32_t compressed_size;
    uint32_t uncompressed_size;
    uint32_t local_header_offset;
} deneb_ufp_thumb_candidate_t;

typedef struct {
    unsigned width;
    unsigned height;
    unsigned bpp;
    size_t scanline_bytes;
} deneb_png_layout_t;

void deneb_print_job_file_metadata_init(deneb_print_job_file_metadata_t *meta)
{
    if (!meta)
        return;
    memset(meta, 0, sizeof(*meta));
}

void deneb_print_job_start_plan_init(deneb_print_job_start_plan_t *plan)
{
    if (!plan)
        return;
    memset(plan, 0, sizeof(*plan));
    plan->source = DENEB_PRINT_DEFAULT_JOB_SOURCE;
    plan->uuid = DENEB_PRINT_DEFAULT_JOB_UUID;
    plan->cloud_job_id = "";
}

void deneb_print_job_upload_storage_plan_init(
    deneb_print_job_upload_storage_plan_t *plan)
{
    if (!plan)
        return;
    memset(plan, 0, sizeof(*plan));
}

int deneb_print_job_start_plan_prepare(const char *path, const char *source,
                                       const char *uuid,
                                       const char *cloud_job_id,
                                       float bed_target,
                                       float nozzle_target,
                                       deneb_print_job_start_plan_t *plan)
{
    if (!plan || !path || !path[0]) {
        errno = EINVAL;
        return -1;
    }

    deneb_print_job_start_plan_init(plan);
    plan->path = path;
    plan->source = deneb_print_job_source_or_default(source);
    plan->uuid = deneb_print_job_uuid_or_default(uuid);
    plan->cloud_job_id = cloud_job_id ? cloud_job_id : "";
    plan->bed_target = bed_target;
    plan->nozzle_target = nozzle_target;
    return 0;
}

int deneb_print_job_start_plan_file(const char *path, const char *source,
                                    deneb_print_job_start_plan_t *plan)
{
    return deneb_print_job_start_plan_prepare(path, source, NULL, NULL, 0.0f,
                                             0.0f, plan);
}

static void record_defer(const char **defer_at, const char *match)
{
    if (defer_at && match && (!*defer_at || match < *defer_at))
        *defer_at = match;
}

static int metadata_extract_value_bounded(const char *buf,
                                          size_t search_limit,
                                          const char *key,
                                          char *out,
                                          size_t out_sz,
                                          int at_end,
                                          const char **defer_at)
{
    const char *match;
    const char *p;
    size_t i = 0;

    if (!buf || !key || !out || out_sz == 0)
        return -1;

    match = strstr(buf, key);
    if (!match || (size_t)(match - buf) >= search_limit)
        return -1;
    out[0] = '\0';
    p = match + strlen(key);
    while (*p && (*p == ' ' || *p == '\t' || *p == ':' || *p == '=' ||
                  *p == '"' || *p == '\''))
        p++;
    if (!at_end && *p == '\0') {
        record_defer(defer_at, match);
        return -1;
    }
    while (*p && *p != '"' && *p != '\'' && *p != ',' && *p != ';' &&
           *p != '\r' && *p != '\n' && !isspace((unsigned char)*p) &&
           i < out_sz - 1) {
        out[i++] = *p++;
    }
    if (!at_end && *p == '\0' && i < out_sz - 1) {
        out[0] = '\0';
        record_defer(defer_at, match);
        return -1;
    }
    out[i] = '\0';
    return i > 0 ? 0 : -1;
}

/* A nozzle requirement must never match the installed size just because
 * its last digit did not fit. Read one extra byte to distinguish a full
 * field from a prefix, and leave room for " mm" in the conflict label. */
static int metadata_extract_nozzle(const char *buf, size_t limit, const char *key,
                                   deneb_print_job_file_metadata_t *meta,
                                   int at_eof, int at_stop, const char **defer_at)
{
    char token[sizeof(meta->nozzle_size) + 1];
    const char *partial = NULL;
    if (metadata_extract_value_bounded(buf, limit, key, token, sizeof(token),
                                       at_eof, &partial)) {
        if (!partial)
            return -1;
        if (!at_stop) {
            record_defer(defer_at, partial);
            return -1;
        }
        /* A token crossing the scan limit is unknown, not absent. */
        memcpy(meta->nozzle_size, "...", sizeof("..."));
        return 0;
    }
    size_t len = strlen(token);
    if (len < sizeof(meta->nozzle_size)) {
        memcpy(meta->nozzle_size, token, len + 1);
        return 0;
    }
    size_t prefix = sizeof(meta->nozzle_size) - sizeof("... mm");
    while (prefix && ((unsigned char)token[prefix] & 0xc0) == 0x80)
        --prefix;
    memcpy(meta->nozzle_size, token, prefix);
    memcpy(meta->nozzle_size + prefix, "...", sizeof("..."));
    return 0;
}

int deneb_print_job_file_metadata_extract_value(const char *buf,
                                                const char *key,
                                                char *out,
                                                size_t out_sz)
{
    if (!buf)
        return -1;
    return metadata_extract_value_bounded(buf, strlen(buf), key, out, out_sz,
                                          1, NULL);
}

static int metadata_extract_positive_int(const char *buf,
                                         size_t search_limit,
                                         const char *key,
                                         int *out,
                                         int at_end,
                                         const char **defer_at)
{
    const char *p;
    size_t key_len;

    if (!buf || !key || !out)
        return -1;

    key_len = strlen(key);
    for (p = strstr(buf, key); p && (size_t)(p - buf) < search_limit;
         p = strstr(p + 1, key)) {
        const char *v = p + key_len;
        long value = 0;
        int digits = 0;

        if (*v && *v != ' ' && *v != '\t' && *v != ':' && *v != '=' &&
            *v != '"' && *v != '\'')
            continue;
        while (*v && (*v == ' ' || *v == '\t' || *v == ':' ||
                      *v == '=' || *v == '"' || *v == '\''))
            v++;
        if (!at_end && *v == '\0') {
            record_defer(defer_at, p);
            return -1;
        }
        while (*v >= '0' && *v <= '9') {
            value = value * 10 + (*v - '0');
            if (value > 2147483647L)
                return -1;
            v++;
            digits++;
        }
        if (!at_end && *v == '\0') {
            record_defer(defer_at, p);
            return -1;
        }
        if (digits > 0) {
            *out = (int)value;
            return 0;
        }
    }
    return -1;
}

static int is_incomplete_float_suffix(const char *s)
{
    if (*s == '\0')
        return 1;
    if (*s == 'e' || *s == 'E' || *s == 'p' || *s == 'P') {
        if (s[1] == '\0')
            return 1;
        if ((s[1] == '+' || s[1] == '-') && s[2] == '\0')
            return 1;
    }
    if ((*s == 'x' || *s == 'X') && s[1] == '\0')
        return 1;
    return 0;
}

static int metadata_extract_float(const char *buf, size_t search_limit,
                                  const char *key, float *out,
                                  int at_end, const char **defer_at)
{
    const char *p;
    size_t key_len;

    if (!buf || !key || !out)
        return -1;

    key_len = strlen(key);
    for (p = strstr(buf, key); p && (size_t)(p - buf) < search_limit;
         p = strstr(p + 1, key)) {
        const char *v = p + key_len;
        float value;
        int consumed = 0;

        if (*v && *v != ' ' && *v != '\t' && *v != ':' && *v != '=' &&
            *v != '"' && *v != '\'' && *v != '-' && *v != '+')
            continue;
        while (*v && (*v == ' ' || *v == '\t' || *v == ':' ||
                      *v == '=' || *v == '"' || *v == '\''))
            v++;
        if (!at_end && *v == '\0') {
            record_defer(defer_at, p);
            return -1;
        }
        if (sscanf(v, "%f%n", &value, &consumed) == 1) {
            if (!at_end && is_incomplete_float_suffix(v + consumed)) {
                record_defer(defer_at, p);
                return -1;
            }
            *out = value;
            return 0;
        }
        if (!at_end && v[strcspn(v, " \t\r\n,;'\"")] == '\0') {
            record_defer(defer_at, p);
            return -1;
        }
        return 1;
    }
    return -1;
}

/* Keep the offset private and the blocking read a cancellation point. */
static ssize_t read_at(int fd, off_t offset, void *buf, size_t size)
{
    size_t done = 0;
    while (done < size) {
        ssize_t n = pread(fd, (unsigned char *)buf + done, size - done, offset + (off_t)done);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            return -1;
        if (!n)
            break;
        done += (size_t)n;
    }
    return (ssize_t)done;
}

/* PrusaSlicer and OrcaSlicer omit some zero components. Require a whole
 * line of descending units, with each component in its usual range. */
static int slicer_seconds(const char *p)
{
    int previous = INT_MAX, total = 0;
    for (;;) {
        if (*p < '0' || *p > '9')
            return 0;
        char *end;
        long value = strtol(p, &end, 10);
        int unit = *end == 'd' ? 86400 : *end == 'h' ? 3600 :
                   *end == 'm' ? 60 : *end == 's' ? 1 : 0;
        if (!unit || unit >= previous || value > (INT_MAX - total) / unit ||
            (unit == 3600 && value >= 24) || (unit <= 60 && value >= 60))
            return 0;
        previous = unit;
        total += (int)value * unit;
        p = end + 1;
        if (*p != ' ')
            break;
        p++;
    }
    return *p == '\n' || (*p == '\r' && p[1] == '\n') ? total : 0;
}

/* Only the optional duration may come from outside the review window.
 * Reuse the header buffer, retaining enough for one split estimate. */
static int slicer_estimate(int fd, char *buf, size_t chunk, off_t size)
{
    static const char key[] = "\n; estimated printing time (normal mode) = ";
    off_t start = size > 32768 ? size - 32768 : 0;
    /* Only byte zero is known to start a line without a preceding LF. */
    size_t carry = start ? 0 : 1;
    buf[0] = '\n';
    while (start < size) {
        size_t n = chunk - carry;
        if (size - start < (off_t)n)
            n = (size_t)(size - start);
        if (read_at(fd, start, buf + carry, n) != (ssize_t)n ||
            memchr(buf + carry, '\0', n))
            return 0;
        size_t len = carry + n;
        buf[len] = '\0';
        const char *match = strstr(buf, key);
        if (match && strchr(match + 1, '\n'))
            return slicer_seconds(match + sizeof(key) - 1);
        start += (off_t)n;
        carry = len < 96 ? len : 96;
        memmove(buf, buf + len - carry, carry);
    }
    return 0;
}

static int read_metadata(int fd, deneb_print_job_file_metadata_t *meta,
                         bool with_estimate)
{
    enum {
        META_MAX_SCAN_BYTES = DENEB_METADATA_SCAN_LIMIT,
        META_CHUNK_BYTES = 4096,
        META_OVERLAP_BYTES = 256
    };
    /* Cura writes the first set for this printer. */
    static const char *const bound_keys[2][6] = {
        {"PRINT.SIZE.MIN.X", "PRINT.SIZE.MIN.Y", "PRINT.SIZE.MIN.Z",
         "PRINT.SIZE.MAX.X", "PRINT.SIZE.MAX.Y", "PRINT.SIZE.MAX.Z"},
        {"PRINT.MIN.X", "PRINT.MIN.Y", "PRINT.MIN.Z",
         "PRINT.MAX.X", "PRINT.MAX.Y", "PRINT.MAX.Z"}
    };
    union {
        char bytes[META_CHUNK_BYTES + 1];
        struct stat st;
    } scratch;
    char *buf = scratch.bytes;
    size_t carry = 0;
    size_t total_read = 0;
    int found = 0;
    int have_material_guid = 0;
    int have_material_fallback = 0;
    int have_print_core_id = 0;
    int have_nozzle_size = 0;
    int have_nozzle_fallback = 0;
    int have_print_time = 0;
    int have_time_fallback = 0;
    unsigned bounds_seen_mask = 0;
    unsigned bounds_field_mask = 0;
    int bounds_invalid = 0;
    float bounds[6] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};

    if (fd < 0 || !meta)
        return -1;

    have_material_fallback = meta->material_guid[0] != '\0';
    have_nozzle_fallback = meta->nozzle_size[0] != '\0';

    while (total_read < META_MAX_SCAN_BYTES) {
        size_t want = META_CHUNK_BYTES - carry;
        size_t remaining = META_MAX_SCAN_BYTES - total_read;
        if (want > remaining)
            want = remaining;

        ssize_t count = read_at(fd, total_read, buf + carry, want);
        if (count < 0)
            return -1;
        size_t got = (size_t)count;
        total_read += got;
        size_t len = carry + got;
        if (len == 0)
            break;
        buf[len] = '\0';

        int has_nul = memchr(buf + carry, '\0', got) != NULL;
        if (has_nul)
            with_estimate = false;
        int at_eof = (got < want) || has_nul;
        if (!at_eof && total_read >= META_MAX_SCAN_BYTES) {
            unsigned char peek;
            ssize_t n = read_at(fd, total_read, &peek, 1);
            if (n < 0)
                return -1;
            if (!n || peek == '\0' || peek == ',' || peek == ';' ||
                peek == '"' || peek == '\'' || isspace((unsigned char)peek))
                at_eof = 1;
        }
        int at_stop = at_eof || (total_read >= META_MAX_SCAN_BYTES);
        size_t search_limit = at_stop
            ? len
            : (len > META_OVERLAP_BYTES ? len - META_OVERLAP_BYTES : 0);
        const char *defer_at = NULL;

        if (search_limit > 0) {
            char tmp_guid[sizeof(meta->material_guid)];

            if (!have_material_guid &&
                metadata_extract_value_bounded(
                    buf, search_limit, "material_guid", tmp_guid,
                    sizeof(tmp_guid), at_eof, &defer_at) == 0) {
                memcpy(meta->material_guid, tmp_guid, sizeof(tmp_guid));
                have_material_guid = 1;
                found = 1;
            }
            if (!have_material_guid && !have_material_fallback &&
                metadata_extract_value_bounded(
                    buf, search_limit, "EXTRUDER_TRAIN.0.MATERIAL.GUID",
                    tmp_guid, sizeof(tmp_guid), at_eof, &defer_at) == 0) {
                memcpy(meta->material_guid, tmp_guid, sizeof(tmp_guid));
                have_material_fallback = 1;
                found = 1;
            }
            if (!have_print_core_id &&
                metadata_extract_nozzle(buf, search_limit, "print_core_id", meta,
                                        at_eof, at_stop, &defer_at) == 0) {
                have_print_core_id = 1;
                found = 1;
            }
            if (!have_print_core_id && !have_nozzle_size &&
                metadata_extract_nozzle(buf, search_limit, "nozzle_size", meta,
                                        at_eof, at_stop, &defer_at) == 0) {
                have_nozzle_size = 1;
                found = 1;
            }
            if (!have_print_core_id && !have_nozzle_size &&
                !have_nozzle_fallback &&
                metadata_extract_nozzle(buf, search_limit, "EXTRUDER_TRAIN.0.NOZZLE.DIAMETER",
                                        meta, at_eof, at_stop, &defer_at) == 0) {
                have_nozzle_fallback = 1;
                found = 1;
            }
            if (!have_print_time &&
                metadata_extract_positive_int(
                    buf, search_limit, "PRINT.TIME",
                    &meta->print_time_seconds, at_eof, &defer_at) == 0) {
                have_print_time = 1;
                found = 1;
            }
            if (!have_print_time && !have_time_fallback &&
                metadata_extract_positive_int(
                    buf, search_limit, "TIME",
                    &meta->print_time_seconds, at_eof, &defer_at) == 0) {
                have_time_fallback = 1;
                found = 1;
            }
            for (unsigned i = 0; i < 6; i++) {
                if (bounds_seen_mask & (1u << i))
                    continue;
                const char *bound_defer = NULL;
                int rc = metadata_extract_float(buf, search_limit,
                                                bound_keys[0][i], &bounds[i],
                                                at_eof, &bound_defer);
                if (rc < 0 && !bound_defer)
                    rc = metadata_extract_float(buf, search_limit,
                                                bound_keys[1][i], &bounds[i],
                                                at_eof, &bound_defer);
                if (rc == 0) {
                    bounds_seen_mask |= (1u << i);
                    bounds_field_mask |= (1u << i);
                } else if (rc > 0) {
                    bounds_seen_mask |= (1u << i);
                    bounds_invalid = 1;
                } else if (bound_defer) {
                    size_t needed = (size_t)((buf + len) - bound_defer);
                    if (at_stop || needed > META_CHUNK_BYTES / 2) {
                        /* Fail closed rather than accepting a truncated bound
                         * at the scan limit or discarding one past carry cap. */
                        bounds_seen_mask |= (1u << i);
                        bounds_invalid = 1;
                    } else {
                        record_defer(&defer_at, bound_defer);
                    }
                }
            }
        }

        if (at_stop ||
            (have_material_guid && have_print_core_id &&
             have_print_time && bounds_seen_mask == 0x3fu))
            break;

        size_t next_carry = len > META_OVERLAP_BYTES ? META_OVERLAP_BYTES : len;
        if (defer_at) {
            size_t needed = (size_t)((buf + len) - defer_at);
            if (needed > META_CHUNK_BYTES / 2)
                needed = META_CHUNK_BYTES / 2;
            if (needed > next_carry)
                next_carry = needed;
        }
        carry = next_carry;
        memmove(buf, buf + len - carry, carry);
    }

    if (bounds_field_mask != 0 || bounds_invalid) {
        meta->has_bounds = 1;
        meta->bounds_invalid = bounds_invalid;
        meta->bounds_field_mask = bounds_field_mask;
        meta->min_x = bounds[0];
        meta->min_y = bounds[1];
        meta->min_z = bounds[2];
        meta->max_x = bounds[3];
        meta->max_y = bounds[4];
        meta->max_z = bounds[5];
        found = 1;
    }

    if (with_estimate && !have_print_time && !have_time_fallback &&
        !fstat(fd, &scratch.st) && S_ISREG(scratch.st.st_mode)) {
        int seconds = slicer_estimate(fd, buf, META_CHUNK_BYTES, scratch.st.st_size);
        if (seconds > 0) {
            meta->print_time_seconds = seconds;
            found = 1;
        }
    }
    return found ? 0 : 1;
}

int deneb_print_job_file_metadata_load(const char *path,
                                       deneb_print_job_file_metadata_t *meta)
{
    if (!path || !meta)
        return -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    int result = read_metadata(fd, meta, false);
    return close(fd) ? -1 : result;
}

int deneb_print_job_file_metadata_fd(int fd, deneb_print_job_file_metadata_t *meta)
{
    return read_metadata(fd, meta, true);
}

int deneb_print_job_file_has_extension(const char *name, const char *extension)
{
    size_t name_len;
    size_t extension_len;

    if (!name || !extension)
        return 0;
    name_len = strlen(name);
    extension_len = strlen(extension);
    return name_len >= extension_len &&
           strcasecmp(name + name_len - extension_len, extension) == 0;
}

int deneb_print_job_file_replace_extension(const char *name,
                                           const char *extension,
                                           char *out,
                                           size_t out_sz)
{
    const char *dot;
    size_t base_len;
    int written;

    if (!name || !*name || !extension || !out || out_sz == 0) {
        errno = EINVAL;
        return -1;
    }

    dot = strrchr(name, '.');
    base_len = dot ? (size_t)(dot - name) : strlen(name);
    if (base_len == 0 || base_len >= out_sz ||
        strlen(extension) >= out_sz - base_len) {
        errno = ENAMETOOLONG;
        out[0] = '\0';
        return -1;
    }

    memcpy(out, name, base_len);
    out[base_len] = '\0';
    written = snprintf(out + base_len, out_sz - base_len, "%s", extension);
    if (written < 0 || (size_t)written >= out_sz - base_len) {
        errno = ENAMETOOLONG;
        out[0] = '\0';
        return -1;
    }
    return 0;
}

static deneb_ufp_model_result_t drain_ufp_model(int reader, int output,
                                               size_t remaining,
                                               const atomic_bool *cancelled)
{
    char buf[8192];
    struct pollfd ready = { .fd = reader, .events = POLLIN };

    while (!atomic_load(cancelled)) {
        int rc = poll(&ready, 1, 20);
        if (rc == 0 || (rc < 0 && errno == EINTR))
            continue;
        if (rc < 0)
            return DENEB_UFP_MODEL_EXTRACT_FAILED;
        ssize_t n = read(reader, buf, sizeof(buf));
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return n == 0 && remaining == 0 ? DENEB_UFP_MODEL_OK : DENEB_UFP_MODEL_EXTRACT_FAILED;
        /* Neither an inaccurate directory nor duplicate member output may
         * consume space beyond the preflighted model size. */
        if ((size_t)n > remaining)
            return DENEB_UFP_MODEL_EXTRACT_FAILED;
        remaining -= (size_t)n;

        for (ssize_t done = 0; done < n;) {
            ssize_t written = write(output, buf + done, (size_t)(n - done));
            if (written < 0 && errno == EINTR)
                continue;
            if (written <= 0)
                return DENEB_UFP_MODEL_STORAGE_FAILED;
            done += written;
        }
    }
    errno = ECANCELED;
    return DENEB_UFP_MODEL_EXTRACT_FAILED;
}

static int spawn_ufp_extractor(const char *ufp_path, const char *member, int writer,
                               pid_t *pid)
{
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attrs;
    int rc = posix_spawn_file_actions_init(&actions);
    if (rc != 0)
        return rc;
    /* Resolve the parent's private upload while its close-on-exec
     * descriptor is still available. Give unzip only a read-only view. */
    rc = posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, ufp_path, O_RDONLY, 0);
    if (rc == 0)
        rc = posix_spawn_file_actions_adddup2(&actions, writer, STDOUT_FILENO);
    if (rc == 0)
        rc = posix_spawnattr_init(&attrs);
    if (rc == 0) {
        rc = posix_spawnattr_setflags(&attrs, POSIX_SPAWN_SETPGROUP);
        if (rc == 0)
            rc = posix_spawnattr_setpgroup(&attrs, 0);
        char *argv[] = { "unzip", "-p", "/proc/self/fd/0", (char *)member, NULL };
        if (rc == 0)
            rc = posix_spawnp(pid, argv[0], &actions, &attrs, argv, environ);
        posix_spawnattr_destroy(&attrs);
    }
    posix_spawn_file_actions_destroy(&actions);
    return rc;
}

static deneb_ufp_model_result_t extract_ufp_member(const char *ufp_path, const char *member,
                                                   const char *gcode_path,
                                                   size_t model_size,
                                                   const atomic_bool *cancelled)
{
    if (atomic_load(cancelled)) {
        errno = ECANCELED;
        return DENEB_UFP_MODEL_EXTRACT_FAILED;
    }

    int stream[2];
    if (pipe2(stream, O_CLOEXEC) < 0)
        return DENEB_UFP_MODEL_EXTRACT_FAILED;
    int output = open(gcode_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    pid_t pid;
    int rc = output < 0 ? errno : spawn_ufp_extractor(ufp_path, member, stream[1], &pid);
    close(stream[1]);

    /* Observe staging writes here. Some unzip versions exit successfully even
     * after writing only part of a member to redirected stdout. */
    deneb_ufp_model_result_t result = DENEB_UFP_MODEL_STORAGE_FAILED;
    if (output >= 0)
        result = rc == 0 ? drain_ufp_model(stream[0], output, model_size, cancelled)
                         : DENEB_UFP_MODEL_EXTRACT_FAILED;
    close(stream[0]);
    if (output >= 0 && close(output) < 0)
        result = DENEB_UFP_MODEL_STORAGE_FAILED;

    /* The worker owns this process group until the child has been reaped. */
    if (rc == 0) {
        const struct timespec delay = { .tv_nsec = 20000000L };
        for (;;) {
            if (result != DENEB_UFP_MODEL_OK || atomic_load(cancelled)) {
                kill(-pid, SIGKILL);
                while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
                break;
            }
            int status;
            pid_t exited = waitpid(pid, &status, WNOHANG);
            if (exited == pid) {
                if (WIFEXITED(status) && WEXITSTATUS(status) == 0)
                    return DENEB_UFP_MODEL_OK;
                break;
            }
            if (exited < 0 && errno != EINTR)
                break;
            nanosleep(&delay, NULL);
        }
    }
    if (output >= 0)
        unlink(gcode_path);
    if (atomic_load(cancelled))
        errno = ECANCELED;
    return result == DENEB_UFP_MODEL_OK ? DENEB_UFP_MODEL_EXTRACT_FAILED : result;
}

static int contains_ci(const char *haystack, const char *needle)
{
    size_t needle_len;

    if (!haystack || !needle)
        return 0;

    needle_len = strlen(needle);
    if (needle_len == 0)
        return 1;

    for (; *haystack; haystack++) {
        size_t i;

        for (i = 0; i < needle_len; i++) {
            unsigned char a = (unsigned char)haystack[i];
            unsigned char b = (unsigned char)needle[i];

            if (!a || tolower(a) != tolower(b))
                break;
        }
        if (i == needle_len)
            return 1;
    }
    return 0;
}

static uint16_t read_le16(const unsigned char *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t read_le32(const unsigned char *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t read_be32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int read_png_ihdr(const unsigned char *chunk, deneb_png_layout_t *layout)
{
    uint32_t width = read_be32(chunk);
    uint32_t height = read_be32(chunk + 4);
    unsigned color_type = chunk[9];
    unsigned bpp;
    size_t row_bytes;

    if (width == 0 || height == 0 || width > 4096U || height > 4096U ||
        chunk[8] != 8U || (color_type != 2U && color_type != 6U) ||
        chunk[10] != 0U || chunk[11] != 0U || chunk[12] != 0U)
        return -1;

    bpp = color_type == 6U ? 4U : 3U;
    row_bytes = (size_t)width * bpp + 1U;
    if (height > DENEB_THUMB_MAX_SCANLINE_BYTES / row_bytes)
        return -1;

    layout->width = width;
    layout->height = height;
    layout->bpp = bpp;
    layout->scanline_bytes = row_bytes * height;
    return 0;
}

static int read_png_layout(const unsigned char *data, size_t size,
                           deneb_png_layout_t *layout)
{
    static const unsigned char png_sig[8] =
        {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};

    if (size < 33 || memcmp(data, png_sig, sizeof(png_sig)) != 0 ||
        read_be32(data + 8) != 13U || memcmp(data + 12, "IHDR", 4) != 0)
        return -1;

    return read_png_ihdr(data + 16, layout);
}

static unsigned thumbnail_score(int width, int height)
{
    int dw = width - DENEB_THUMB_TARGET_SIZE;
    int dh = height - DENEB_THUMB_TARGET_SIZE;

    if (dw < 0)
        dw = -dw;
    if (dh < 0)
        dh = -dh;
    return (unsigned)dw + (unsigned)dh;
}

/* One rule for UFP and G-code previews: keep the valid PNG closest to
 * 116 x 116, the first one on a tie. Takes ownership of data. Returns
 * true once an exact size is kept, so the caller can stop looking. */
typedef struct {
    unsigned char *data;
    size_t size;
    unsigned score;
} deneb_thumb_best_t;

static bool thumb_offer(deneb_thumb_best_t *best, unsigned char *data, size_t size)
{
    deneb_png_layout_t layout;
    if (!data || read_png_layout(data, size, &layout) != 0) {
        free(data);
        return false;
    }
    unsigned score = thumbnail_score((int)layout.width, (int)layout.height);
    if (best->data && score >= best->score) {
        free(data);
        return false;
    }
    free(best->data);
    best->data = data;
    best->size = size;
    best->score = score;
    return score == 0U;
}

static int inflate_zip_deflate(const unsigned char *compressed,
                               size_t compressed_size,
                               size_t uncompressed_size,
                               unsigned char **out,
                               size_t *out_size)
{
    LodePNGDecompressSettings settings;
    unsigned char *buf = NULL;
    size_t inflated_size = 0;
    unsigned error;

    if (!compressed || compressed_size == 0 || uncompressed_size == 0 ||
        uncompressed_size > DENEB_UFP_THUMB_MAX_BYTES || !out || !out_size)
        return -1;

    lodepng_decompress_settings_init(&settings);
    settings.max_output_size = uncompressed_size;

    error = lodepng_inflate(&buf, &inflated_size, compressed,
                            compressed_size, &settings);
    if (error || inflated_size != uncompressed_size) {
        free(buf);
        return -1;
    }

    *out = buf;
    *out_size = inflated_size;
    return 0;
}

static int read_file_at(int fd, off_t offset, void *buf, size_t size)
{
    return read_at(fd, offset, buf, size) == (ssize_t)size ? 0 : -1;
}

/* The admission worker can be cancelled inside any archive read. */
static int read_allocated(int fd, off_t offset, void *buf, size_t size)
{
    int rc;
    pthread_cleanup_push(free, buf);
    rc = read_file_at(fd, offset, buf, size);
    pthread_cleanup_pop(0);
    return rc;
}

static int scan_eocd(const unsigned char *buf, size_t size, uint32_t *cd_offset)
{
    if (size < 22)
        return -1;
    for (size_t i = size - 22;; i--) {
        if (buf[i] == 0x50 && buf[i + 1] == 0x4b &&
            buf[i + 2] == 0x05 && buf[i + 3] == 0x06) {
            *cd_offset = read_le32(buf + i + 16);
            return 0;
        }
        if (i == 0)
            break;
    }
    return -1;
}

static int find_zip_central_directory(int fd, uint32_t *cd_offset)
{
    unsigned char small_tail[512];
    struct stat info;
    size_t tail_size;
    unsigned char *tail;
    int found = -1;

    if (!cd_offset || fstat(fd, &info) || info.st_size < 22)
        return -1;
    off_t file_size = info.st_size;

    /* Most ZIP/UFP archives have no trailing comment; avoid malloc(66000). */
    tail_size = (size_t)(file_size < (long)sizeof(small_tail) ? file_size : (long)sizeof(small_tail));
    if (!read_file_at(fd, file_size - (off_t)tail_size, small_tail, tail_size) &&
        scan_eocd(small_tail, tail_size, cd_offset) == 0)
        return 0;
    if (file_size <= (long)sizeof(small_tail))
        return -1;

    tail_size = (size_t)(file_size < 66000 ? file_size : 66000);
    tail = malloc(tail_size);
    if (!tail)
        return -1;

    if (!read_allocated(fd, file_size - (off_t)tail_size, tail, tail_size))
        found = scan_eocd(tail, tail_size, cd_offset);

    free(tail);
    return found;
}

size_t deneb_print_job_file_ufp_model_size(const char *ufp_path)
{
    int file = ufp_path ? open(ufp_path, O_RDONLY | O_CLOEXEC) : -1;
    if (file < 0)
        return 0;
    uint32_t offset;
    size_t result = 0;
    if (find_zip_central_directory(file, &offset) < 0)
        goto done;
    /* A classic ZIP has a 16-bit entry count. The model can occur after
     * the shorter optional thumbnail search window. */
    for (unsigned i = 0; i < UINT16_MAX; i++) {
        unsigned char hdr[46];
        if (offset > INT32_MAX - sizeof(hdr) ||
            read_file_at(file, offset, hdr, sizeof(hdr)) < 0 ||
            read_le32(hdr) != 0x02014b50U)
            break;
        offset += sizeof(hdr);
        uint16_t len = read_le16(hdr + 28);
        const char model[] = "/3D/model.gcode";
        char name[sizeof(model) - 1];
        if ((len == sizeof(name) || len == sizeof(name) - 1) &&
            read_file_at(file, offset, name, len) == 0 &&
            !memcmp(name, model + (sizeof(name) - len), len)) {
            uint32_t declared = read_le32(hdr + 24);
            if (declared <= INT32_MAX)
                result = declared;
            break;
        }
        offset += len + read_le16(hdr + 30) + read_le16(hdr + 32);
    }
done:
    close(file);
    return result;
}

static bool ufp_thumbnail_sizes_valid(uint16_t method, uint32_t compressed_size,
                                      uint32_t uncompressed_size)
{
    return compressed_size > 0 &&
           compressed_size <= DENEB_UFP_THUMB_MAX_COMPRESSED_BYTES &&
           uncompressed_size > 0 &&
           uncompressed_size <= DENEB_UFP_THUMB_MAX_BYTES &&
           (method != 0 || compressed_size == uncompressed_size);
}

static bool zip_member_readable(const deneb_ufp_thumb_candidate_t *member)
{
    return (member->method == 0 || member->method == 8) &&
           ufp_thumbnail_sizes_valid(member->method, member->compressed_size,
                                     member->uncompressed_size);
}

/* Read the directory entry at *offset and step past it. Returns 1 for an entry,
 * 0 at the end of the directory and -1 for a damaged one. */
static int next_zip_member(int fd, uint32_t *offset, deneb_ufp_thumb_candidate_t *member)
{
    unsigned char hdr[46];
    ssize_t n = read_at(fd, *offset, hdr, sizeof(hdr));
    if (n >= 4 && read_le32(hdr) == 0x06054b50U)
        return 0;
    if (n != (ssize_t)sizeof(hdr) || read_le32(hdr) != 0x02014b50U)
        return -1;
    member->method = read_le16(hdr + 10);
    member->crc = read_le32(hdr + 16);
    member->compressed_size = read_le32(hdr + 20);
    member->uncompressed_size = read_le32(hdr + 24);
    member->local_header_offset = read_le32(hdr + 42);
    uint16_t name_len = read_le16(hdr + 28);
    uint32_t size = 46U + name_len + read_le16(hdr + 30) + read_le16(hdr + 32);
    if (size > UINT32_MAX - *offset)
        return -1;
    size_t kept = name_len < sizeof(member->name) ? name_len : sizeof(member->name) - 1;
    if (read_file_at(fd, (off_t)*offset + 46 + (off_t)(name_len - kept), member->name, kept) < 0)
        return -1;
    member->name[kept] = '\0';
    member->cut = kept < name_len;
    *offset += size;
    return 1;
}

static size_t list_ufp_thumbnail_members_file(
    int fd,
    deneb_ufp_thumb_candidate_t candidates[],
    size_t max_candidates)
{
    uint32_t offset;
    size_t count = 0;

    if (fd < 0 || !candidates || max_candidates == 0)
        return 0;

    if (find_zip_central_directory(fd, &offset) < 0)
        return 0;

    for (size_t scanned = 0;
         scanned < DENEB_UFP_THUMB_MAX_RECORDS && count < max_candidates;
         scanned++) {
        deneb_ufp_thumb_candidate_t *member = &candidates[count];
        if (next_zip_member(fd, &offset, member) != 1)
            break;
        if (zip_member_readable(member) && !member->cut &&
            deneb_print_job_file_has_extension(member->name, ".png") &&
            contains_ci(member->name, "thumbnail"))
            count++;
    }

    return count;
}

static int extract_zip_candidate_file(int fd,
                                      const deneb_ufp_thumb_candidate_t *candidate,
                                      unsigned char **out,
                                      size_t *out_size)
{
    unsigned char local[30];
    uint16_t name_len;
    uint16_t extra_len;
    uint32_t data_offset;
    unsigned char *compressed;
    unsigned char *inflated = NULL;
    size_t inflated_size = 0;
    int rc = -1;

    if (fd < 0 || !candidate || !out || !out_size)
        return -1;

    const uint32_t compressed_size = candidate->compressed_size;
    *out = NULL;
    *out_size = 0;

    if (read_file_at(fd, candidate->local_header_offset, local,
                     sizeof(local)) < 0 ||
        read_le32(local) != 0x04034b50U)
        goto done;

    name_len = read_le16(local + 26);
    extra_len = read_le16(local + 28);
    data_offset = candidate->local_header_offset + 30U + name_len +
                  extra_len;
    if (compressed_size > DENEB_UFP_THUMB_MAX_COMPRESSED_BYTES)
        goto done;
    compressed = malloc(compressed_size);
    if (!compressed)
        goto done;

    if (read_allocated(fd, data_offset, compressed, compressed_size) < 0) {
        free(compressed);
        goto done;
    }

    if (candidate->method == 0) {
        inflated = compressed;
        inflated_size = compressed_size;
        compressed = NULL;
    } else {
        if (inflate_zip_deflate(compressed, compressed_size,
                                candidate->uncompressed_size, &inflated,
                                &inflated_size) != 0) {
            free(compressed);
            goto done;
        }
        free(compressed);
    }

    *out = inflated;
    *out_size = inflated_size;
    inflated = NULL;
    rc = 0;

done:
    free(inflated);
    return rc;
}

int deneb_print_job_file_read_archive(int fd, const char *extension, size_t max_size,
                                      unsigned *entries, deneb_archive_member_cb take,
                                      void *context)
{
    uint32_t offset;
    if (find_zip_central_directory(fd, &offset) < 0)
        return -1;
    for (;;) {
        deneb_ufp_thumb_candidate_t member;
        int next = next_zip_member(fd, &offset, &member);
        if (next != 1)
            return next;
        if (!*entries)
            return -1;
        --*entries;
        if (!deneb_print_job_file_has_extension(member.name, extension))
            continue;
        unsigned char *data = NULL;
        size_t size = 0;
        if (zip_member_readable(&member) && member.uncompressed_size <= max_size)
            extract_zip_candidate_file(fd, &member, &data, &size);
        bool intact = data && deneb_crc32(data, size) == member.crc;
        take(context, intact ? data : NULL, intact ? size : 0);
        free(data);
    }
}

static int write_all_bytes(const char *path, const unsigned char *data,
                           size_t size)
{
    FILE *f;
    size_t written;

    if (!path || !data)
        return -1;

    f = deneb_fopen_write(path, 0644);
    if (!f)
        return -1;
    written = fwrite(data, 1, size, f);
    fclose(f);
    return written == size ? 0 : -1;
}

static unsigned short rgb_to_rgb565(unsigned char r, unsigned char g,
                                    unsigned char b)
{
    return (unsigned short)(((unsigned short)(r & 0xf8) << 8) |
                            ((unsigned short)(g & 0xfc) << 3) |
                            ((unsigned short)b >> 3));
}

static void write_rgb565_pixel(unsigned char *buf, size_t pixel,
                               unsigned short color)
{
    buf[pixel * 2U] = (unsigned char)(color & 0xffU);
    buf[pixel * 2U + 1U] = (unsigned char)((color >> 8) & 0xffU);
}

static int paeth_predictor(int a, int b, int c)
{
    int p = a + b - c;
    int pa = p > a ? p - a : a - p;
    int pb = p > b ? p - b : b - p;
    int pc = p > c ? p - c : c - p;

    if (pa <= pb && pa <= pc)
        return a;
    return pb <= pc ? b : c;
}

static int append_png_chunk(unsigned char **buf, size_t *size, size_t *cap,
                            const unsigned char *data, size_t data_size)
{
    unsigned char *grown;
    size_t next_cap;

    if (!buf || !size || !cap || !data)
        return -1;
    if (data_size > DENEB_UFP_THUMB_MAX_BYTES ||
        *size > DENEB_UFP_THUMB_MAX_BYTES - data_size)
        return -1;
    if (*size + data_size > *cap) {
        next_cap = *cap ? *cap : 4096U;
        while (next_cap < *size + data_size) {
            if (next_cap > DENEB_UFP_THUMB_MAX_BYTES / 2U)
                next_cap = DENEB_UFP_THUMB_MAX_BYTES;
            else
                next_cap *= 2U;
            if (next_cap < *size + data_size &&
                next_cap == DENEB_UFP_THUMB_MAX_BYTES)
                return -1;
        }
        grown = realloc(*buf, next_cap);
        if (!grown)
            return -1;
        *buf = grown;
        *cap = next_cap;
    }
    memcpy(*buf + *size, data, data_size);
    *size += data_size;
    return 0;
}

static int inflate_png_scanlines(const unsigned char *png_data, size_t png_size,
                                 unsigned char **out_raw,
                                 deneb_png_layout_t *layout)
{
    const unsigned char *single_idat = NULL;
    size_t single_idat_size = 0;
    unsigned char *idat = NULL;
    unsigned char *raw = NULL;
    size_t idat_size = 0;
    size_t idat_cap = 0;
    size_t raw_size = 0;
    size_t pos = 8;
    int saw_ihdr = 0;
    int saw_iend = 0;
    int rc = -1;

    while (pos + 12U <= png_size) {
        uint32_t chunk_len = read_be32(png_data + pos);
        const unsigned char *type = png_data + pos + 4U;
        const unsigned char *chunk = png_data + pos + 8U;

        pos += 8U;
        if (chunk_len > png_size - pos || chunk_len > DENEB_UFP_THUMB_MAX_BYTES)
            goto done;

        if (memcmp(type, "IHDR", 4) == 0) {
            if (chunk_len != 13U || read_png_ihdr(chunk, layout) < 0)
                goto done;
            saw_ihdr = 1;
        } else if (memcmp(type, "IDAT", 4) == 0) {
            if (!idat && !single_idat) {
                /* Zero-copy fast path for single-IDAT PNGs. */
                single_idat = chunk;
                single_idat_size = chunk_len;
            } else {
                if (!idat && single_idat) {
                    if (append_png_chunk(&idat, &idat_size, &idat_cap,
                                         single_idat, single_idat_size) < 0)
                        goto done;
                    single_idat = NULL;
                    single_idat_size = 0;
                }
                if (append_png_chunk(&idat, &idat_size, &idat_cap, chunk,
                                     chunk_len) < 0)
                    goto done;
            }
        } else if (memcmp(type, "IEND", 4) == 0) {
            saw_iend = 1;
            break;
        }

        pos += (size_t)chunk_len + 4U;
    }

    const unsigned char *zlib_in = idat ? idat : single_idat;
    size_t zlib_size = idat ? idat_size : single_idat_size;
    if (!saw_ihdr || !saw_iend || !zlib_in || zlib_size == 0)
        goto done;

    {
        LodePNGDecompressSettings settings;

        lodepng_decompress_settings_init(&settings);
        settings.max_output_size = layout->scanline_bytes;
        if (lodepng_zlib_decompress(&raw, &raw_size, zlib_in, zlib_size,
                                    &settings) != 0 ||
            raw_size != layout->scanline_bytes)
            goto done;
    }

    *out_raw = raw;
    raw = NULL;
    rc = 0;

done:
    free(raw);
    free(idat);
    return rc;
}

static int unfilter_png_scanline(unsigned char *row, const unsigned char *prev,
                                 size_t stride, unsigned bpp, unsigned filter)
{
    if (filter > 4U)
        return -1;
    if (filter == 0U)
        return 0;

    for (size_t i = 0; i < stride; i++) {
        int left = i >= bpp ? row[i - bpp] : 0;
        int up = prev ? prev[i] : 0;
        int upper_left = prev && i >= bpp ? prev[i - bpp] : 0;
        int x = row[i];

        if (filter == 1U)
            x += left;
        else if (filter == 2U)
            x += up;
        else if (filter == 3U)
            x += (left + up) / 2;
        else
            x += paeth_predictor(left, up, upper_left);
        row[i] = (unsigned char)(x & 0xff);
    }
    return 0;
}

static unsigned char *decode_png_thumbnail(unsigned char **png_data_ptr, size_t png_size)
{
    static const unsigned char bg_r = 10;
    static const unsigned char bg_g = 10;
    static const unsigned char bg_b = 26;
    unsigned char *raw = NULL;
    unsigned char *prev = NULL;
    unsigned char *rgb565 = NULL;
    deneb_png_layout_t layout;
    size_t stride;
    unsigned scaled_w;
    unsigned scaled_h;
    unsigned offset_x;
    unsigned offset_y;
    unsigned x;
    unsigned y;
    unsigned short bg_color = rgb_to_rgb565(bg_r, bg_g, bg_b);

    if (!png_data_ptr || !*png_data_ptr || png_size == 0)
        return NULL;

    if (inflate_png_scanlines(*png_data_ptr, png_size, &raw, &layout) < 0)
        goto done;

    /* Release the compressed PNG buffer before allocating output pixels. */
    free(*png_data_ptr);
    *png_data_ptr = NULL;

    unsigned width = layout.width;
    unsigned height = layout.height;
    unsigned bpp = layout.bpp;
    stride = (size_t)width * bpp;

    rgb565 = malloc(DENEB_THUMB_RGB565_BYTES);
    if (!rgb565)
        goto done;

    for (y = 0; y < DENEB_THUMB_TARGET_SIZE; y++) {
        for (x = 0; x < DENEB_THUMB_TARGET_SIZE; x++) {
            write_rgb565_pixel(rgb565,
                               (size_t)y * DENEB_THUMB_TARGET_SIZE + x,
                               bg_color);
        }
    }

    if (width >= height) {
        scaled_w = DENEB_THUMB_TARGET_SIZE;
        scaled_h = (unsigned)(((uint64_t)height * DENEB_THUMB_TARGET_SIZE +
                               width / 2U) /
                              width);
    } else {
        scaled_h = DENEB_THUMB_TARGET_SIZE;
        scaled_w = (unsigned)(((uint64_t)width * DENEB_THUMB_TARGET_SIZE +
                               height / 2U) /
                              height);
    }
    if (scaled_w == 0)
        scaled_w = 1;
    if (scaled_h == 0)
        scaled_h = 1;

    offset_x = (DENEB_THUMB_TARGET_SIZE - scaled_w) / 2U;
    offset_y = (DENEB_THUMB_TARGET_SIZE - scaled_h) / 2U;

    y = 0;
    for (unsigned src_y = 0; src_y < height; src_y++) {
        unsigned char *scanline = raw + (size_t)src_y * (stride + 1U);
        unsigned char *row = scanline + 1U;

        if (unfilter_png_scanline(row, prev, stride, bpp, scanline[0]) < 0) {
            free(rgb565);
            rgb565 = NULL;
            goto done;
        }
        prev = row;

        /* A source row may be skipped or sampled more than once. */
        for (; y < scaled_h && y * height / scaled_h == src_y; y++) {
            for (x = 0; x < scaled_w; x++) {
                unsigned src_x = x * width / scaled_w;
                const unsigned char *src = row + (size_t)src_x * bpp;
                unsigned alpha = bpp == 4U ? src[3] : 255U;
                unsigned r = (src[0] * alpha + bg_r * (255U - alpha)) / 255U;
                unsigned g = (src[1] * alpha + bg_g * (255U - alpha)) / 255U;
                unsigned b = (src[2] * alpha + bg_b * (255U - alpha)) / 255U;

                write_rgb565_pixel(rgb565,
                                   (size_t)(y + offset_y) *
                                       DENEB_THUMB_TARGET_SIZE +
                                   (x + offset_x),
                                   rgb_to_rgb565((unsigned char)r,
                                                 (unsigned char)g,
                                                 (unsigned char)b));
            }
        }
    }

done:
    free(raw);
    return rgb565;
}

deneb_ufp_model_result_t deneb_print_job_file_extract_ufp_model_gcode(
    const char *ufp_path, const char *gcode_path, size_t model_size,
    const atomic_bool *cancelled)
{
    if (!ufp_path || !*ufp_path || !gcode_path || !*gcode_path || !model_size) {
        errno = EINVAL;
        return DENEB_UFP_MODEL_EXTRACT_FAILED;
    }

    deneb_ufp_model_result_t rc =
        extract_ufp_member(ufp_path, "3D/model.gcode", gcode_path, model_size, cancelled);
    if (rc != DENEB_UFP_MODEL_EXTRACT_FAILED || atomic_load(cancelled))
        return rc;
    return extract_ufp_member(ufp_path, "/3D/model.gcode", gcode_path, model_size, cancelled);
}

static int read_candidate(int fd, const deneb_ufp_thumb_candidate_t *candidate,
                          unsigned char *best, unsigned char **data, size_t *size)
{
    int rc;
    /* Cancellation during a later read must also free the best image so far. */
    pthread_cleanup_push(free, best);
    rc = extract_zip_candidate_file(fd, candidate, data, size);
    pthread_cleanup_pop(0);
    return rc;
}

static unsigned char *read_thumbnail_fd(int fd)
{
    deneb_ufp_thumb_candidate_t candidates[DENEB_UFP_THUMB_MAX_CANDIDATES];
    deneb_thumb_best_t best = {0};
    size_t candidate_count;
    size_t i;

    candidate_count = list_ufp_thumbnail_members_file(
        fd, candidates, DENEB_UFP_THUMB_MAX_CANDIDATES);

    for (i = 0; i < candidate_count; i++) {
        unsigned char *data = NULL;
        size_t data_size = 0;

        if (read_candidate(fd, &candidates[i], best.data, &data, &data_size)) {
            free(data);
            continue;
        }
        if (thumb_offer(&best, data, data_size))
            break;
    }
    if (!best.data)
        return NULL;

    unsigned char *pixels = decode_png_thumbnail(&best.data, best.size);
    free(best.data);
    return pixels;
}

unsigned char *deneb_print_job_file_read_ufp_thumbnail(const char *ufp_path)
{
    if (!ufp_path || !*ufp_path) {
        errno = EINVAL;
        return NULL;
    }
    int fd = open(ufp_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return NULL;
    unsigned char *pixels = read_thumbnail_fd(fd);
    close(fd);
    return pixels;
}

/*
 * G-code header previews, as common slicers write them:
 *   ; thumbnail begin 220x124 6524
 *   ; <base64 PNG lines, 6524 characters in all>
 *   ; thumbnail end
 * Only the leading comment block is read, and never more than the scan
 * limit. The first command ends the search. A block must match its
 * declared length exactly, and its PNG must pass the same layout check
 * as a UFP preview before the closest size to 116 x 116 is decoded.
 */
#define DENEB_GCODE_THUMB_SCAN_LIMIT (1024U * 1024U)
#define DENEB_GCODE_THUMB_MAX_BYTES (256U * 1024U)
#define DENEB_GCODE_THUMB_MAX_ENCODED (DENEB_GCODE_THUMB_MAX_BYTES / 3U * 4U)
#define DENEB_GCODE_THUMB_MAX_CANDIDATES 8U
#define DENEB_GCODE_THUMB_LINE_MAX 512U

typedef struct {
    unsigned char *data;
    size_t size;
    size_t declared;
    size_t seen;
    uint32_t quantum;
    unsigned quantum_len;
    unsigned padding;
    unsigned candidates;
    deneb_thumb_best_t best;
} deneb_gcode_thumb_t;

static int base64_value(unsigned char c)
{
    if (c >= 'A' && c <= 'Z')
        return c - 'A';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 26;
    if (c >= '0' && c <= '9')
        return c - '0' + 52;
    if (c == '+')
        return 62;
    return c == '/' ? 63 : -1;
}

static void gcode_thumb_drop(deneb_gcode_thumb_t *t)
{
    free(t->data);
    t->data = NULL;
}

/* Parse "WxH LEN". The PNG header, not the comment, sets the size used. */
static size_t gcode_thumb_declared(const char *p)
{
    unsigned long value = 0;
    char *end;
    for (int field = 0; field < 3; field++) {
        if (!isdigit((unsigned char)*p))
            return 0;
        errno = 0;
        value = strtoul(p, &end, 10);
        if (errno || end - p > 7 || (field < 2 && (value == 0 || value > 4096U)))
            return 0;
        p = end;
        if (field == 0 && *p++ != 'x')
            return 0;
        if (field == 1 && *p++ != ' ')
            return 0;
    }
    while (*p == ' ' || *p == '\t')
        p++;
    if (*p || value == 0 || value % 4U || value > DENEB_GCODE_THUMB_MAX_ENCODED)
        return 0;
    return (size_t)value;
}

static void gcode_thumb_begin(deneb_gcode_thumb_t *t, const char *args)
{
    if (t->candidates >= DENEB_GCODE_THUMB_MAX_CANDIDATES)
        return;
    t->candidates++;
    size_t declared = gcode_thumb_declared(args);
    if (!declared || !(t->data = malloc(declared / 4U * 3U)))
        return;
    t->declared = declared;
    t->size = t->seen = 0;
    t->quantum = 0;
    t->quantum_len = t->padding = 0;
}

static void gcode_thumb_end(deneb_gcode_thumb_t *t)
{
    if (t->seen == t->declared && !t->quantum_len)
        thumb_offer(&t->best, t->data, t->size);
    else
        free(t->data);
    t->data = NULL;
}

static void gcode_thumb_feed(deneb_gcode_thumb_t *t, const char *p)
{
    for (; *p && *p != ' ' && *p != '\t'; p++) {
        int value = *p == '=' ? 0 : base64_value((unsigned char)*p);
        /* Padding ends the data and needs two real characters first. */
        if (value < 0 || ++t->seen > t->declared ||
            (*p == '=' ? t->quantum_len < 2 : t->padding > 0)) {
            gcode_thumb_drop(t);
            return;
        }
        t->padding += *p == '=';
        t->quantum = t->quantum << 6 | (uint32_t)value;
        if (++t->quantum_len < 4)
            continue;
        unsigned bytes = 3U - t->padding;
        for (unsigned i = 0; i < bytes; i++)
            t->data[t->size++] = (unsigned char)(t->quantum >> (16U - 8U * i));
        t->quantum = 0;
        t->quantum_len = 0;
    }
    while (*p == ' ' || *p == '\t')
        p++;
    if (*p)
        gcode_thumb_drop(t);
}

/* Returns false at the first command, which ends the comment header. */
static bool gcode_thumb_line(deneb_gcode_thumb_t *t, char *line, bool overlong)
{
    char *p = line;
    while (*p == ' ' || *p == '\t')
        p++;
    if (*p != ';') {
        if (!*p && !overlong)
            return true;
        gcode_thumb_drop(t);
        return false;
    }
    if (overlong) {
        gcode_thumb_drop(t);
        return true;
    }
    for (p++; *p == ' ' || *p == '\t'; p++)
        ;
    size_t length = strlen(p);
    while (length && (p[length - 1] == ' ' || p[length - 1] == '\t'))
        p[--length] = '\0';
    if (!strncmp(p, "thumbnail begin ", 16)) {
        gcode_thumb_drop(t);
        gcode_thumb_begin(t, p + 16);
    } else if (t->data && !strcmp(p, "thumbnail end")) {
        gcode_thumb_end(t);
    } else if (t->data) {
        gcode_thumb_feed(t, p);
    }
    return true;
}

unsigned char *deneb_print_job_file_read_gcode_thumbnail_fd(int fd)
{
    deneb_gcode_thumb_t t = {0};
    char chunk[4096];
    char line[DENEB_GCODE_THUMB_LINE_MAX + 1];
    size_t used = 0;
    bool overlong = false, header = true;
    off_t offset = 0;

    while (header && offset < (off_t)DENEB_GCODE_THUMB_SCAN_LIMIT) {
        size_t want = DENEB_GCODE_THUMB_SCAN_LIMIT - (size_t)offset;
        ssize_t n = read_at(fd, offset, chunk, want < sizeof(chunk) ? want : sizeof(chunk));
        if (n < 0) {
            free(t.best.data);
            t.best.data = NULL;
        }
        if (n <= 0)
            break;
        offset += n;
        for (ssize_t i = 0; i < n && header; i++) {
            char c = chunk[i];
            if (c == '\0') {
                header = false;
            } else if (c != '\n') {
                if (c == '\r')
                    continue;
                if (used < DENEB_GCODE_THUMB_LINE_MAX)
                    line[used++] = c;
                else
                    overlong = true;
            } else {
                line[used] = '\0';
                header = gcode_thumb_line(&t, line, overlong);
                used = 0;
                overlong = false;
                if (t.best.data && t.best.score == 0U)
                    header = false;
            }
        }
    }
    /* An unterminated block at the limit or end of file is discarded. */
    gcode_thumb_drop(&t);
    if (!t.best.data)
        return NULL;
    unsigned char *pixels = decode_png_thumbnail(&t.best.data, t.best.size);
    free(t.best.data);
    return pixels;
}

int deneb_print_job_file_extract_ufp_thumbnail_fd(int source, int output)
{
    unsigned char *pixels = read_thumbnail_fd(source);
    if (!pixels)
        return -1;
    size_t done = 0;
    pthread_cleanup_push(free, pixels);
    while (done < DENEB_THUMB_RGB565_BYTES) {
        ssize_t n = write(output, pixels + done, DENEB_THUMB_RGB565_BYTES - done);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        done += (size_t)n;
    }
    pthread_cleanup_pop(1);
    return done == DENEB_THUMB_RGB565_BYTES ? 0 : -1;
}

int deneb_print_job_file_extract_ufp_thumbnail(const char *ufp_path,
                                               const char *out_path)
{
    if (out_path && !*out_path) {
        errno = EINVAL;
        return -1;
    }
    unsigned char *pixels = deneb_print_job_file_read_ufp_thumbnail(ufp_path);
    if (!pixels)
        return -1;
    int rc = write_all_bytes(out_path ? out_path : DENEB_ACTIVE_THUMB_PATH,
                             pixels, DENEB_THUMB_RGB565_BYTES);
    free(pixels);
    return rc;
}

void deneb_print_job_file_clear_active_thumbnail(void)
{
    unlink(DENEB_ACTIVE_THUMB_PATH);
}

int deneb_print_job_file_sanitize_name(const char *name, char *out,
                                       size_t out_sz)
{
    const char *base;
    const char *slash;
    const char *backslash;

    if (!out || out_sz == 0)
        return -1;

    base = name && *name ? name : "upload.gcode";
    slash = strrchr(base, '/');
    backslash = strrchr(base, '\\');
    if (slash && (!backslash || slash > backslash))
        base = slash + 1;
    else if (backslash)
        base = backslash + 1;

    if (!*base || strcmp(base, ".") == 0 || strcmp(base, "..") == 0)
        base = "upload.gcode";

    if (strlen(base) >= out_sz) {
        errno = ENAMETOOLONG;
        out[0] = '\0';
        return -1;
    }
    memmove(out, base, strlen(base) + 1);

    return 0;
}

int deneb_print_job_file_spool_path(const char *name, char *out,
                                    size_t out_sz)
{
    char safe[128];

    if (!out || out_sz == 0)
        return -1;
    out[0] = '\0';

    if (deneb_print_job_file_sanitize_name(name, safe, sizeof(safe)) < 0)
        return -1;
    if (strchr(safe, '/') || strchr(safe, '\\') ||
        strcmp(safe, ".") == 0 || strcmp(safe, "..") == 0) {
        errno = EINVAL;
        return -1;
    }

    if (snprintf(out, out_sz, "%s/%s", DENEB_PRINT_JOB_SPOOL_DIR,
                 safe) >= (int)out_sz) {
        errno = ENAMETOOLONG;
        out[0] = '\0';
        return -1;
    }

    return 0;
}

int deneb_print_job_file_listed(const char *name)
{
    if (!*name || *name == '.' || strlen(name) >= 128 || strpbrk(name, "/\\") ||
        !deneb_print_job_file_has_extension(name, ".gcode"))
        return 0;
    for (const unsigned char *p = (const unsigned char *)name; *p;) {
        if (*p < 32 || *p == 127) return 0;
        size_t n = *p < 128 ? 1 : utf8_character_length(p);
        if (!n) return 0;
        p += n;
    }
    return 1;
}

int deneb_print_job_file_upload_storage_plan(
    const char *filename,
    deneb_print_job_upload_storage_plan_t *plan)
{
    if (!plan) {
        errno = EINVAL;
        return -1;
    }

    deneb_print_job_upload_storage_plan_init(plan);
    if (deneb_print_job_file_sanitize_name(filename, plan->filename,
                                           sizeof(plan->filename)) < 0)
        return -1;
    return deneb_print_job_file_spool_path(plan->filename, plan->dest_path,
                                           sizeof(plan->dest_path));
}

static int copy_file(const char *src_path, const char *dest_path,
                     const atomic_bool *cancelled)
{
    int src_fd;
    int dst_fd;
    char buf[8192];
    ssize_t nr;
    int copy_ok = 1;

    src_fd = open(src_path, O_RDONLY | O_CLOEXEC);
    dst_fd = open(dest_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (src_fd < 0 || dst_fd < 0) {
        if (src_fd >= 0)
            close(src_fd);
        if (dst_fd >= 0)
            close(dst_fd);
        return -1;
    }

    while ((nr = read(src_fd, buf, sizeof(buf))) >= 0) {
        if (atomic_load(cancelled)) {
            copy_ok = 0;
            break;
        }
        if (nr == 0)
            break;
        if (write(dst_fd, buf, (size_t)nr) != nr) {
            copy_ok = 0;
            break;
        }
    }
    if (nr < 0)
        copy_ok = 0;

    close(src_fd);
    close(dst_fd);
    return copy_ok ? 0 : -1;
}

int deneb_print_job_file_store_upload(const char *src_path,
                                      const char *dest_path,
                                      const atomic_bool *cancelled)
{
    if (!src_path || !*src_path || !dest_path || !*dest_path) {
        errno = EINVAL;
        return -1;
    }

    if (rename(src_path, dest_path) == 0)
        return 0;

    if (copy_file(src_path, dest_path, cancelled) < 0) {
        unlink(dest_path);
        return -1;
    }

    unlink(src_path);
    return 0;
}

int deneb_print_job_file_validate_build_volume_path(
    const char *path, char *out_error, size_t out_error_sz)
{
    deneb_print_job_file_metadata_t meta;

    if (!path || !*path) {
        if (out_error && out_error_sz > 0)
            snprintf(out_error, out_error_sz, "missing print job file");
        return -1;
    }

    deneb_print_job_file_metadata_init(&meta);
    if (deneb_print_job_file_metadata_load(path, &meta) < 0) {
        if (out_error && out_error_sz > 0)
            snprintf(out_error, out_error_sz, "failed to read print job file");
        return -1;
    }

    return deneb_print_job_file_check_build_volume(&meta, out_error,
                                                   out_error_sz);
}

int deneb_print_job_file_check_build_volume(
    const deneb_print_job_file_metadata_t *meta,
    char *out_error, size_t out_error_sz)
{
    const unsigned all_bounds = (1u << 6) - 1u;

    if (!meta)
        return -1;

    if (!meta->has_bounds)
        return 0;

    if (meta->bounds_invalid) {
        if (out_error && out_error_sz > 0) {
            snprintf(out_error, out_error_sz,
                     "model build-volume metadata is invalid");
        }
        return -1;
    }

    if (meta->bounds_field_mask != 0 &&
        meta->bounds_field_mask != all_bounds) {
        if (out_error && out_error_sz > 0) {
            snprintf(out_error, out_error_sz,
                     "model build-volume metadata is incomplete");
        }
        return -1;
    }

    if (!isfinite(meta->min_x) || !isfinite(meta->min_y) ||
        !isfinite(meta->min_z) || !isfinite(meta->max_x) ||
        !isfinite(meta->max_y) || !isfinite(meta->max_z) ||
        meta->min_x > meta->max_x ||
        meta->min_y > meta->max_y ||
        meta->min_z > meta->max_z) {
        if (out_error && out_error_sz > 0) {
            snprintf(out_error, out_error_sz,
                     "model build-volume metadata is invalid");
        }
        return -1;
    }

    /* Report the first violation. All six ranges can overflow the native
     * 128-byte fault detail and even truncate the HTTP error object. */
    const struct {
        char axis;
        bool minimum;
        float value, limit;
    } bounds[] = {
        {'X', true,  meta->min_x, DENEB_BUILD_VOLUME_X_MIN_MM},
        {'Y', true,  meta->min_y, DENEB_BUILD_VOLUME_Y_MIN_MM},
        {'Z', true,  meta->min_z, DENEB_BUILD_VOLUME_Z_MIN_MM},
        {'X', false, meta->max_x, DENEB_BUILD_VOLUME_X_MAX_MM},
        {'Y', false, meta->max_y, DENEB_BUILD_VOLUME_Y_MAX_MM},
        {'Z', false, meta->max_z, DENEB_BUILD_VOLUME_Z_MAX_MM},
    };
    for (size_t i = 0; i < sizeof(bounds) / sizeof(*bounds); ++i) {
        bool low = bounds[i].minimum;
        float value = bounds[i].value, limit = bounds[i].limit;
        if (low ? value >= limit : value <= limit)
            continue;
        if (!out_error || !out_error_sz)
            return -1;

        /* Avoid float noise for ordinary decimals like 223.1. If it would
         * round to the limit, use enough digits to distinguish adjacent floats. */
        char measured[24], allowed[24];
        snprintf(measured, sizeof(measured), "%.7g", value);
        snprintf(allowed, sizeof(allowed), "%g", limit);
        if (!strcmp(measured, allowed))
            snprintf(measured, sizeof(measured), "%.*g", FLT_DECIMAL_DIG, value);
        int n = snprintf(out_error, out_error_sz,
                         "model exceeds build volume: %c %s %s mm, got %s mm",
                         bounds[i].axis, low ? "min" : "max", allowed, measured);
        if (n < 0 || (size_t)n >= out_error_sz)
            n = snprintf(out_error, out_error_sz, "%c %s %s mm",
                         bounds[i].axis, low ? "below" : "above", allowed);
        if (n < 0 || (size_t)n >= out_error_sz)
            snprintf(out_error, out_error_sz, "%c too %s", bounds[i].axis, low ? "low" : "high");
        return -1;
    }

    return 0;
}
