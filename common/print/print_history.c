/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "print_history.h"
#include "sd_card.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#ifdef DENEB_IMAGE_STORAGE
#include <sys/file.h>
#endif
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    FILE *file;
    off_t offset;
    int c;
    bool repair_utf8;
} history_input_t;

typedef enum {
    HISTORY_OK,
    HISTORY_MALFORMED,
    HISTORY_IO_FAILED
} history_status_t;

typedef struct {
    off_t start;
    off_t end;
} history_record_t;

typedef struct {
    off_t start;
    off_t end;
    uint64_t eligible_bytes;
    int has_oversized_record;
    bool repair_utf8;
} history_layout_t;

typedef struct {
    FILE *file;
    char *buffer;
    size_t capacity;
    size_t length;
} history_output_t;

static inline void advance(history_input_t *in)
{
    in->offset++;
    in->c = getc_unlocked(in->file);
}

static void skip_space(history_input_t *in)
{
    while (in->c == ' ' || in->c == '\t' || in->c == '\r' || in->c == '\n')
        advance(in);
}

static int digit(int c)
{
    return c >= '0' && c <= '9';
}

static int scan_digits(history_input_t *in)
{
    if (!digit(in->c))
        return -1;
    do {
        advance(in);
    } while (digit(in->c));
    return 0;
}

static int scan_number(history_input_t *in)
{
    if (in->c == '-')
        advance(in);
    if (in->c == '0')
        advance(in);
    else if (scan_digits(in) != 0)
        return -1;
    if (in->c == '.') {
        advance(in);
        if (scan_digits(in) != 0)
            return -1;
    }
    if (in->c == 'e' || in->c == 'E') {
        advance(in);
        if (in->c == '+' || in->c == '-')
            advance(in);
        if (scan_digits(in) != 0)
            return -1;
    }
    return 0;
}

static int utf8_trailing_bytes(int lead)
{
    if (lead < 0xc2 || lead > 0xf4)
        return 0;
    return lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
}

static int valid_utf8_trailing_byte(int c, int lead)
{
    int min = lead == 0xe0 ? 0xa0 : lead == 0xf0 ? 0x90 : 0x80;
    int max = lead == 0xed ? 0x9f : lead == 0xf4 ? 0x8f : 0xbf;
    return c >= min && c <= max;
}

static void scan_utf8(history_input_t *in)
{
    int lead = in->c;
    int count = utf8_trailing_bytes(lead);
    if (!count)
        in->repair_utf8 = true;
    while (count-- > 0) {
        advance(in);
        if (!valid_utf8_trailing_byte(in->c, lead)) {
            in->repair_utf8 = true;
            return;
        }
        lead = 0;
    }
    advance(in);
}

static int scan_string(history_input_t *in)
{
    if (in->c != '"')
        return -1;
    advance(in);
    while (in->c != '"') {
        if (in->c < ' ')
            return -1;
        if (in->c == '\\') {
            advance(in);
            if (in->c == 'u') {
                for (int i = 0; i < 4; i++) {
                    advance(in);
                    int c = in->c;
                    if (!digit(c) && !(c >= 'a' && c <= 'f') &&
                        !(c >= 'A' && c <= 'F'))
                        return -1;
                }
            } else if (in->c <= 0 || !strchr("\"\\/bfnrt", in->c)) {
                return -1;
            }
        } else if (in->c >= 0x80) {
            scan_utf8(in);
            continue;
        }
        advance(in);
    }
    advance(in);
    return 0;
}

static int scan_scalar(history_input_t *in)
{
    if (in->c == '"')
        return scan_string(in);
    if (in->c == '-' || digit(in->c))
        return scan_number(in);

    const char *literal;
    switch (in->c) {
    case 't': literal = "true"; break;
    case 'f': literal = "false"; break;
    case 'n': literal = "null"; break;
    default: return -1;
    }
    for (; *literal; literal++) {
        if (in->c != *literal)
            return -1;
        advance(in);
    }
    return 0;
}

static int scan_key(history_input_t *in)
{
    if (scan_string(in) != 0)
        return -1;
    skip_space(in);
    if (in->c != ':')
        return -1;
    advance(in);
    skip_space(in);
    return 0;
}

/* No record with this many nested pairs can fit, even without any values. */
static int skip_oversized_container(history_input_t *in)
{
    size_t depth = 1;
    advance(in);
    while (depth && in->c != EOF) {
        if (in->c == '"') {
            if (scan_string(in) != 0)
                return -1;
            continue;
        }
        if (in->c == '{' || in->c == '[')
            depth++;
        else if (in->c == '}' || in->c == ']')
            depth--;
        advance(in);
    }
    return depth ? -1 : 0;
}

/* One bit per nested container is enough to check every record that can fit. */
static int scan_record(history_input_t *in)
{
    if (in->c != '{')
        return -1;
    unsigned char arrays[(DENEB_PRINT_HISTORY_MAX_BYTES + 15) / 16];
    size_t depth = 0;
    for (;;) {
        if (in->c == '{' || in->c == '[') {
            int is_array = in->c == '[';
            if (depth == sizeof(arrays) * 8) {
                if (skip_oversized_container(in) != 0)
                    return -1;
            } else {
                size_t byte = depth / 8;
                unsigned int bit = 1u << (depth % 8);
                if (bit == 1)
                    arrays[byte] = 0;
                if (is_array)
                    arrays[byte] |= bit;
                else
                    arrays[byte] &= ~bit;
                depth++;
                advance(in);
                skip_space(in);
                if (in->c != (is_array ? ']' : '}')) {
                    if (!is_array && scan_key(in) != 0)
                        return -1;
                    continue;
                }
            }
        } else if (scan_scalar(in) != 0) {
            return -1;
        }

        for (;;) {
            skip_space(in);
            size_t level = depth - 1;
            int is_array = (arrays[level / 8] >> (level % 8)) & 1;
            if (in->c == (is_array ? ']' : '}')) {
                advance(in);
                if (--depth == 0)
                    return 0;
                continue;
            }
            if (in->c != ',')
                return -1;
            advance(in);
            skip_space(in);
            if (!is_array && scan_key(in) != 0)
                return -1;
            break;
        }
    }
}

static history_status_t start_history(FILE *file, history_input_t *in)
{
    if (fseeko(file, 0, SEEK_SET) != 0)
        return HISTORY_IO_FAILED;
    *in = (history_input_t){ .file = file, .c = getc_unlocked(file) };
    skip_space(in);
    if (in->c != '[')
        return ferror(file) ? HISTORY_IO_FAILED : HISTORY_MALFORMED;
    advance(in);
    skip_space(in);
    return HISTORY_OK;
}

/* Return one whole object, zero at the end of the array, or -1 on error. */
static int next_record(history_input_t *in, history_record_t *record)
{
    if (in->c == ']') {
        advance(in);
        skip_space(in);
        return in->c == EOF && !ferror(in->file) ? 0 : -1;
    }
    if (in->c != '{')
        return -1;
    record->start = in->offset;
    if (scan_record(in) != 0)
        return -1;
    record->end = in->offset;
    skip_space(in);
    if (in->c == ',') {
        advance(in);
        skip_space(in);
        return in->c == '{' ? 1 : -1;
    }
    return in->c == ']' ? 1 : -1;
}

static history_status_t inspect_history(FILE *file, size_t budget, history_layout_t *layout)
{
    history_input_t in;
    *layout = (history_layout_t){0};
    history_status_t status = start_history(file, &in);
    if (status != HISTORY_OK)
        return status;

    history_record_t record;
    int next;
    while ((next = next_record(&in, &record)) > 0) {
        off_t length = record.end - record.start;
        if (length > (off_t)budget) {
            layout->has_oversized_record = 1;
            continue;
        }
        if (layout->eligible_bytes == 0)
            layout->start = record.start;
        layout->end = record.end;
        layout->eligible_bytes += (uint64_t)length + 1;
    }
    if (next == 0) {
        layout->repair_utf8 = in.repair_utf8;
        return HISTORY_OK;
    }
    return ferror(file) ? HISTORY_IO_FAILED : HISTORY_MALFORMED;
}

/* Repair old byte-truncated names without changing the retained byte count.
 * Defer a partial character at a block boundary to the next read. */
static size_t repair_history_utf8(char *text, size_t length, bool last_block)
{
    size_t i = 0;
    while (i < length) {
        int lead = (unsigned char)text[i];
        if (lead < 0x80) {
            i++;
            continue;
        }
        size_t trailing = (size_t)utf8_trailing_bytes(lead);
        if (trailing >= length - i && !last_block)
            break;

        size_t j = 1;
        while (j <= trailing && j < length - i &&
               valid_utf8_trailing_byte((unsigned char)text[i + j], lead)) {
            lead = 0;
            j++;
        }
        if (trailing == 0 || j <= trailing)
            text[i++] = '?';
        else
            i += j;
    }
    return i;
}

static int read_history_chunk(int fd, char *buffer, size_t count, off_t offset)
{
    for (size_t received = 0; received < count;) {
        ssize_t n = pread(fd, buffer + received, count - received, offset + (off_t)received);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        received += (size_t)n;
    }
    return 0;
}

static int copy_slice(int fd, off_t offset, size_t length, bool repair_utf8,
                      history_output_t *out)
{
    if (length > out->capacity - out->length)
        return -1;
    char chunk[1024];
    while (length > 0) {
        char *dest = out->file ? chunk : out->buffer + out->length;
        size_t count = out->file && length > sizeof(chunk) ? sizeof(chunk) : length;
        if (read_history_chunk(fd, dest, count, offset) != 0)
            return -1;
        size_t copied = repair_utf8 ? repair_history_utf8(dest, count, count == length) : count;
        if (out->file && fwrite(dest, 1, copied, out->file) != copied)
            return -1;
        offset += (off_t)copied;
        out->length += copied;
        length -= copied;
    }
    return 0;
}

static int copy_contiguous_history(FILE *file, const history_layout_t *layout,
                                   history_output_t *out)
{
    off_t start = layout->start;
    off_t cutoff = layout->end - (off_t)out->capacity;
    if (start < cutoff) {
        history_input_t in;
        if (start_history(file, &in) != HISTORY_OK)
            return -1;
        while (in.c == '{' && in.offset < cutoff) {
            history_record_t record;
            if (next_record(&in, &record) <= 0)
                return -1;
        }
        if (in.c != '{')
            return -1;
        start = in.offset;
    }
    return copy_slice(fileno(file), start, (size_t)(layout->end - start),
                      layout->repair_utf8, out);
}

/* Individually oversized objects are omitted; use a comma to bridge each gap. */
static int copy_retained_history(FILE *file, const history_layout_t *layout,
                                 history_output_t *out)
{
    if (layout->eligible_bytes == 0)
        return 0;
    if (!layout->has_oversized_record)
        return copy_contiguous_history(file, layout, out);

    history_input_t in;
    if (start_history(file, &in) != HISTORY_OK)
        return -1;
    uint64_t eligible = layout->eligible_bytes;
    history_record_t record;
    int next;
    while ((next = next_record(&in, &record)) > 0) {
        off_t length = record.end - record.start;
        if (length > (off_t)out->capacity)
            continue;
        if (eligible > out->capacity + 1) {
            eligible -= (uint64_t)length + 1;
            continue;
        }
        if (out->length > 0) {
            if (out->length == out->capacity)
                return -1;
            if (out->file) {
                if (fputc(',', out->file) == EOF)
                    return -1;
            } else {
                out->buffer[out->length] = ',';
            }
            out->length++;
        }
        if (copy_slice(fileno(file), record.start, (size_t)length, layout->repair_utf8, out) != 0)
            return -1;
    }
    return next;
}

static FILE *open_history(int dir, const char *name, struct stat *snapshot)
{
    int fd = openat(dir, name, O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW);
    if (fd < 0)
        return NULL;
    struct stat st;
#ifdef DENEB_IMAGE_STORAGE
    struct stat volume;
#endif
    /* A reader can pin the old file just before atomic publication unlinks
     * it. Writers still need the named, single-link source for replacement. */
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_nlink > 1
        || (snapshot && st.st_nlink == 0)
#ifdef DENEB_IMAGE_STORAGE
        || fstat(dir, &volume) || st.st_dev != volume.st_dev
#endif
    ) {
        close(fd);
        errno = EINVAL;
        return NULL;
    }
#ifdef DENEB_IMAGE_STORAGE
    /* Readers skip oversized input. Writers keep its open descriptor and
     * identity so a replacement cannot be mistaken for the damaged file. */
    if (!snapshot && st.st_size > DENEB_PRINT_HISTORY_MAX_BYTES) {
        close(fd);
        errno = EFBIG;
        return NULL;
    }
#endif
    if (snapshot)
        *snapshot = st;
    FILE *in = fdopen(fd, "rb");
    if (!in) {
        close(fd);
        errno = EIO;
    }
    return in;
}

#ifdef DENEB_IMAGE_STORAGE
/* Bound crash debris to 64 slots. A damaged history file needs a free
 * quarantine name as well. Never remove an existing file by name alone. */
typedef struct {
    char temp[sizeof("." DENEB_HISTORY_NAME "..tmp") + 16];
    char quarantine[sizeof(DENEB_HISTORY_NAME ".corrupt-") + 16];
} history_slot_t;

#define HISTORY_SLOTS 64

static void quarantine_name(history_slot_t *slot, unsigned i)
{
    snprintf(slot->quarantine, sizeof(slot->quarantine), DENEB_HISTORY_NAME ".corrupt-%016x", i);
}

/* A repair may have stopped after moving the old file aside. Do not
 * restore unreadable data or assume an abandoned stage is complete. */
static int missing_history_flags(int dir)
{
    history_slot_t slot;
    struct stat st;
    for (unsigned i = 0; i < HISTORY_SLOTS; ++i) {
        quarantine_name(&slot, i);
        if (!fstatat(dir, slot.quarantine, &st, AT_SYMLINK_NOFOLLOW))
            return DENEB_HISTORY_BLOCKED;
        if (errno != ENOENT)
            return DENEB_HISTORY_UNAVAILABLE;
    }
    return 0;
}

/* 0 available, 1 exhausted, -1 could not inspect this volume. */
static int find_history_slot(int dir, bool malformed, history_slot_t *slot)
{
    struct stat st;
    for (unsigned i = 0; i < HISTORY_SLOTS; ++i) {
        snprintf(slot->temp, sizeof(slot->temp), "." DENEB_HISTORY_NAME ".%016x.tmp", i);
        if (!fstatat(dir, slot->temp, &st, AT_SYMLINK_NOFOLLOW))
            continue;
        if (errno != ENOENT)
            return -1;
        if (malformed) {
            quarantine_name(slot, i);
            if (!fstatat(dir, slot->quarantine, &st, AT_SYMLINK_NOFOLLOW))
                continue;
            if (errno != ENOENT)
                return -1;
        }
        return 0;
    }
    return 1;
}
#endif

int deneb_print_history_read_default_array_or_empty(char *out, size_t out_sz)
{
    if (!out || out_sz == 0)
        return DENEB_HISTORY_INVALID_BUFFER;
    out[0] = '\0';
    if (out_sz < sizeof("[]"))
        return DENEB_HISTORY_INVALID_BUFFER;

    int flags = 0;
    size_t capacity = out_sz - 1;
    if (capacity > DENEB_PRINT_HISTORY_MAX_BYTES)
        capacity = DENEB_PRINT_HISTORY_MAX_BYTES;
    history_output_t result = { .buffer = out + 1, .capacity = capacity - 2 };
#ifdef DENEB_IMAGE_STORAGE
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    bool ready = !deneb_sd_acquire_ready(&lease);
    FILE *in = ready ? open_history(lease.volume, DENEB_HISTORY_NAME, NULL) : NULL;
    bool malformed = ready && !in && errno == EFBIG;
    if (!ready || (!in && errno != ENOENT))
        flags = DENEB_HISTORY_UNAVAILABLE;
    else if (!in)
        flags = missing_history_flags(lease.volume);
#else
    FILE *in = open_history(AT_FDCWD, DENEB_PRINT_HISTORY_PATH, NULL);
    if (!in && errno != ENOENT)
        flags = DENEB_HISTORY_UNAVAILABLE;
#endif
    if (in) {
        history_layout_t layout;
        history_status_t status = inspect_history(in, result.capacity, &layout);
#ifdef DENEB_IMAGE_STORAGE
        malformed = status == HISTORY_MALFORMED;
#endif
        if (status != HISTORY_OK ||
            copy_retained_history(in, &layout, &result) != 0) {
            result.length = 0;
            flags = DENEB_HISTORY_UNAVAILABLE;
        }
        fclose(in);
    }
#ifdef DENEB_IMAGE_STORAGE
    if (ready) {
        history_slot_t slot;
        int state = find_history_slot(lease.volume, malformed, &slot);
        if (state)
            flags |= state > 0 ? DENEB_HISTORY_BLOCKED : DENEB_HISTORY_UNAVAILABLE;
        if (!deneb_sd_lease_current(&lease)) {
            result.length = 0;
            flags = DENEB_HISTORY_UNAVAILABLE;
        }
    }
    deneb_sd_release(&lease);
#endif
    out[0] = '[';
    out[result.length + 1] = ']';
    out[result.length + 2] = '\0';
    return flags;
}

static void format_utc_time(long long unix_time, char *out, size_t out_sz)
{
    time_t t = (time_t)unix_time;
    struct tm utc;

    if (!out || out_sz == 0)
        return;
    out[0] = '\0';
    if (unix_time <= 0)
        return;

    if ((long long)t != unix_time || !gmtime_r(&t, &utc) || utc.tm_year > 9999 - 1900)
        return;
    if (!strftime(out, out_sz, "%Y-%m-%dT%H:%M:%SZ", &utc))
        out[0] = '\0';
}

static size_t utf8_character_length(const unsigned char *text)
{
    int lead = text[0];
    int count = utf8_trailing_bytes(lead);
    if (!count)
        return 0;
    for (int i = 1; i <= count; i++) {
        if (!valid_utf8_trailing_byte(text[i], lead))
            return 0;
        lead = 0;
    }
    return (size_t)count + 1;
}

/* Status filenames may already have been truncated at a byte boundary. */
static void escape_history_string(const char *src, char *out, size_t capacity)
{
    const unsigned char *p = (const unsigned char *)src;
    size_t length = 0;
    while (p && *p && length < capacity - 1) {
        if (*p >= 0x80) {
            size_t count = utf8_character_length(p);
            if (count == 0) {
                out[length++] = '?';
                p++;
                continue;
            }
            if (count > capacity - length - 1)
                break;
            memcpy(out + length, p, count);
            length += count;
            p += count;
            continue;
        }
        if (*p == '"' || *p == '\\') {
            if (capacity - length < 3)
                break;
            out[length++] = '\\';
        }
        if (*p >= ' ')
            out[length++] = (char)*p;
        p++;
    }
    out[length] = '\0';
}

static int build_entry_json(const deneb_print_history_entry_t *entry,
                            char *out, size_t out_sz)
{
    char name[256];
    char uuid[128];
    char source[128];
    char state[64];
    char started[32];
    char finished[32];
    int n;

    if (!entry || !out || out_sz == 0 || !isfinite(entry->progress))
        return -1;

    escape_history_string(entry->name, name, sizeof(name));
    escape_history_string(entry->uuid, uuid, sizeof(uuid));
    escape_history_string(entry->source, source, sizeof(source));
    escape_history_string(entry->state, state, sizeof(state));
    format_utc_time(entry->started_at, started, sizeof(started));
    format_utc_time(entry->finished_at, finished, sizeof(finished));

    n = snprintf(out, out_sz,
                 "{\"name\":\"%s\",\"uuid\":\"%s\",\"source\":\"%s\","
                 "\"state\":\"%s\",\"time_total\":%d,"
                 "\"time_elapsed\":%d,\"progress\":%.1f,"
                 "\"started_at\":\"%s\",\"finished_at\":\"%s\"}",
                 name, uuid, source, state,
                 entry->time_total, entry->time_elapsed, entry->progress,
                 started, finished);
    return n >= 0 && (size_t)n < out_sz ? 0 : -1;
}

#ifdef DENEB_IMAGE_STORAGE
static bool same_regular_file(const struct stat *st, const struct stat *expected)
{
    return S_ISREG(st->st_mode) && st->st_nlink == 1 &&
           st->st_dev == expected->st_dev && st->st_ino == expected->st_ino;
}

static bool named_file(int dir, const char *name, const struct stat *expected)
{
    struct stat st;
    return !fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) &&
           same_regular_file(&st, expected) && st.st_size == expected->st_size;
}

/* Linux exposes the open file's mount and inode without asking the card
 * for attributes. Use this only when stat cannot identify the scratch file. */
static bool scratch_identity(int fd, unsigned long long *mount, unsigned long long *inode)
{
    char path[48], line[80];
    snprintf(path, sizeof(path), "/proc/self/fdinfo/%d", fd);
    FILE *info = fopen(path, "re");
    if (!info)
        return false;
    bool have_mount = false, have_inode = false;
    while (fgets(line, sizeof(line), info)) {
        if (sscanf(line, "mnt_id: %llu", mount) == 1)
            have_mount = true;
        if (sscanf(line, "ino: %llu", inode) == 1)
            have_inode = true;
        if (have_mount && have_inode)
            break;
    }
    fclose(info);
    return have_mount && have_inode;
}

/* Keep the original descriptor open so its inode cannot be recycled.
 * Never unlink by name alone, even under the advisory writer lock. */
static void discard_scratch(int dir, const char *name, int fd, const struct stat *created)
{
    struct stat st;
    if (!fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW)) {
        if (created) {
            if (same_regular_file(&st, created))
                unlinkat(dir, name, 0);
            return;
        }
        if (!S_ISREG(st.st_mode) || st.st_nlink != 1 || st.st_size)
            return;
    } else if (errno == ENOENT) {
        return;
    }
    int named = openat(dir, name, O_PATH | O_NOFOLLOW | O_CLOEXEC);
    if (named < 0)
        return;
    unsigned long long mount, inode, other_mount, other_inode;
    if (scratch_identity(fd, &mount, &inode) && scratch_identity(named, &other_mount, &other_inode) &&
        mount == other_mount && inode == other_inode)
        unlinkat(dir, name, 0);
    close(named);
}

/* Hold the source and scratch descriptors through publication. A missing
 * original must still be absent when the new file takes its name. */
static int publish_history(const deneb_sd_lease_t *lease, const char *temp,
                           const struct stat *staged, const struct stat *original,
                           const char *quarantine)
{
    int dir = lease->volume;
    if ((quarantine && !original) || !deneb_sd_lease_current(lease) || !named_file(dir, temp, staged) ||
        (original && !named_file(dir, DENEB_HISTORY_NAME, original)))
        return -1;
    if (quarantine) {
        if (renameat2(dir, DENEB_HISTORY_NAME, dir, quarantine, RENAME_NOREPLACE))
            return -1;
        fprintf(stderr, "deneb-api: moved invalid print history to %s\n", quarantine);
        if (fsync(dir) || !deneb_sd_lease_current(lease) ||
            !named_file(dir, quarantine, original) || !named_file(dir, temp, staged))
            return -1;
    }
    unsigned flags = original && !quarantine ? 0 : RENAME_NOREPLACE;
    if (renameat2(dir, temp, dir, DENEB_HISTORY_NAME, flags))
        return -1;
    if (fsync(dir) || !deneb_sd_lease_current(lease) || !named_file(dir, DENEB_HISTORY_NAME, staged))
        return DENEB_HISTORY_UNCERTAIN;
    return 0;
}
#endif

static int append_at(int dir, const char *path, const deneb_print_history_entry_t *entry,
                     const deneb_sd_lease_t *lease)
{
    char entry_json[1024];

    if (!path || !*path || !entry)
        return -1;
    if (build_entry_json(entry, entry_json, sizeof(entry_json)) != 0)
        return -1;
#ifdef DENEB_IMAGE_STORAGE
    bool malformed = false;
    history_slot_t slot;
    const char *tmp_path = slot.temp;
#else
    char tmp_path[320];
    int name_len = snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    if (name_len < 0 || (size_t)name_len >= sizeof(tmp_path))
        return -1;
#endif

    struct stat previous = {0};
    FILE *in = open_history(dir, path, &previous);
    if (!in && errno != ENOENT)
        return -1;

    int result = -1;
    history_layout_t layout = {0};
    /* Reserve the new record, outer brackets, whitespace and the comma. */
    size_t budget = DENEB_PRINT_HISTORY_MAX_BYTES - strlen(entry_json) -
                    (sizeof("[\n,\n\n]\n") - 1);
    if (in) {
        history_status_t status = lease && previous.st_size > DENEB_PRINT_HISTORY_MAX_BYTES
                                ? HISTORY_MALFORMED : inspect_history(in, budget, &layout);
        if (status == HISTORY_IO_FAILED)
            goto done;
        if (status == HISTORY_MALFORMED) {
#ifdef DENEB_IMAGE_STORAGE
            malformed = true;
#endif
            layout = (history_layout_t){0};
        }
    }

#ifdef DENEB_IMAGE_STORAGE
    /* Keep an interrupted repair visible until the owner has recovered
     * the history or removed the quarantine. Leave this entry queued. */
    if (!in && missing_history_flags(dir))
        goto done;
    int state = find_history_slot(dir, malformed, &slot);
    if (state) {
        if (state > 0)
            fprintf(stderr, "deneb-api: no free history scratch slot, inspect card\n");
        else
            perror("deneb-api: cannot inspect history scratch space");
        goto done;
    }
    int fd = openat(dir, tmp_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
#else
    if (unlinkat(dir, tmp_path, 0) != 0 && errno != ENOENT)
        goto done;
    int fd = openat(dir, tmp_path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0664);
#endif
    if (fd < 0)
        goto done;
#ifdef DENEB_IMAGE_STORAGE
    struct stat created;
    if (fstat(fd, &created)) {
        discard_scratch(dir, tmp_path, fd, NULL);
        close(fd);
        goto done;
    }
    if (!S_ISREG(created.st_mode) || created.st_nlink != 1 || created.st_size) {
        close(fd);
        goto done;
    }
#endif
    FILE *out = fdopen(fd, "wb");
    if (!out) {
#ifdef DENEB_IMAGE_STORAGE
        discard_scratch(dir, tmp_path, fd, &created);
#else
        unlinkat(dir, tmp_path, 0);
#endif
        close(fd);
        goto done;
    }

    history_output_t output = { .file = out, .capacity = budget };
    int written = (lease || !in || fchmod(fd, previous.st_mode & 0775) == 0) &&
                  fputs("[\n", out) != EOF &&
                  copy_retained_history(in, &layout, &output) == 0 &&
                  (!output.length || fputs(",\n", out) != EOF) &&
                  fputs(entry_json, out) != EOF && fputs("\n]\n", out) != EOF;
#ifdef DENEB_IMAGE_STORAGE
    struct stat staged;
    written = written && !fflush(out) && !fsync(fd);
    if (written && !fstat(fd, &staged))
        result = publish_history(lease, tmp_path, &staged, in ? &previous : NULL,
                                 malformed ? slot.quarantine : NULL);
    if (result < 0)
        discard_scratch(dir, tmp_path, fd, &created);
    if (fclose(out) && result == 0)
        result = DENEB_HISTORY_UNCERTAIN;
#else
    (void)lease;
    if (fclose(out) == 0 && written && rename(tmp_path, path) == 0)
        result = 0;
    else
        unlinkat(dir, tmp_path, 0);
#endif

done:
    if (in)
        fclose(in);
    return result;
}

#ifdef DENEB_IMAGE_STORAGE
static int append_ready(const deneb_sd_lease_t *lease, const deneb_print_history_entry_t *entry)
{
    /* The volume directory survives replacing the history inode. Each
     * writer holds its own descriptor until the lease is released. */
    if (flock(lease->volume, LOCK_EX | LOCK_NB))
        return -1;
    return append_at(lease->volume, DENEB_HISTORY_NAME, entry, lease);
}

int deneb_print_history_append_leased(const deneb_sd_lease_t *lease,
                                      const deneb_print_history_entry_t *entry)
{
    if (!lease || !deneb_sd_lease_current(lease))
        return -1;
    return append_ready(lease, entry);
}
#endif

int deneb_print_history_append_entry(const char *path,
                                     const deneb_print_history_entry_t *entry)
{
#ifdef DENEB_IMAGE_STORAGE
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    if (!path || strcmp(path, DENEB_PRINT_HISTORY_PATH) || deneb_sd_acquire_ready(&lease))
        return -1;
    int result = append_ready(&lease, entry);
    deneb_sd_release(&lease);
    return result;
#else
    return append_at(AT_FDCWD, path, entry, NULL);
#endif
}
