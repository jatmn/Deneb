/* SPDX-License-Identifier: MPL-2.0 */
#include "saved_job.h"
#include "print_job_review.h"
#include "sd_card.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

bool deneb_saved_job_id(const struct stat *approval, const char *name,
                        const struct stat *entry, char id[65])
{
    deneb_sha256_t hash;
    if (entry->st_nlink != 1 || deneb_print_job_review_init(&hash, entry))
        return false;
    uint64_t identity[] = { approval->st_dev, approval->st_ino,
                            approval->st_ctim.tv_sec, approval->st_ctim.tv_nsec };
    deneb_sha256_update(&hash, (const uint8_t *)identity, sizeof(identity));
    deneb_sha256_update(&hash, (const uint8_t *)name, strlen(name));
    uint8_t digest[32];
    deneb_sha256_final(&hash, digest);
    deneb_sha256_hex(digest, id);
    return true;
}

#ifdef DENEB_IMAGE_STORAGE
/* Every admitted print and upload holds a shared lease until it ends. The
 * print service also holds one while it writes a log line, such as the one
 * for the idle check just before a deletion. Give those a second to end. */
static bool exclude_leases(int lock)
{
    for (int tries = 20; flock(lock, LOCK_EX | LOCK_NB); --tries) {
        if (!tries || (errno != EWOULDBLOCK && errno != EINTR))
            return false;
        nanosleep(&(struct timespec){.tv_nsec = 50000000}, NULL);
    }
    return true;
}
#endif

deneb_saved_delete_t deneb_saved_job_delete(const char *name, const char id[65])
{
    deneb_saved_delete_t result = DENEB_SAVED_DELETE_FAILED;
    int pin = -1, spool = -1;
    struct stat approval, volume, folder, entry;
    char current[65];
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
#ifdef DENEB_IMAGE_STORAGE
    if (deneb_sd_acquire_action(&lease, false))
        goto done;
    /* Upgrading can drop our shared lock, so check the volume again. */
    if (!exclude_leases(lease.lock)) {
        result = DENEB_SAVED_DELETE_BUSY;
        goto done;
    }
    if (!deneb_sd_lease_current(&lease))
        goto done;
    pin = deneb_sd_pin_approval();
    if (pin < 0 || fstat(pin, &approval))
        goto done;
    const char *spool_name = DENEB_PRINT_JOB_SPOOL_NAME;
#else
    /* HTTPS host fixture uses a private working directory. */
    lease.volume = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (lease.volume < 0 || fstat(lease.volume, &approval))
        goto done;
    approval.st_ctim = (struct timespec){0}; /* Other fixtures write here. */
    const char *spool_name = DENEB_PRINT_JOB_SPOOL_DIR;
#endif
    spool = openat(lease.volume, spool_name, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (spool < 0 || fstat(lease.volume, &volume) || fstat(spool, &folder) ||
        folder.st_dev != volume.st_dev || flock(spool, LOCK_EX | LOCK_NB))
        goto done;
    result = DENEB_SAVED_DELETE_CHANGED;
#ifdef DENEB_IMAGE_STORAGE
    if (!deneb_sd_lease_current(&lease) || !deneb_sd_approval_current(pin))
        goto done;
#endif
    if (fstatat(spool, name, &entry, AT_SYMLINK_NOFOLLOW) ||
        !deneb_saved_job_id(&approval, name, &entry, current) || memcmp(current, id, 64))
        goto done;
    result = unlinkat(spool, name, 0) ? DENEB_SAVED_DELETE_FAILED :
             fsync(spool) ? DENEB_SAVED_DELETE_UNKNOWN : DENEB_SAVED_DELETE_DONE;
done:
    if (spool >= 0)
        close(spool);
    if (pin >= 0)
        close(pin);
    deneb_sd_release(&lease);
    return result;
}
