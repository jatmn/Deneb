/* SPDX-License-Identifier: MPL-2.0 */
#include "print_job_review.h"
#include "sha256.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int identity(int fd, char out[160])
{
    struct stat s;
    if (fstat(fd, &s) || !S_ISREG(s.st_mode) || s.st_size <= 0)
        return -1;
    int n = snprintf(out, 160, "%ju:%ju:%jd:%jd:%ld:%jd:%ld:",
                     (uintmax_t)s.st_dev, (uintmax_t)s.st_ino, (intmax_t)s.st_size,
                     (intmax_t)s.st_mtim.tv_sec, s.st_mtim.tv_nsec,
                     (intmax_t)s.st_ctim.tv_sec, s.st_ctim.tv_nsec);
    return n > 0 && n < 160 ? 0 : -1;
}

int deneb_print_job_review(int fd, deneb_print_job_file_metadata_t *meta,
                           char token[65])
{
    char before[160], after[160], proc[48];
    if (identity(fd, before))
        return -1;
    deneb_sha256_t sha;
    deneb_sha256_init(&sha);
    deneb_sha256_update(&sha, (const uint8_t *)before, strlen(before));
    /* Include the lookahead byte at the metadata limit. Bound the work on
     * the print-service thread independently of the job's total size. */
    size_t offset = 0;
    while (offset < DENEB_METADATA_SCAN_LIMIT + 1) {
        uint8_t buf[4096];
        size_t want = DENEB_METADATA_SCAN_LIMIT + 1 - offset;
        if (want > sizeof(buf))
            want = sizeof(buf);
        ssize_t got = pread(fd, buf, want, offset);
        if (got < 0 && errno == EINTR)
            continue;
        if (got < 0 || (!got && !offset))
            return -1;
        if (!got)
            break;
        if (memchr(buf, 0, got) || (!offset && got >= 2 && !memcmp(buf, "PK", 2)))
            return -1;
        deneb_sha256_update(&sha, buf, got);
        offset += got;
    }

    /* Reopen this descriptor with its own offset, never the directory entry. */
    snprintf(proc, sizeof(proc), "/proc/self/fd/%d", fd);
    deneb_print_job_file_metadata_init(meta);
    int rc = deneb_print_job_file_metadata_load(proc, meta);
    if (rc < 0 || identity(fd, after) || strcmp(before, after))
        return -1;
    uint8_t digest[32];
    deneb_sha256_final(&sha, digest);
    deneb_sha256_hex(digest, token);
    return rc;
}
