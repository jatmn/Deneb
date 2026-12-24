/* SPDX-License-Identifier: MPL-2.0 */
#define _POSIX_C_SOURCE 200809L
#include "diagnostics_sd.h"
#include "sd_card.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#if !defined(DENEB_IMAGE_STORAGE) || defined(DENEB_PRINTSVC_STATUS_ONLY)
#error Persistent diagnostics require the full image service
#endif

/* Check the descriptor that will be changed, even if a name was replaced
 * after the initial directory check. Keep unrelated files on reused media. */
bool deneb_sd_log_file_valid(int dir, int fd, const struct stat *st, bool created)
{
    struct stat parent;
    if (!S_ISREG(st->st_mode) || st->st_nlink != 1 || st->st_uid != geteuid() ||
        (st->st_mode & 07777) != 0600 ||
        fstat(dir, &parent) || st->st_dev != parent.st_dev)
        return false;
    if (!st->st_size)
        return created;
    /* A component name can also occur in unrelated exported records. */
    char header[sizeof(DENEB_SD_LOG_HEADER) - 1];
    ssize_t n;
    do {
        n = pread(fd, header, sizeof(header), 0);
    } while (n < 0 && errno == EINTR);
    return n == (ssize_t)sizeof(header) && !memcmp(header, DENEB_SD_LOG_HEADER, sizeof(header));
}

static bool current_directory(const deneb_sd_lease_t *lease, int dir)
{
    struct stat data, logs, current;
    return !fstat(lease->volume, &data) && !fstat(dir, &logs) &&
           (logs.st_dev == data.st_dev ? deneb_sd_lease_current(lease)
                                        : deneb_sd_log_partition_current(lease, dir)) &&
           !fstatat(lease->volume, "deneb-logs", &current, AT_SYMLINK_NOFOLLOW) &&
           logs.st_dev == current.st_dev && logs.st_ino == current.st_ino;
}

#ifndef DENEB_STORAGE_SESSION
/* Only the writer changes the pin after startup. The producer tags each
 * packet without touching either filesystem on the controller loop. */
static int approval = -1;
static atomic_uint generation;
#endif

static int store_event(const deneb_diag_event_t *event, bool verify_write)
{
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    /* Only the writer waits here. On a loaded printer the card check takes
     * longer than a quick check allows. That must not lose the record. */
    if (deneb_sd_acquire_action(&lease, false))
        return -1;
#ifndef DENEB_STORAGE_SESSION
    if (approval < 0 || !deneb_sd_approval_current(approval)) {
        /* First enrollment or a replacement begins a new logging session.
         * Discard the triggering packet and all others queued before it. */
        if (approval >= 0)
            close(approval);
        approval = deneb_sd_pin_approval();
        atomic_fetch_add(&generation, 1);
        deneb_sd_release(&lease);
        return -1;
    }
#endif
    int rc = -1;
    int dir = openat(lease.volume, "deneb-logs",
                     O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir >= 0) {
        /* The lease is shared. Serialize rotation and scratch recovery
         * with the console probe until close(dir) releases this lock. */
        if (!flock(dir, LOCK_EX | LOCK_NB) && current_directory(&lease, dir)) {
            rc = deneb_diagnostics_write_sd_record(dir, event, verify_write);
            if (!rc && verify_write && (fsync(lease.volume) || !current_directory(&lease, dir)))
                rc = DENEB_SD_LOG_UNCONFIRMED;
        }
        close(dir);
    }
    deneb_sd_release(&lease);
    return rc;
}

#ifdef DENEB_STORAGE_SESSION
int deneb_sd_log_probe(void)
{
    static const char record[] = "event=storage_probe component=deneb-printsvc\n";
    deneb_diag_event_t event = { .length = sizeof(record) - 1 };
    memcpy(event.text, record, event.length);
    return store_event(&event, true);
}
#else
/* Keep card I/O off the serial loop, including lease acquisition and
 * recovery of interrupted records. The queue holds whole records only.
 * Drop new diagnostics under backpressure, never spill onto flash. */
static int queue[2] = { -1, -1 };
static atomic_int writer_active;
static atomic_uint rejected_attempts;

static void *run_writer(void *unused)
{
    (void)unused;
    deneb_diag_event_t event;
    bool reported = false, failed = false;
    for (;;) {
        unsigned session;
        struct iovec parts[] = {{&session, sizeof(session)}, {event.text, sizeof(event.text)}};
        struct msghdr packet = {.msg_iov = parts, .msg_iovlen = 2};
        ssize_t n = recvmsg(queue[1], &packet, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0)
            fputs("deneb-printsvc: diagnostics receiver failed, queued records may be lost\n", stderr);
        /* Report backpressure from the writer, including on shutdown.
         * The serial loop must never wait for stderr to drain. */
        unsigned rejected = atomic_exchange(&rejected_attempts, 0);
        if (rejected)
            fprintf(stderr, "deneb-printsvc: diagnostics queue rejected %u send attempt%s\n",
                    rejected, rejected == 1 ? "" : "s");
        if (n <= 0)
            break;
        if ((size_t)n <= sizeof(session) || (packet.msg_flags & MSG_TRUNC) ||
            session != atomic_load(&generation))
            continue;
        event.length = (size_t)n - sizeof(session);
        bool unavailable = store_event(&event, false) != 0;
        if (!reported || failed != unavailable) {
            fputs(unavailable ?
                  "deneb-printsvc: cannot save diagnostics, check microSD and log files\n" :
                  "deneb-printsvc: microSD diagnostics writable\n", stderr);
            reported = true;
            failed = unavailable;
        }
    }
    if (approval >= 0)
        close(approval);
    close(queue[1]);
    /* Last access to shared writer state. Only now can start reuse it. */
    atomic_store(&writer_active, 0);
    return NULL;
}

int deneb_sd_log_start(void)
{
    pthread_attr_t attr;
    pthread_t writer;
    if (atomic_load(&writer_active))
        return -1;
    /* Only the producer closes the sender. A failed receiver can leave
     * it open, but has already released its approval and receive socket. */
    deneb_sd_log_stop();
    if (pthread_attr_init(&attr))
        return -1;
    if (pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED) ||
        socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, queue)) {
        pthread_attr_destroy(&attr);
        return -1;
    }
    int bytes = 8192;
    approval = deneb_sd_pin_approval();
    atomic_store(&writer_active, 1);
    int failed = setsockopt(queue[0], SOL_SOCKET, SO_SNDBUF, &bytes, sizeof(bytes)) ||
                 pthread_create(&writer, &attr, run_writer, NULL);
    pthread_attr_destroy(&attr);
    if (!failed)
        return 0;
    if (approval >= 0)
        close(approval);
    close(queue[0]);
    close(queue[1]);
    queue[0] = queue[1] = -1;
    atomic_store(&writer_active, 0);
    return -1;
}

bool deneb_sd_log_running(void)
{
    return queue[0] >= 0 && atomic_load(&writer_active);
}

bool deneb_sd_log_enqueue(const deneb_diag_event_t *event)
{
    unsigned session = atomic_load(&generation);
    struct iovec parts[] = {{&session, sizeof(session)}, {(void *)event->text, event->length}};
    struct msghdr packet = {.msg_iov = parts, .msg_iovlen = 2};
    if (sendmsg(queue[0], &packet, MSG_DONTWAIT | MSG_NOSIGNAL) ==
        (ssize_t)(sizeof(session) + event->length))
        return true;
    atomic_fetch_add(&rejected_attempts, 1);
    return false;
}

void deneb_sd_log_stop(void)
{
    if (queue[0] < 0)
        return;
    close(queue[0]);
    queue[0] = -1;
    /* Allow 200 ms of sleeps, but never join a writer stuck in card I/O.
     * It owns the receiver and lease until it finishes or the process exits. */
    for (unsigned i = 0; i < 50 && atomic_load(&writer_active); ++i)
        nanosleep(&(struct timespec){ .tv_nsec = 4000000 }, NULL);
}
#endif
