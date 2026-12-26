/* SPDX-License-Identifier: MPL-2.0 */
#include "material_catalog.h"
#include "sd_card.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

int deneb_material_catalog_file_is_candidate(const char *name)
{
    const char *dot;

    if (!name || !*name)
        return 0;

    dot = strrchr(name, '.');
    if (!dot)
        return 0;

    return strcmp(dot, ".xml") == 0 ||
           strcmp(dot, ".fdm_material") == 0 ||
           strcmp(dot, ".material") == 0;
}

int deneb_material_catalog_copy_tag_value(const char *xml, const char *tag,
                                          char *out, size_t out_sz)
{
    char open_tag[32];
    char close_tag[32];
    const char *start;
    const char *end;
    size_t len;

    if (!xml || !tag || !out || out_sz == 0)
        return -1;

    snprintf(open_tag, sizeof(open_tag), "<%s>", tag);
    snprintf(close_tag, sizeof(close_tag), "</%s>", tag);

    start = strstr(xml, open_tag);
    if (!start)
        return -1;
    start += strlen(open_tag);
    end = strstr(start, close_tag);
    if (!end || end <= start)
        return -1;

    len = (size_t)(end - start);
    while (len > 0 && isspace((unsigned char)*start)) {
        start++;
        len--;
    }
    while (len > 0 && isspace((unsigned char)start[len - 1]))
        len--;
    if (len == 0 || len >= out_sz)
        return -1;

    memcpy(out, start, len);
    out[len] = '\0';
    return 0;
}

int deneb_material_catalog_guid_is_safe(const char *guid)
{
    size_t len;
    const char *p;

    if (!guid)
        return 0;
    len = strlen(guid);
    if (len < 32 || len >= 64)
        return 0;
    for (p = guid; *p; p++) {
        if (!(isxdigit((unsigned char)*p) || *p == '-'))
            return 0;
    }
    return 1;
}

static int parse_nonnegative_int(const char *value, int *out)
{
    long parsed;
    char *end;

    if (!value || !*value || !out)
        return -1;

    errno = 0;
    parsed = strtol(value, &end, 10);
    if (errno != 0 || end == value || *end != '\0' ||
        parsed < 0 || parsed > 2147483647L)
        return -1;

    *out = (int)parsed;
    return 0;
}

typedef struct {
    const char *open_tag;
    const char *close_tag;
    char *value;
    size_t capacity;
    size_t matched;
    size_t length;
    size_t trimmed;
    int opened;
    int done;
} material_tag_t;

static int scan_material_tag(material_tag_t *tag, unsigned char ch)
{
    if (tag->done)
        return 0;

    if (!tag->opened) {
        if (ch == (unsigned char)tag->open_tag[tag->matched]) {
            if (tag->open_tag[++tag->matched] == '\0') {
                tag->opened = 1;
                tag->matched = 0;
            }
        } else {
            /* The only possible overlapping prefix is another '<'. */
            tag->matched = ch == '<';
        }
        return 0;
    }

    if (tag->matched || ch == '<') {
        /* Neither field accepts '<' within its value. */
        if (ch != (unsigned char)tag->close_tag[tag->matched])
            return -1;
        if (tag->close_tag[++tag->matched] == '\0') {
            if (tag->trimmed == 0)
                return -1;
            tag->value[tag->trimmed] = '\0';
            tag->done = 1;
        }
        return 0;
    }

    int whitespace = isspace(ch);
    if (!tag->length && whitespace)
        return 0;
    if (tag->length < tag->capacity - 1)
        tag->value[tag->length] = (char)ch;
    ++tag->length;
    if (!whitespace) {
        if (tag->length >= tag->capacity)
            return -1;
        tag->trimmed = tag->length;
    }
    return 0;
}

/* These labels are display data. Unknown or unsupported extended metadata
 * must not break a valid legacy GUID/version import. */
static int displayable(const char *s)
{
    if (!*s)
        return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p)
        if (*p < 0x20 || *p > 0x7e || strchr("\"\\<>", *p))
            return 0;
    return 1;
}

/* Labels go directly into JSON strings. Keep quotes, escapes and control
 * bytes out of every field, both on publication and on readback. */
static bool safe_labels(const deneb_material_record_t *record)
{
    return displayable(record->brand) && displayable(record->type) && displayable(record->color);
}

/* Print temperature and filament diameter. The temperature for the 0.4 mm
 * nozzle of this printer wins over the one for the printer, and that one over
 * the general one, as in Cura. */
#define PROFILE_MACHINE "Ultimaker 2+ Connect"
#define PROFILE_HOTEND "0.4 mm"
typedef struct {
    char tag[192], text[16];
    size_t tag_length, text_length;
    char quote;
    bool in_tag, comment, machine, this_machine, hotend, this_hotend;
    enum { TEXT_OTHER, TEXT_TEMPERATURE, TEXT_DIAMETER } wanted;
    int general, for_machine, for_hotend; /* the last two of the open machine */
    int temperature;
    float diameter;
} material_settings_t;

static bool tag_is(const char *tag, const char *name)
{
    size_t length = strlen(name);
    return !strncmp(tag, name, length) && (!tag[length] || isspace((unsigned char)tag[length]) ||
                                           tag[length] == '/');
}

/* Walk the attributes: a value can contain the text of another one, and XML
 * allows whitespace around the equals sign. The scanner made it all spaces. */
static bool tag_has(const char *tag, const char *attribute, const char *value)
{
    const char *p = tag + strcspn(tag, " ");
    for (;;) {
        p += strspn(p, " ");
        const char *name = p;
        size_t length = strcspn(p, " =");
        p += length;
        p += strspn(p, " ");
        if (*p++ != '=')
            return false;
        p += strspn(p, " ");
        char quote = *p++;
        const char *end = quote == '"' || quote == '\'' ? strchr(p, quote) : NULL;
        if (!end)
            return false;
        if (length == strlen(attribute) && !strncmp(name, attribute, length))
            return (size_t)(end - p) == strlen(value) && !strncmp(p, value, strlen(value));
        p = end + 1;
    }
}

static void end_material_tag(material_settings_t *s)
{
    s->text[s->text_length] = '\0';
    float value = s->text_length < sizeof(s->text) - 1 ? strtof(s->text, NULL) : 0;
    if (s->wanted == TEXT_DIAMETER && tag_is(s->tag, "/diameter") && value > 0 && value < 100) {
        s->diameter = value;
    } else if (s->wanted == TEXT_TEMPERATURE && tag_is(s->tag, "/setting") &&
               value >= 1 && value < 1000) {
        int *target = !s->machine ? &s->general : !s->hotend ? &s->for_machine :
                      s->this_hotend ? &s->for_hotend : NULL;
        if (target)
            *target = (int)(value + 0.5f);
    }
    s->wanted = TEXT_OTHER;
    s->text_length = 0;

    size_t length = strlen(s->tag);
    bool empty = length && s->tag[length - 1] == '/';
    if (tag_is(s->tag, "machine")) {
        s->machine = !empty;
        s->this_machine = s->hotend = false;
        s->for_machine = s->for_hotend = 0;
    } else if (tag_is(s->tag, "machine_identifier")) {
        s->this_machine |= s->machine && tag_has(s->tag, "product", PROFILE_MACHINE);
    } else if (tag_is(s->tag, "hotend")) {
        s->hotend = !empty;
        s->this_hotend = tag_has(s->tag, "id", PROFILE_HOTEND);
    } else if (tag_is(s->tag, "/hotend")) {
        s->hotend = false;
    } else if (tag_is(s->tag, "/machine")) {
        if (s->this_machine && (s->for_hotend || s->for_machine))
            s->temperature = s->for_hotend ? s->for_hotend : s->for_machine;
        s->machine = s->hotend = false;
    } else if (!empty && tag_is(s->tag, "diameter")) {
        s->wanted = TEXT_DIAMETER;
    } else if (!empty && tag_is(s->tag, "setting") && tag_has(s->tag, "key", "print temperature")) {
        s->wanted = TEXT_TEMPERATURE;
    }
}

static void scan_material_settings(material_settings_t *s, char ch)
{
    if (!s->in_tag) {
        if (ch == '<') {
            s->in_tag = true;
            s->tag_length = 0;
        } else if (s->wanted && s->text_length < sizeof(s->text) - 1) {
            s->text[s->text_length++] = ch;
        }
        return;
    }
    if (s->comment) {
        /* Keep the last two characters to find the end. */
        if (ch == '>' && s->tag[0] == '-' && s->tag[1] == '-')
            s->in_tag = s->comment = false;
        s->tag[0] = s->tag[1];
        s->tag[1] = ch;
        return;
    }
    if (s->quote ? ch == s->quote : ch == '"' || ch == '\'') {
        s->quote = s->quote ? '\0' : ch;
    } else if (ch == '>' && !s->quote) {
        s->tag[s->tag_length] = '\0';
        s->in_tag = false;
        end_material_tag(s);
        return;
    }
    if (s->tag_length < sizeof(s->tag) - 1)
        s->tag[s->tag_length++] = isspace((unsigned char)ch) ? ' ' : ch;
    if (s->tag_length == 3 && !strncmp(s->tag, "!--", 3)) {
        s->comment = true;
        s->tag[0] = s->tag[1] = '\0';
    }
}

/* A profile in an open file or, with data, in memory. */
typedef struct {
    int fd;
    const unsigned char *data;
    size_t size;
} profile_source_t;

static ssize_t read_source(profile_source_t *source, void *buf, size_t size)
{
    if (!source->data)
        return read(source->fd, buf, size);
    if (size > source->size)
        size = source->size;
    memcpy(buf, source->data, size);
    source->data += size;
    source->size -= size;
    return (ssize_t)size;
}

/* For filament that does not fit this printer, and refused in any case. */
#define INVALID_OTHER_DIAMETER (-2)

/* With a record, the whole profile is read: the settings come last. 1.75 mm
 * filament has the same brands, types and names. */
static int parse_source(profile_source_t source, char *guid, size_t guid_sz,
                             int *version, deneb_material_record_t *record)
{
    deneb_material_record_t scratch = {0};
    int identity_only = !record;
    if (!record)
        record = &scratch;
    unsigned char chunk[512];
    size_t remaining = DENEB_MATERIAL_PROFILE_MAX;
    char guid_value[64];
    char version_str[32];
    material_tag_t guid_tag = {
        .open_tag = "<GUID>", .close_tag = "</GUID>", .value = guid_value,
        .capacity = guid_sz < sizeof(guid_value) ? guid_sz : sizeof(guid_value)
    };
    material_tag_t version_tag = {
        .open_tag = "<version>", .close_tag = "</version>",
        .value = version_str, .capacity = sizeof(version_str)
    };
    int result = -1;
    bool identified = false;
    material_settings_t settings = {0};
    material_tag_t extra[] = {
        {.open_tag="<brand>", .close_tag="</brand>", .value=record->brand, .capacity=sizeof(record->brand)},
        {.open_tag="<material>", .close_tag="</material>", .value=record->type, .capacity=sizeof(record->type)},
        {.open_tag="<color>", .close_tag="</color>", .value=record->color, .capacity=sizeof(record->color)}
    };

    if ((source.fd < 0 && !source.data) || !guid || !guid_sz || !version)
        return -1;

    while (remaining > 0) {
        size_t request = remaining < sizeof(chunk) ? remaining : sizeof(chunk);
        ssize_t n = read_source(&source, chunk, request);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            result = -1;
        if (n <= 0)
            break;
        remaining -= (size_t)n;

        for (ssize_t i = 0; i < n; ++i) {
            for (size_t j = 0; j < 3; j++) {
                if (!extra[j].done && scan_material_tag(&extra[j], chunk[i]) < 0)
                    extra[j].done = -1;
            }
            if (!identity_only)
                scan_material_settings(&settings, (char)chunk[i]);
            if (chunk[i] == '\0' ||
                scan_material_tag(&guid_tag, chunk[i]) < 0 ||
                scan_material_tag(&version_tag, chunk[i]) < 0)
                goto done;
            if (!identified && guid_tag.done && version_tag.done) {
                identified = true;
                if (deneb_material_catalog_guid_is_safe(guid_value) &&
                    parse_nonnegative_int(version_str, version) == 0) {
                    memcpy(guid, guid_value, guid_tag.trimmed + 1);
                    result = 0;
                }
                if (identity_only)
                    goto done;
            }
        }
    }

done:
    if (extra[0].done != 1 || extra[1].done != 1 || extra[2].done != 1)
        record->brand[0] = '\0';
    record->print_temp_c = settings.temperature ? settings.temperature : settings.general;
    if (settings.diameter > 0 && (settings.diameter < 2.5f || settings.diameter >= 3.5f)) {
        record->brand[0] = '\0';
        result = result ? INVALID_OTHER_DIAMETER : DENEB_MATERIAL_OTHER_DIAMETER;
    }
    return result;
}

static int parse_material_fd(int fd, char *guid, size_t guid_sz,
                             int *version, deneb_material_record_t *record)
{
    return parse_source((profile_source_t){.fd = fd}, guid, guid_sz, version, record);
}

int deneb_material_catalog_parse_fd(int fd, char *guid, size_t guid_sz, int *version)
{
    return parse_material_fd(fd, guid, guid_sz, version, NULL);
}

static int parse_material(const char *path, char *guid, size_t guid_sz,
                          int *version, deneb_material_record_t *record)
{
    if (!path)
        return -1;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return -1;
    struct stat st;
    int rc = -1;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode))
        rc = parse_material_fd(fd, guid, guid_sz, version, record);
    close(fd);
    return rc;
}

int deneb_material_catalog_parse_file(const char *path, char *guid, size_t guid_sz, int *version)
{
    return parse_material(path, guid, guid_sz, version, NULL);
}

/* Read complete records only, including the original two-field format.
 * A card entry cannot substitute a different identity for its filename. */
int deneb_material_catalog_read(int directory, const char *name, deneb_material_record_t *record)
{
    if (!name || !record || strchr(name, '/'))
        return -1;
    int fd = openat(directory, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return -1;
    struct stat st;
    char data[320], number[11], expected[70];
    int valid = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size > 0 &&
        st.st_size < (off_t)sizeof(data) && read(fd, data, sizeof(data)) == st.st_size;
    close(fd);
    if (!valid || memchr(data, '\0', st.st_size))
        return -1;
    data[st.st_size] = '\0';
    memset(record, 0, sizeof(*record));
    int end = 0;
    if (sscanf(data, "{\"guid\":\"%63[0-9A-Fa-f-]\",\"version\":%10[0-9]%n",
               record->guid, number, &end) != 2 || !end ||
        !deneb_material_catalog_guid_is_safe(record->guid) ||
        parse_nonnegative_int(number, &record->version))
        return -1;
    snprintf(expected, sizeof(expected), "%s.json", record->guid);
    if (strcmp(name, expected))
        return -1;
    if (!strcmp(data + end, "}"))
        return 0;
    int n = 0;
    if (sscanf(data + end, ",\"brand\":\"%39[^\"]\",\"type\":\"%39[^\"]\",\"color\":\"%39[^\"]\"%n",
               record->brand, record->type, record->color, &n) != 3 || !n || !safe_labels(record))
        return -1;
    end += n;
    if (!strcmp(data + end, "}"))
        return 0;
    /* Records from before the temperature was kept end here. */
    n = 0;
    if (sscanf(data + end, ",\"print_temp\":%3[0-9]}%n", number, &n) != 1 || !n || data[end+n] ||
        parse_nonnegative_int(number, &record->print_temp_c))
        return -1;
    return 0;
}

int deneb_material_catalog_prefer(const deneb_material_record_t *candidate,
                                  const deneb_material_record_t *current)
{
    return candidate->version != current->version ?
           candidate->version > current->version : strcmp(candidate->guid, current->guid) < 0;
}

#ifdef DENEB_IMAGE_STORAGE
static bool current_catalog(const deneb_sd_lease_t *lease, int dir);
#endif

DIR *deneb_material_catalog_open(const char *path, deneb_sd_lease_t *lease,
                                 deneb_catalog_status_t *status)
{
    if (status)
        *status = DENEB_CATALOG_ERROR;
    if (!path || !lease)
        return NULL;
#ifdef DENEB_IMAGE_STORAGE
    if (strcmp(path, DENEB_MATERIAL_CATALOG_DIR))
        return NULL;
    int result = deneb_sd_acquire_ready(lease);
    if (result) {
        if (status && result == DENEB_SD_LEASE_ABSENT)
            *status = DENEB_CATALOG_OK;
        if (status && result == DENEB_SD_LEASE_READ_ONLY)
            *status = DENEB_CATALOG_READ_ONLY;
        return NULL;
    }
    int fd = openat(lease->volume, DENEB_MATERIAL_CATALOG_NAME,
                    O_DIRECTORY | O_NOFOLLOW | O_RDONLY | O_CLOEXEC);
#else
    int fd = open(path, O_DIRECTORY | O_NOFOLLOW | O_RDONLY | O_CLOEXEC);
#endif
    bool missing = fd < 0 && errno == ENOENT;
    DIR *entries = NULL;
    if (fd >= 0) {
#ifdef DENEB_IMAGE_STORAGE
        if (current_catalog(lease, fd))
#endif
            entries = fdopendir(fd);
        if (!entries)
            close(fd);
    }
    if (status && (entries || missing))
        *status = DENEB_CATALOG_OK;
#ifdef DENEB_IMAGE_STORAGE
    if (!entries)
        deneb_sd_release(lease);
#endif
    return entries;
}

bool deneb_material_catalog_finish(DIR *entries, deneb_sd_lease_t *lease)
{
#ifdef DENEB_IMAGE_STORAGE
    bool current = current_catalog(lease, dirfd(entries));
    deneb_sd_release(lease);
#else
    (void)lease;
    bool current = true;
#endif
    return closedir(entries) == 0 && current;
}

DIR *deneb_material_catalog_pin(const char *guid, deneb_material_record_t *record,
                                deneb_sd_lease_t *lease, bool *missing)
{
    if (missing)
        *missing = false;
    if (!record || !deneb_material_catalog_guid_is_safe(guid))
        return NULL;
    /* A selected profile needs its catalog. Both absent and busy media
     * make the selection unverifiable until the catalog is accessible. */
    DIR *entries = deneb_material_catalog_open(DENEB_MATERIAL_CATALOG_DIR, lease, NULL);
    if (!entries)
        return NULL;
    int dir = dirfd(entries);
#ifdef DENEB_IMAGE_STORAGE
    if (flock(dir, LOCK_SH | LOCK_NB)) {
        deneb_material_catalog_finish(entries, lease);
        return NULL;
    }
#endif
    char name[70];
    snprintf(name, sizeof(name), "%s.json", guid);
    bool found = false, failed = false;
    struct dirent *ent;
    for (;;) {
        errno = 0;
        ent = readdir(entries);
        if (!ent) {
            failed = errno != 0;
            break;
        }
        deneb_material_record_t candidate;
        if (strcasecmp(name, ent->d_name))
            continue;
        if (deneb_material_catalog_read(dir, ent->d_name, &candidate)) {
            failed = true;
            break;
        }
        if (!found || deneb_material_catalog_prefer(&candidate, record)) {
            *record = candidate;
            found = true;
        }
    }
    if (failed || !found
#ifdef DENEB_IMAGE_STORAGE
        || !current_catalog(lease, dir)
#endif
    ) {
        bool current = deneb_material_catalog_finish(entries, lease);
        if (missing)
            *missing = current && !failed && !found;
        memset(record, 0, sizeof(*record));
        return NULL;
    }
    return entries;
}

int deneb_material_catalog_lookup(const char *guid, deneb_material_record_t *record)
{
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    DIR *entries = deneb_material_catalog_pin(guid, record, &lease, NULL);
    if (!entries)
        return -1;
    if (!deneb_material_catalog_finish(entries, &lease)) {
        memset(record, 0, sizeof(*record));
        return -1;
    }
    return 0;
}

enum { IMPORT_SLOTS = 64 };

#ifdef DENEB_IMAGE_STORAGE
static bool current_catalog(const deneb_sd_lease_t *lease, int dir)
{
    struct stat opened, named, volume;
    return deneb_sd_lease_current(lease) && !fstat(dir, &opened) &&
           !fstat(lease->volume, &volume) && opened.st_dev == volume.st_dev &&
           !fstatat(lease->volume, DENEB_MATERIAL_CATALOG_NAME, &named, AT_SYMLINK_NOFOLLOW) &&
           opened.st_dev == named.st_dev && opened.st_ino == named.st_ino;
}

/* Interrupted imports can survive a reboot. Ignore only the scratch names
 * produced by store_at and leave the contents of reused media alone. */
static bool import_scratch_name(const char *name)
{
    static const char prefix[] = ".import-";
    if (strncmp(name, prefix, sizeof(prefix) - 1))
        return false;
    const char *pid = name + sizeof(prefix) - 1;
    if (*pid < '1' || *pid > '9')
        return false;
    char *end;
    if (strtoul(pid, &end, 10) > INT_MAX || *end != '-')
        return false;
    const char *slot = end + 1;
    if (*slot < '0' || *slot > '9' || (*slot == '0' && slot[1]))
        return false;
    return strtoul(slot, &end, 10) < IMPORT_SLOTS && !*end;
}

/* Update the same spelling that readers select, including when an older
 * installation already has aliases. Keep the filename and JSON in sync. */
static bool select_destination(int dir, const char *name, int version,
                               deneb_material_record_t *current)
{
    int fd = openat(dir, ".", O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    DIR *entries = fdopendir(fd);
    if (!entries) {
        close(fd);
        return false;
    }
    /* Cura saves and USB imports share the same lock and quota.
     * Count aliases and unrelated entries but exclude scratch files. */
    unsigned used = 0;
    bool valid = false;
    for (;;) {
        errno = 0;
        struct dirent *ent = readdir(entries);
        if (!ent) {
            valid = !errno && (used < DENEB_MATERIAL_CARD_LIMIT || current->guid[0]);
            break;
        }
        if (!strcmp(ent->d_name, ".") || !strcmp(ent->d_name, "..") ||
            import_scratch_name(ent->d_name))
            continue;
        if (used < DENEB_MATERIAL_CARD_LIMIT)
            ++used;
        if (strcasecmp(name, ent->d_name))
            continue;
        struct stat st;
        deneb_material_record_t record;
        if (fstatat(dir, ent->d_name, &st, AT_SYMLINK_NOFOLLOW) ||
            !S_ISREG(st.st_mode) || st.st_nlink != 1 ||
            deneb_material_catalog_read(dir, ent->d_name, &record) || record.version > version)
            break;
        if (!current->guid[0] || deneb_material_catalog_prefer(&record, current))
            *current = record;
    }
    return !closedir(entries) && valid;
}
#endif

static int store_at(int root, const char *catalog_dir, const deneb_material_record_t *record,
                    const deneb_sd_lease_t *lease)
{
    char name[70], data[320];

    if (!catalog_dir || !catalog_dir[0])
        return -1;

    if (mkdirat(root, catalog_dir, 0755) < 0 && errno != EEXIST)
        return -1;

    int dir = openat(root, catalog_dir, O_DIRECTORY | O_NOFOLLOW | O_RDONLY | O_CLOEXEC);
    if (dir < 0)
        return -1;
    if (lease) {
        struct stat volume, folder;
        if (fstat(root, &volume) || fstat(dir, &folder) || volume.st_dev != folder.st_dev) {
            close(dir);
            return -1;
        }
    }
    const char *stored_guid = record->guid;
    snprintf(name, sizeof(name), "%s.json", record->guid);
#ifdef DENEB_IMAGE_STORAGE
    /* USB import and Web upload are separate processes. Keep the lock
     * from case-insensitive version selection through publication. */
    deneb_material_record_t current = {0};
    if (flock(dir, LOCK_EX | LOCK_NB) || !select_destination(dir, name, record->version, &current)) {
        close(dir);
        return -1;
    }
    if (current.guid[0]) {
        stored_guid = current.guid;
        snprintf(name, sizeof(name), "%s.json", stored_guid);
    }
#endif
    char temperature[24] = "";
    if (record->print_temp_c > 0 && record->print_temp_c < 1000)
        snprintf(temperature, sizeof(temperature), ",\"print_temp\":%d", record->print_temp_c);
    int n = safe_labels(record) ?
        snprintf(data, sizeof(data), "{\"guid\":\"%s\",\"version\":%d,\"brand\":\"%s\",\"type\":\"%s\",\"color\":\"%s\"%s}",
                 stored_guid, record->version, record->brand, record->type, record->color, temperature) :
        snprintf(data, sizeof(data), "{\"guid\":\"%s\",\"version\":%d}", stored_guid, record->version);
    char temp[40];
    int fd = -1;
    for (unsigned i = 0; i < IMPORT_SLOTS; ++i) {
        snprintf(temp, sizeof(temp), ".import-%ld-%u", (long)getpid(), i);
        fd = openat(dir, temp, O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0644);
        if (fd >= 0 || errno != EEXIST)
            break;
    }
    int rc = -1;
    if (fd >= 0) {
        int ok = n > 0 && (size_t)n < sizeof(data) && write(fd, data, n) == n;
#ifdef DENEB_IMAGE_STORAGE
        ok = ok && !fsync(fd);
#endif
        if (!close(fd) && ok) {
#ifdef DENEB_IMAGE_STORAGE
            if (current_catalog(lease, dir))
                rc = renameat(dir, temp, dir, name);
#else
            rc = renameat(dir, temp, dir, name);
#endif
        }
        if (rc)
            unlinkat(dir, temp, 0);
#ifdef DENEB_IMAGE_STORAGE
        else if (fsync(dir) || fsync(root) || !current_catalog(lease, dir))
            rc = DENEB_MATERIAL_UNCONFIRMED;
#endif
    }
    close(dir);
    return rc;
}

static int store_record(const char *catalog_dir, const deneb_material_record_t *record)
{
#ifdef DENEB_IMAGE_STORAGE
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    if (!catalog_dir || strcmp(catalog_dir, DENEB_MATERIAL_CATALOG_DIR) ||
        deneb_sd_acquire_ready(&lease))
        return -1;
    int rc = store_at(lease.volume, DENEB_MATERIAL_CATALOG_NAME, record, &lease);
    deneb_sd_release(&lease);
    return rc;
#else
    return store_at(AT_FDCWD, catalog_dir, record, NULL);
#endif
}

int deneb_material_catalog_store_file(const char *path, const char *catalog_dir,
                                      char *guid, size_t guid_sz, int *version)
{
    deneb_material_record_t record = {0};
    if (!guid || !version || !catalog_dir || !catalog_dir[0] ||
        parse_material(path, record.guid, guid_sz < sizeof(record.guid) ? guid_sz : sizeof(record.guid),
                       &record.version, &record) < 0)
        return -1;
    memcpy(guid, record.guid, strlen(record.guid) + 1);
    *version = record.version;
    return store_record(catalog_dir, &record);
}

static int parse_record(profile_source_t source, deneb_material_record_t *record)
{
    if (!record)
        return -1;
    memset(record, 0, sizeof(*record));
    int rc = parse_source(source, record->guid, sizeof(record->guid), &record->version, record);
    if (rc) {
        memset(record, 0, sizeof(*record));
        return rc;
    }
    /* Keep only complete labels. A partial record is identity only. */
    if (!safe_labels(record))
        record->brand[0] = record->type[0] = record->color[0] = '\0';
    return 0;
}

int deneb_material_catalog_parse_record_fd(int fd, deneb_material_record_t *record)
{
    return parse_record((profile_source_t){.fd = fd}, record) ? -1 : 0;
}

int deneb_material_catalog_parse_record(const void *data, size_t size,
                                        deneb_material_record_t *record)
{
    int rc = data ? parse_record((profile_source_t){-1, data, size}, record) : -1;
    return rc == INVALID_OTHER_DIAMETER ? DENEB_MATERIAL_OTHER_DIAMETER : rc;
}

/* Every field must end inside its array. Unsafe labels are dropped,
 * exactly as for a profile parsed here. */
int deneb_material_catalog_store_record(const deneb_material_record_t *record,
                                        const char *catalog_dir)
{
    if (!record || !memchr(record->guid, '\0', sizeof(record->guid)) ||
        !memchr(record->brand, '\0', sizeof(record->brand)) ||
        !memchr(record->type, '\0', sizeof(record->type)) ||
        !memchr(record->color, '\0', sizeof(record->color)) ||
        !deneb_material_catalog_guid_is_safe(record->guid) || record->version < 0)
        return -1;
    return store_record(catalog_dir, record);
}

int deneb_material_catalog_store_uploaded_file_to_dir(const char *path,
                                                      const char *catalog_dir,
                                                      char *guid,
                                                      size_t guid_sz,
                                                      int *version)
{
    int rc;

    if (!path || !path[0])
        return -1;

    rc = deneb_material_catalog_store_file(path, catalog_dir, guid, guid_sz,
                                           version);
    unlink(path);
    return rc;
}

int deneb_material_catalog_store_uploaded_file(const char *path,
                                               char *guid, size_t guid_sz,
                                               int *version)
{
    return deneb_material_catalog_store_uploaded_file_to_dir(
        path, DENEB_MATERIAL_CATALOG_DIR, guid, guid_sz, version);
}

int deneb_material_catalog_import_tree(const char *root,
                                       const char *catalog_dir,
                                       int max_depth,
                                       int *imported)
{
    DIR *dir;
    int result = 0;

    if (!root || !catalog_dir || !imported || max_depth < 0)
        return -1;

    dir = opendir(root);
    if (!dir)
        return -1;

    for (;;) {
        errno = 0;
        struct dirent *ent = readdir(dir);
        if (!ent) {
            if (errno)
                result = -1;
            break;
        }
        char path[512];
        struct stat st;

        if (ent->d_name[0] == '.')
            continue;

        if (snprintf(path, sizeof(path), "%s/%s", root, ent->d_name) >=
            (int)sizeof(path) || lstat(path, &st) < 0) {
            result = -1;
            continue;
        }

        int rc = 0;
        if (S_ISDIR(st.st_mode) && max_depth > 0) {
            rc = deneb_material_catalog_import_tree(path, catalog_dir,
                                                    max_depth - 1, imported);
        } else if (S_ISREG(st.st_mode) &&
                   deneb_material_catalog_file_is_candidate(ent->d_name)) {
            char guid[64];
            int version = 0;

            rc = deneb_material_catalog_store_file(path, catalog_dir,
                                                   guid, sizeof(guid), &version);
            if (!rc)
                (*imported)++;
        }
        if (rc == DENEB_MATERIAL_UNCONFIRMED) {
            closedir(dir);
            return rc;
        }
        /* Keep independent profiles importable, but never let a later
         * successful save mask a refusal in this directory or a child. */
        if (rc < 0)
            result = -1;
    }

    return closedir(dir) ? -1 : result;
}

typedef struct {
    deneb_material_guid_t guid;
    int version;
} catalog_row_t;

static int compare_rows(const void *left, const void *right)
{
    const catalog_row_t *a = left, *b = right;
    int order = strcasecmp(a->guid, b->guid);
    if (order)
        return order;
    if (a->version != b->version)
        return a->version > b->version ? -1 : 1;
    return strcmp(a->guid, b->guid);
}

int deneb_material_catalog_build_response(const deneb_material_identity_t *builtin,
                                          size_t builtin_count,
                                          const char *catalog_dir,
                                          char **out,
                                          size_t *out_len)
{
    if (!out || !out_len || (builtin_count && !builtin))
        return -1;

    size_t count = builtin_count, capacity = builtin_count + 16;
    catalog_row_t *rows = calloc(capacity, sizeof(*rows));
    if (!rows)
        return -1;
    for (size_t i = 0; i < builtin_count; i++) {
        snprintf(rows[i].guid, sizeof(rows[i].guid), "%s", builtin[i].guid);
        rows[i].version = builtin[i].version;
    }
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    deneb_catalog_status_t status;
    DIR *dir = deneb_material_catalog_open(catalog_dir, &lease, &status);
    if (status == DENEB_CATALOG_ERROR)
        goto failed;
    if (dir) {
        for (;;) {
            errno = 0;
            struct dirent *ent = readdir(dir);
            if (!ent) {
                if (errno)
                    goto failed;
                break;
            }
            deneb_material_record_t saved;
            if (ent->d_name[0] == '.' || !strstr(ent->d_name, ".json") ||
                deneb_material_catalog_read(dirfd(dir), ent->d_name, &saved))
                continue;
            /* Cura has sent a newer version of a built-in material. Report
             * that one, or Cura sends it again at every connection. */
            size_t known = 0;
            while (known < builtin_count && strcasecmp(rows[known].guid, saved.guid))
                ++known;
            if (known < builtin_count) {
                if (saved.version > rows[known].version)
                    rows[known].version = saved.version;
                continue;
            }
            if (count == capacity) {
                if (capacity > SIZE_MAX / 2 / sizeof(*rows))
                    goto failed;
                capacity *= 2;
                catalog_row_t *next = realloc(rows, capacity * sizeof(*rows));
                if (!next)
                    goto failed;
                rows = next;
            }
            memcpy(rows[count].guid, saved.guid, sizeof(saved.guid));
            rows[count++].version = saved.version;
        }
        bool current = deneb_material_catalog_finish(dir, &lease);
        dir = NULL;
        if (!current)
            goto failed;
    }
    qsort(rows + builtin_count, count - builtin_count, sizeof(*rows), compare_rows);

    /* Decimal int, 63-byte GUID, comma, keys and delimiters fit in 100. */
    if (count > (SIZE_MAX - 3) / 100)
        goto failed;
    size_t size = 3 + 100 * count, pos = 1;
    char *body = malloc(size);
    if (!body)
        goto failed;
    body[0] = '[';
    for (size_t i = 0; i < count; i++) {
        if (i && !strcasecmp(rows[i-1].guid, rows[i].guid))
            continue;
        int n = snprintf(body + pos, size - pos, "%s{\"guid\":\"%s\",\"version\":%d}",
                         pos > 1 ? "," : "", rows[i].guid, rows[i].version);
        if (n < 0 || (size_t)n >= size - pos - 1) {
            free(body);
            goto failed;
        }
        pos += (size_t)n;
    }
    body[pos++] = ']';
    body[pos] = '\0';
    free(rows);
    *out = body;
    *out_len = pos;
    return status;
failed:
    if (dir)
        deneb_material_catalog_finish(dir, &lease);
    free(rows);
    return -1;
}
