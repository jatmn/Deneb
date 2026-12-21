/* SPDX-License-Identifier: MPL-2.0 */
#include "print_job_review.h"
#include "sha256.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/openat2.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

const char *deneb_print_job_saved_name(const char *path)
{
    size_t prefix = sizeof(DENEB_SAVED_JOB_PREFIX) - 1;
    return strncmp(path, DENEB_SAVED_JOB_PREFIX, prefix) ? NULL : path + prefix;
}

/* Keep listing, review and service admission on the owner's mount.
 * O_NOFOLLOW alone would still follow a replaced parent directory. */
int deneb_print_job_open_at(int root, const char *relative, int flags)
{
    struct open_how how = {
        .flags = flags | O_RDONLY | O_CLOEXEC | O_NOFOLLOW,
        .resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_XDEV
    };
    return syscall(SYS_openat2, root, relative, &how, sizeof(how));
}

int deneb_print_job_identity_current(int fd, const struct stat *s)
{
    struct stat now;
    return !fstat(fd, &now) && s->st_dev == now.st_dev &&
           s->st_ino == now.st_ino && s->st_size == now.st_size &&
           s->st_mtim.tv_sec == now.st_mtim.tv_sec &&
           s->st_mtim.tv_nsec == now.st_mtim.tv_nsec &&
           s->st_ctim.tv_sec == now.st_ctim.tv_sec &&
           s->st_ctim.tv_nsec == now.st_ctim.tv_nsec;
}

int deneb_print_job_review_init(deneb_sha256_t *sha, const struct stat *s)
{
    char prefix[160];
    if (!S_ISREG(s->st_mode) || s->st_size <= 0)
        return -1;
    int n = snprintf(prefix, sizeof(prefix), "%ju:%ju:%jd:%jd:%ld:%jd:%ld:",
                     (uintmax_t)s->st_dev, (uintmax_t)s->st_ino, (intmax_t)s->st_size,
                     (intmax_t)s->st_mtim.tv_sec, s->st_mtim.tv_nsec,
                     (intmax_t)s->st_ctim.tv_sec, s->st_ctim.tv_nsec);
    if (n <= 0 || (size_t)n >= sizeof(prefix))
        return -1;
    deneb_sha256_init(sha);
    deneb_sha256_update(sha, (const uint8_t *)prefix, (size_t)n);
    return 0;
}

static int read_review(int fd, deneb_print_job_file_metadata_t *meta,
                       char token[65], int worker)
{
    char proc[48];
    struct stat original;
    deneb_sha256_t sha;
    if (fstat(fd, &original) || deneb_print_job_review_init(&sha, &original))
        return -1;
    size_t offset = 0;
    while (offset < DENEB_REVIEW_BYTES) {
        uint8_t buf[4096];
        size_t want = DENEB_REVIEW_BYTES - offset;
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
    int rc = worker ? deneb_print_job_file_metadata_fd(fd, meta) :
                      deneb_print_job_file_metadata_load(proc, meta);
    if (rc < 0 || !deneb_print_job_identity_current(fd, &original))
        return -1;
    uint8_t digest[32];
    deneb_sha256_final(&sha, digest);
    deneb_sha256_hex(digest, token);
    return rc;
}

int deneb_print_job_review(int fd, deneb_print_job_file_metadata_t *meta,
                           char token[65])
{
    return read_review(fd, meta, token, 0);
}

int deneb_print_job_review_worker(int fd, deneb_print_job_file_metadata_t *meta,
                                  char token[65])
{
    return read_review(fd, meta, token, 1);
}
