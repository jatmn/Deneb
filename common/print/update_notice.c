/* SPDX-License-Identifier: MPL-2.0 */
#include "update_notice.h"
#include "record_file.h"

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define BOOTED_HEADER "deneb-booted-version 1\n"
#define NOTICE_HEADER "deneb-update-notice 1\n"

static int write_text(int dir, const char *name, const char *header,
                      const char *version, const char *previous)
{
    char text[DENEB_RECORD_FILE_MAX];
    size_t used = strlen(header);
    memcpy(text, header, used + 1);
    if (deneb_record_file_put(text, sizeof(text), &used, "version", version) ||
        (previous && deneb_record_file_put(text, sizeof(text), &used, "previous", previous)) ||
        deneb_record_file_put(text, sizeof(text), &used, "end", "1"))
        return -1;
    return deneb_record_file_write(dir, name, text, used);
}

/* 1 loaded, 0 absent, -1 unreadable, -2 invalid. */
static int read_text(int dir, const char *name, const char *header,
                     char *version, char *previous)
{
    char text[DENEB_RECORD_FILE_MAX + 1];
    char end[4];
    int n = deneb_record_file_read(dir, name, text, sizeof(text));
    if (n <= 0)
        return n == DENEB_RECORD_FILE_ABSENT ? 0 : n == DENEB_RECORD_FILE_IO ? -1 : -2;
    if (strncmp(text, header, strlen(header)) ||
        deneb_record_file_field(text, "end", end, sizeof(end)) || strcmp(end, "1") ||
        deneb_record_file_field(text, "version", version, 64) || !version[0] ||
        (previous && (deneb_record_file_field(text, "previous", previous, 64) || !previous[0])))
        return -2;
    return 1;
}

int deneb_update_notice_version(int dir, char out[64])
{
    char text[65];
    struct stat st;
    out[0] = '\0';
    int fd = openat(dir, DENEB_IMAGE_VERSION_NAME, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        return errno == ENOENT ? 0 : errno == ELOOP ? -2 : -1;
    bool regular = !fstat(fd, &st) && S_ISREG(st.st_mode);
    ssize_t n = regular ? read(fd, text, sizeof(text)) : 0;
    close(fd);
    if (!regular)
        return -2;
    if (n < 0)
        return -1;
    /* One line of the characters a version may hold, as image/build.sh
     * writes it. image/version.sh owns the grammar. */
    if (n < 2 || n > 64 || text[n - 1] != '\n')
        return -2;
    for (ssize_t i = 0; i < n - 1; ++i) {
        char c = text[i];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              c == '.' || c == '+' || c == '-'))
            return -2;
    }
    memcpy(out, text, (size_t)n - 1);
    out[n - 1] = '\0';
    return 1;
}

static int read_notice(int dir, const char *version, deneb_update_notice_t *out)
{
    deneb_update_notice_t notice;
    int rc = read_text(dir, DENEB_UPDATE_NOTICE_NAME, NOTICE_HEADER,
                       notice.version, notice.previous);
    if (rc == -1)
        return -1;
    /* A notice written for another version is stale. */
    if (rc != 1 || !version || strcmp(notice.version, version))
        return 0;
    if (out)
        *out = notice;
    return 1;
}

int deneb_update_notice_read(int dir, deneb_update_notice_t *out)
{
    char version[64];
    int rc = deneb_update_notice_version(dir, version);
    return rc == 1 ? read_notice(dir, version, out) : rc == -1 ? -1 : 0;
}

int deneb_update_notice_check(int dir, deneb_update_notice_t *out)
{
    char version[64], booted[64];
    int current = deneb_update_notice_version(dir, version);
    if (current != 1) {
        /* Not an image, or a damaged one: show nothing, record nothing. */
        if (current == -2)
            fputs("deneb-update-notice: invalid image version file\n", stderr);
        return current == -1 ? -1 : 0;
    }
    int rc = read_text(dir, DENEB_BOOTED_VERSION_NAME, BOOTED_HEADER, booted, NULL);
    if (rc == -1)
        return -1;
    deneb_record_file_discard_staging(dir, DENEB_BOOTED_VERSION_NAME);
    deneb_record_file_discard_staging(dir, DENEB_UPDATE_NOTICE_NAME);
    if (rc == 1 && strcmp(booted, version)) {
        /* Write the notice first. A crash before the version is recorded
         * repeats this step and writes the same notice again. */
        if (write_text(dir, DENEB_UPDATE_NOTICE_NAME, NOTICE_HEADER, version, booted) ||
            write_text(dir, DENEB_BOOTED_VERSION_NAME, BOOTED_HEADER, version, NULL))
            return -1;
        return read_notice(dir, version, out);
    }
    if (rc != 1) {
        /* First start after installation or reset, or an unreadable
         * record. Setup covers this start. Record it silently. */
        if (rc == -2)
            fputs("deneb-update-notice: replacing unreadable version record\n", stderr);
        deneb_record_file_remove(dir, DENEB_UPDATE_NOTICE_NAME);
        return write_text(dir, DENEB_BOOTED_VERSION_NAME, BOOTED_HEADER, version, NULL) ? -1 : 0;
    }
    int shown = read_notice(dir, version, out);
    if (shown == 0)
        deneb_record_file_remove(dir, DENEB_UPDATE_NOTICE_NAME);
    return shown;
}

int deneb_update_notice_dismiss(int dir)
{
    return deneb_record_file_remove(dir, DENEB_UPDATE_NOTICE_NAME);
}
