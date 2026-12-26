/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_MATERIAL_CATALOG_H
#define DENEB_MATERIAL_CATALOG_H

#include <stddef.h>
#include <dirent.h>
#include "sd_card.h"

typedef enum {
    DENEB_CATALOG_ERROR = -1,
    DENEB_CATALOG_OK = 0,
    DENEB_CATALOG_READ_ONLY = 1
} deneb_catalog_status_t;

/* An absent card or missing directory is a normal built-in-only view.
 * Hold the lease through enumeration and reject results if finish fails. */
DIR *deneb_material_catalog_open(const char *path, deneb_sd_lease_t *lease,
                                 deneb_catalog_status_t *status);
bool deneb_material_catalog_finish(DIR *entries, deneb_sd_lease_t *lease);

#ifndef DENEB_MATERIAL_CATALOG_NAME
#define DENEB_MATERIAL_CATALOG_NAME "deneb-materials"
#endif
#ifndef DENEB_MATERIAL_CATALOG_DIR
#define DENEB_MATERIAL_CATALOG_DIR "/home/3D/" DENEB_MATERIAL_CATALOG_NAME
#endif
#define DENEB_MATERIAL_IMPORT_USB_ROOT "/mnt/sda1"
#define DENEB_MATERIAL_IMPORT_MAX_DEPTH 4
/* Nothing after this is read from a profile. */
#define DENEB_MATERIAL_PROFILE_MAX (128 * 1024)
/* Cura uploads every profile of its own that the printer does not list, about
 * 200 at its first connection. */
#define DENEB_MATERIAL_CARD_LIMIT 512

typedef char deneb_material_guid_t[64];

typedef struct {
    deneb_material_guid_t guid;
    char brand[40], type[40], color[40]; /* empty: known by identity only */
    int version;
    int print_temp_c; /* 0: not known */
} deneb_material_record_t;

int deneb_material_catalog_read(int directory, const char *name,
                                deneb_material_record_t *record);
/* Rank two entries for the same case-insensitive GUID. */
int deneb_material_catalog_prefer(const deneb_material_record_t *candidate,
                                  const deneb_material_record_t *current);
/* Retain the approved catalog through a selection commit. Release a
 * successful lookup with deneb_material_catalog_finish and check its result.
 * Only a complete search of a current catalog can confirm a missing GUID. */
DIR *deneb_material_catalog_pin(const char *guid, deneb_material_record_t *record,
                                deneb_sd_lease_t *lease, bool *missing);
int deneb_material_catalog_lookup(const char *guid, deneb_material_record_t *record);

int deneb_material_catalog_file_is_candidate(const char *name);
int deneb_material_catalog_copy_tag_value(const char *xml, const char *tag,
                                          char *out, size_t out_sz);
int deneb_material_catalog_guid_is_safe(const char *guid);
/* Read identity from a caller-owned stream. File imports require regular files. */
int deneb_material_catalog_parse_fd(int fd, char *guid, size_t guid_sz, int *version);
int deneb_material_catalog_parse_file(const char *path,
                                      char *guid, size_t guid_sz,
                                      int *version);
/* Stores and tree imports return 0 on success and negative on refusal.
 * A positive result means rename succeeded but persistence or card approval
 * could not be confirmed. Do not replay the upload.
 * A profile for filament that does not fit this printer is stored by its
 * identity only: Cura does not send it again, and it cannot be selected.
 * An import from removable media refuses such a file, and skips it in an archive. */
#define DENEB_MATERIAL_UNCONFIRMED 1
int deneb_material_catalog_store_file(const char *path,
                                      const char *catalog_dir,
                                      char *guid, size_t guid_sz,
                                      int *version);
int deneb_material_catalog_store_uploaded_file_to_dir(const char *path,
                                                      const char *catalog_dir,
                                                      char *guid,
                                                      size_t guid_sz,
                                                      int *version);
int deneb_material_catalog_store_uploaded_file(const char *path,
                                               char *guid, size_t guid_sz,
                                               int *version);
int deneb_material_catalog_import_tree(const char *root,
                                       const char *catalog_dir,
                                       int max_depth,
                                       int *imported);
/* Removable media: a short child parses each profile with the same limits
 * and passes back only the record. The caller stores it after the child,
 * and its mount, are gone. The store checks every field again. */
int deneb_material_catalog_parse_record_fd(int fd, deneb_material_record_t *record);
/* The same for a profile in memory. One for filament that does not fit this
 * printer returns DENEB_MATERIAL_OTHER_DIAMETER here, without a record. Its GUID
 * may be invalid: Cura 5.14.1 comes with such a profile. */
#define DENEB_MATERIAL_OTHER_DIAMETER 1
int deneb_material_catalog_parse_record(const void *data, size_t size,
                                        deneb_material_record_t *record);
int deneb_material_catalog_store_record(const deneb_material_record_t *record,
                                        const char *catalog_dir);
typedef struct {
    const char *guid;
    int version;
} deneb_material_identity_t;
/* Both OK and READ_ONLY return an owned array. READ_ONLY includes only the
 * built-in materials. */
int deneb_material_catalog_build_response(const deneb_material_identity_t *builtin,
                                          size_t builtin_count,
                                          const char *catalog_dir,
                                          char **out,
                                          size_t *out_len);

#endif
