/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_DIGITAL_FACTORY_TRANSFER_H
#define DENEB_DIGITAL_FACTORY_TRANSFER_H

#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef DENEB_DF_TRANSFER_FILE
#define DENEB_DF_TRANSFER_FILE "/tmp/deneb-df-transfer"
#endif

typedef enum {
    DENEB_DF_TRANSFER_NONE,
    DENEB_DF_TRANSFER_RECEIVING,
    DENEB_DF_TRANSFER_FAILED,
    DENEB_DF_TRANSFER_UNCONFIRMED /* The local service may already have the job. */
} deneb_df_transfer_t;

/* Local diagnostics only. Never infer printer state or permission to retry. */
typedef struct {
    uint32_t state;
    uint32_t since; /* CLOCK_MONOTONIC seconds */
} deneb_df_transfer_record_t;

static inline deneb_df_transfer_t deneb_df_transfer_read(void)
{
    int fd = open(DENEB_DF_TRANSFER_FILE, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return DENEB_DF_TRANSFER_NONE;
    struct stat st;
    struct timespec now;
    deneb_df_transfer_record_t record;
    int live = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == geteuid() &&
               st.st_nlink == 1 && !(st.st_mode & 077) && st.st_size == sizeof(record) &&
               read(fd, &record, sizeof(record)) == sizeof(record) &&
               flock(fd, LOCK_SH | LOCK_NB) < 0 && errno == EWOULDBLOCK;
    close(fd);
    if (!live || record.state < DENEB_DF_TRANSFER_RECEIVING ||
        record.state > DENEB_DF_TRANSFER_UNCONFIRMED ||
        clock_gettime(CLOCK_MONOTONIC, &now) || now.tv_sec < record.since)
        return DENEB_DF_TRANSFER_NONE;

    /* Bound even a stalled writer by the stock transfer window. */
    int ttl = record.state == DENEB_DF_TRANSFER_RECEIVING ? 2000 : 60;
    return now.tv_sec - record.since < ttl ? record.state : DENEB_DF_TRANSFER_NONE;
}

#endif
