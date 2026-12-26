/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_COMMON_PRINT_JOB_FILE_H
#define DENEB_COMMON_PRINT_JOB_FILE_H

#include "start_attempt.h"
#include <stddef.h>
#include <stdint.h>
#include <stdatomic.h>

#ifndef DENEB_PRINT_JOB_USB_SCAN_DIR
#define DENEB_PRINT_JOB_USB_SCAN_DIR "/mnt/sda1"
#endif
#define DENEB_METADATA_SCAN_LIMIT 131072
#ifndef DENEB_PRINT_JOB_LOCAL_SCAN_DIR
#define DENEB_PRINT_JOB_LOCAL_SCAN_DIR "/home/3D"
#endif
#define DENEB_PRINT_JOB_SPOOL_NAME "deneb-uploads"
#ifndef DENEB_PRINT_JOB_SPOOL_DIR
#define DENEB_PRINT_JOB_SPOOL_DIR DENEB_PRINT_JOB_LOCAL_SCAN_DIR "/" DENEB_PRINT_JOB_SPOOL_NAME
#endif
#ifndef DENEB_ACTIVE_THUMB_PATH
#define DENEB_ACTIVE_THUMB_PATH "/tmp/deneb-active-thumb.rgb565"
#endif

#define DENEB_BUILD_VOLUME_X_MIN_MM 0.0f
#define DENEB_BUILD_VOLUME_X_MAX_MM 223.0f
#define DENEB_BUILD_VOLUME_Y_MIN_MM 0.0f
#define DENEB_BUILD_VOLUME_Y_MAX_MM 220.0f
#define DENEB_BUILD_VOLUME_Z_MIN_MM 0.0f
#define DENEB_BUILD_VOLUME_Z_MAX_MM 205.0f

typedef struct {
    char material_guid[64];
    char nozzle_size[24];
    int print_time_seconds;
    int has_bounds;
    int bounds_invalid;
    unsigned bounds_field_mask;
    float min_x;
    float min_y;
    float min_z;
    float max_x;
    float max_y;
    float max_z;
} deneb_print_job_file_metadata_t;

typedef struct {
    const char *path;
    const char *source;
    const char *uuid;
    const char *cloud_job_id;
    float bed_target;
    float nozzle_target;
    int tracker;
    deneb_start_attempt_t attempt;
} deneb_print_job_start_plan_t;

typedef struct {
    char filename[128];
    char dest_path[256];
} deneb_print_job_upload_storage_plan_t;

typedef enum {
    DENEB_UFP_MODEL_OK,
    DENEB_UFP_MODEL_EXTRACT_FAILED,
    DENEB_UFP_MODEL_STORAGE_FAILED,
} deneb_ufp_model_result_t;

void deneb_print_job_file_metadata_init(deneb_print_job_file_metadata_t *meta);
void deneb_print_job_start_plan_init(deneb_print_job_start_plan_t *plan);
void deneb_print_job_upload_storage_plan_init(
    deneb_print_job_upload_storage_plan_t *plan);
int deneb_print_job_start_plan_prepare(const char *path, const char *source,
                                       const char *uuid,
                                       const char *cloud_job_id,
                                       float bed_target,
                                       float nozzle_target,
                                       deneb_print_job_start_plan_t *plan);
int deneb_print_job_start_plan_file(const char *path, const char *source,
                                    deneb_print_job_start_plan_t *plan);
int deneb_print_job_file_metadata_extract_value(const char *buf,
                                                const char *key,
                                                char *out,
                                                size_t out_sz);
/* Header only. Zero for recognized metadata, one for a readable file without it,
 * negative on an argument or I/O error. Initialize meta before loading. */
int deneb_print_job_file_metadata_load(const char *path,
                                       deneb_print_job_file_metadata_t *meta);
/* Worker version. Borrow the checked descriptor without moving its offset.
 * Also try the last 32 KiB for an optional slicer time if absent above. */
int deneb_print_job_file_metadata_fd(int fd, deneb_print_job_file_metadata_t *meta);
int deneb_print_job_file_has_extension(const char *name, const char *extension);
int deneb_print_job_file_replace_extension(const char *name,
                                           const char *extension,
                                           char *out,
                                           size_t out_sz);
/* Read the declared size before staging. Zero means no supported model.
 * Extraction independently enforces the exact output length. */
size_t deneb_print_job_file_ufp_model_size(const char *ufp_path);
deneb_ufp_model_result_t deneb_print_job_file_extract_ufp_model_gcode(
    const char *ufp_path, const char *gcode_path, size_t model_size,
    const atomic_bool *cancelled);

#define DENEB_THUMB_TARGET_SIZE 116
/* Caller frees the square RGB565 thumbnail of this side length. NULL if unavailable. */
unsigned char *deneb_print_job_file_read_ufp_thumbnail(const char *ufp_path);
/* The same for a "; thumbnail begin" PNG in the G-code comment header.
 * Borrows the descriptor without moving its offset. */
unsigned char *deneb_print_job_file_read_gcode_thumbnail_fd(int fd);
int deneb_print_job_file_extract_ufp_thumbnail(const char *ufp_path,
                                               const char *out_path);
/* Borrow both descriptors. The output is an empty private stage. */
int deneb_print_job_file_extract_ufp_thumbnail_fd(int source, int output);
void deneb_print_job_file_clear_active_thumbnail(void);
/* Unpack each member of a ZIP archive whose name ends in extension, one at a
 * time. data is NULL for a member that is damaged, larger than max_size or
 * packed with another method than DEFLATE. Every directory entry takes one from
 * entries. Returns -1 if this is no complete ZIP archive or has more entries. */
typedef void (*deneb_archive_member_cb)(void *context, const unsigned char *data, size_t size);
int deneb_print_job_file_read_archive(int fd, const char *extension, size_t max_size,
                                      unsigned *entries, deneb_archive_member_cb take,
                                      void *context);
int deneb_print_job_file_sanitize_name(const char *name, char *out,
                                       size_t out_sz);
int deneb_print_job_file_spool_path(const char *name, char *out,
                                    size_t out_sz);
/* The saved file lists show only these names. Keep no upload under another:
 * nobody could see it there or free its space. */
int deneb_print_job_file_listed(const char *name);
int deneb_print_job_file_upload_storage_plan(
    const char *filename,
    deneb_print_job_upload_storage_plan_t *plan);
int deneb_print_job_file_store_upload(const char *src_path,
                                      const char *dest_path,
                                      const atomic_bool *cancelled);

int deneb_print_job_file_check_build_volume(
    const deneb_print_job_file_metadata_t *meta,
    char *out_error, size_t out_error_sz);
int deneb_print_job_file_validate_build_volume_path(
    const char *path, char *out_error, size_t out_error_sz);

#endif
