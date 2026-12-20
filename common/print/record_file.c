/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "record_file.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int staging_name(const char *name, char *out, size_t out_sz)
{
    int n = snprintf(out, out_sz, ".%s.tmp", name);
    return n > 0 && (size_t)n < out_sz ? 0 : -1;
}

void deneb_record_file_discard_staging(int dir, const char *name)
{
    char temp[96];
    if (!name || staging_name(name, temp, sizeof(temp)))
        return;
    struct stat st;
    /* Only a plain file can be staging debris. Leave anything else alone. */
    if (!fstatat(dir, temp, &st, AT_SYMLINK_NOFOLLOW) && S_ISREG(st.st_mode))
        unlinkat(dir, temp, 0);
}

int deneb_record_file_write(int dir, const char *name, const char *text, size_t len)
{
    char temp[96];
    if (!name || !text || len == 0 || len > DENEB_RECORD_FILE_MAX ||
        staging_name(name, temp, sizeof(temp)))
        return -1;
    deneb_record_file_discard_staging(dir, name);
    int fd = openat(dir, temp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        return -1;
    size_t done = 0;
    while (done < len) {
        ssize_t n = write(fd, text + done, len - done);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            break;
        done += (size_t)n;
    }
    int ok = done == len && !fsync(fd);
    if (close(fd))
        ok = 0;
    if (!ok || renameat(dir, temp, dir, name)) {
        unlinkat(dir, temp, 0);
        return -1;
    }
    return fsync(dir) ? DENEB_RECORD_FILE_UNCONFIRMED : 0;
}

int deneb_record_file_read(int dir, const char *name, char *out, size_t out_sz)
{
    if (!name || !out || out_sz < 2)
        return DENEB_RECORD_FILE_IO;
    out[0] = '\0';
    int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return errno == ENOENT ? DENEB_RECORD_FILE_ABSENT :
               errno == ELOOP ? DENEB_RECORD_FILE_INVALID : DENEB_RECORD_FILE_IO;
    struct stat st;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode)) {
        close(fd);
        return DENEB_RECORD_FILE_INVALID;
    }
    size_t used = 0;
    for (;;) {
        ssize_t n = read(fd, out + used, out_sz - 1 - used);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0) {
            close(fd);
            return DENEB_RECORD_FILE_IO;
        }
        if (n == 0)
            break;
        used += (size_t)n;
        if (used == out_sz - 1) {
            char extra;
            ssize_t more = read(fd, &extra, 1);
            close(fd);
            out[0] = '\0';
            return more < 0 ? DENEB_RECORD_FILE_IO : DENEB_RECORD_FILE_INVALID;
        }
    }
    close(fd);
    out[used] = '\0';
    if (!used || memchr(out, '\0', used) || used > INT_MAX)
        return DENEB_RECORD_FILE_INVALID;
    return (int)used;
}

int deneb_record_file_remove(int dir, const char *name)
{
    if (!name)
        return -1;
    if (unlinkat(dir, name, 0) && errno != ENOENT)
        return -1;
    return fsync(dir) ? -1 : 0;
}

int deneb_record_file_field(const char *text, const char *key, char *out, size_t out_sz)
{
    if (!text || !key || !out || out_sz == 0)
        return -1;
    out[0] = '\0';
    size_t key_len = strlen(key);
    const char *line = strchr(text, '\n');
    while (line) {
        line++;
        const char *end = strchr(line, '\n');
        if (!end)
            return -1; /* every line is terminated, so this is a torn record */
        if ((size_t)(end - line) > key_len && !strncmp(line, key, key_len) &&
            line[key_len] == '=') {
            const char *value = line + key_len + 1;
            size_t len = (size_t)(end - value);
            if (len >= out_sz)
                return -1;
            memcpy(out, value, len);
            out[len] = '\0';
            return 0;
        }
        if (end[1] == '\0')
            return -1;
        line = end;
    }
    return -1;
}

int deneb_record_file_ll(const char *text, const char *key, long long *out)
{
    char value[32];
    char *end;
    if (!out || deneb_record_file_field(text, key, value, sizeof(value)) ||
        !value[0] || (value[0] == '-' && !value[1]))
        return -1;
    errno = 0;
    long long parsed = strtoll(value, &end, 10);
    if (errno || *end)
        return -1;
    *out = parsed;
    return 0;
}

int deneb_record_file_put(char *out, size_t out_sz, size_t *used,
                          const char *key, const char *value)
{
    if (!out || !used || !key || *used >= out_sz)
        return -1;
    int n = snprintf(out + *used, out_sz - *used, "%s=", key);
    if (n < 0 || (size_t)n >= out_sz - *used)
        return -1;
    size_t at = *used + (size_t)n;
    for (const unsigned char *p = (const unsigned char *)(value ? value : ""); *p; ++p) {
        if (at + 2 >= out_sz)
            return -1;
        out[at++] = *p < ' ' || *p == 0x7f ? '?' : (char)*p;
    }
    if (at + 1 >= out_sz)
        return -1;
    out[at++] = '\n';
    out[at] = '\0';
    *used = at;
    return 0;
}
