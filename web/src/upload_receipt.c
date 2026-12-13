/* SPDX-License-Identifier: MPL-2.0 */
#include "upload_receipt.h"
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/file.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

/* One bounded file on the leased card. No client-controlled path, filename,
 * response body or job metadata. An issued key starts retryable. */
typedef struct {
    char key[UPLOAD_KEY_LEN];
    uint32_t status;
    uint32_t order;
} record_t;
typedef struct {
    record_t entries[UPLOAD_RECEIPTS];
} journal_t;

static int read_journal(int volume, journal_t *journal, int create)
{
    int fd = openat(volume, ".deneb-web-receipts", O_RDWR | O_CLOEXEC | O_NOFOLLOW |
                    O_NONBLOCK | (create ? O_CREAT : 0), 0600);
    if (fd < 0) return -1;
    struct stat st;
    if (!flock(fd, LOCK_EX | LOCK_NB) && !fstat(fd, &st) &&
        S_ISREG(st.st_mode) && st.st_nlink == 1) {
        if (create && !st.st_size) {
            memset(journal, 0, sizeof(*journal));
            if (ftruncate(fd, sizeof(*journal)) == 0 && !fsync(volume))
                return fd;
        } else if (st.st_size == sizeof(*journal) &&
                   pread(fd, journal, sizeof(*journal), 0) == sizeof(*journal)) {
            return fd;
        }
    }
    close(fd);
    return -1;
}

static int save(int fd, unsigned slot, const record_t *record)
{
    return pwrite(fd, record, sizeof(*record), slot * sizeof(*record)) == sizeof(*record)
        && !fdatasync(fd) ? 0 : -1;
}

static const char digits[] = "0123456789abcdef";

bool upload_key_valid(const char *key)
{
    return key && strnlen(key, UPLOAD_KEY_LEN + 1) == UPLOAD_KEY_LEN &&
           strspn(key, digits) == UPLOAD_KEY_LEN;
}

int upload_reserve(int volume, char key[UPLOAD_KEY_LEN + 1])
{
    unsigned char bytes[UPLOAD_KEY_LEN / 2];
    if (getrandom(bytes, sizeof(bytes), 0) != sizeof(bytes)) return -1;
    for (unsigned i = 0; i < sizeof(bytes); ++i) {
        key[2*i] = digits[bytes[i] >> 4];
        key[2*i+1] = digits[bytes[i] & 15];
    }
    key[UPLOAD_KEY_LEN] = 0;
    journal_t journal;
    int fd = read_journal(volume, &journal, 1);
    if (fd < 0) return -1;
    uint32_t newest = 0;
    for (unsigned i = 0; i < UPLOAD_RECEIPTS; ++i) {
        if (journal.entries[i].order > newest)
            newest = journal.entries[i].order;
    }
    record_t issued = {.order = newest + 1};
    memcpy(issued.key, key, UPLOAD_KEY_LEN);
    int result = issued.order ? save(fd, newest % UPLOAD_RECEIPTS, &issued) : -1;
    close(fd);
    return result;
}

int upload_claim(int volume, const char *key, upload_receipt_t *claim)
{
    journal_t journal;
    if (!upload_key_valid(key)) return 400;
    int fd = read_journal(volume, &journal, 0);
    if (fd < 0) return 503;
    int status = 409;
    for (unsigned i = 0; i < UPLOAD_RECEIPTS; ++i) {
        record_t *entry = &journal.entries[i];
        if (!entry->order || memcmp(key, entry->key, UPLOAD_KEY_LEN))
            continue;
        if (entry->status == UPLOAD_RETRYABLE) {
            entry->status = UPLOAD_UNCONFIRMED;
            if (!save(fd, i, entry)) {
                *claim = (upload_receipt_t){fd, i};
                return 0; /* retain lock through dispatch and result publication */
            }
            status = 503;
        } else if (entry->status == UPLOAD_ALREADY_QUEUED ||
                   entry->status == UPLOAD_REGISTERED) {
            status = (int)entry->status;
        }
        break;
    }
    close(fd);
    return status;
}

int upload_finish(upload_receipt_t *claim, upload_result_t result)
{
    /* The durable claim already blocks replay after an uncertain send. */
    int ok = result == UPLOAD_UNCONFIRMED;
    if (result == UPLOAD_RETRYABLE || result == UPLOAD_ALREADY_QUEUED ||
        result == UPLOAD_REGISTERED) {
        uint32_t status = (uint32_t)result;
        off_t offset = claim->slot * sizeof(record_t) + offsetof(record_t, status);
        ok = pwrite(claim->fd, &status, sizeof(status), offset) == sizeof(status) &&
             !fdatasync(claim->fd);
    }
    close(claim->fd);
    claim->fd = -1;
    return ok ? 0 : -1;
}
