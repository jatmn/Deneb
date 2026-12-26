/* SPDX-License-Identifier: MPL-2.0 */
#define _GNU_SOURCE
#include "sd_card.h"
#include "sd_card_prompt.h"
#include "background_action.h"
#include "print_job_file.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#if defined(DENEB_IMAGE_BOOT) && defined(DENEB_IMAGE_STORAGE) && !defined(DENEB_STATUS_ONLY)
#define SD_INTERACTIVE
#endif
#ifdef DENEB_SD_EXT4
#if !defined(DENEB_IMAGE_STORAGE) || !defined(DENEB_IMAGE_ADMIN) || defined(DENEB_STATUS_ONLY) || defined(DENEB_RAM_PREVIEW)
#error The SD executor is restricted to full administration workers
#endif
#define DENEB_SD_FORMAT_BACKEND format_ext4
#endif
#if defined(SD_INTERACTIVE) && (defined(DENEB_SD_EXT4) || defined(DENEB_SD_FORMAT_FIXTURE))
#include <pthread.h>
#include <stdatomic.h>
#define SD_FIRST_SETUP
#endif
#if defined(SD_INTERACTIVE) || defined(DENEB_SD_EXT4)
#include <sys/mount.h>
#include <linux/mount.h>
#endif

#ifndef DENEB_SD_ROOT
#define DENEB_SD_ROOT ""
#endif

#ifndef DENEB_SD_SCAN_TIMEOUT_MS
#define DENEB_SD_SCAN_TIMEOUT_MS 600000
#endif

#define SD_SYS DENEB_SD_ROOT "/sys/class/block/mmcblk0"
#define SD_DEVICE DENEB_SD_ROOT "/dev/mmcblk0"
#define SD_NUMBERS DENEB_SD_ROOT "/sys/dev/block"
#define SD_SETTINGS DENEB_SD_ROOT "/etc/deneb"
#define SD_RECEIPT SD_SETTINGS "/card.cid"
#define SD_LOCK DENEB_SD_ROOT "/tmp/deneb-maintenance.lock"
#define SD_MARKER_LOCK DENEB_SD_ROOT "/tmp/deneb-sd-marker.lock"
#define SD_DATA DENEB_SD_ROOT DENEB_PRINT_JOB_LOCAL_SCAN_DIR
#define SD_SPOOL DENEB_SD_ROOT DENEB_PRINT_JOB_SPOOL_DIR
#define SD_MIN_SECTORS (UINT64_C(4000000000) / 512)
#define SD_READ (O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK)

typedef char field_t[64];

/* Find a candidate in partition number order, regardless of readdir order. */
typedef struct {
    unsigned after;
    unsigned number;
    dev_t dev;
} partition_t;

/* One bounded, nonempty record, optionally newline-terminated. ENOENT on
 * the receipt is distinct from a corrupt or unreadable settings file. */
static int read_field_fd(int fd, field_t out, bool private)
{
    struct stat st;
    ssize_t len = -1;
    if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
        (!private || (st.st_uid == geteuid() &&
                      !(st.st_mode & 077) && st.st_nlink == 1))) {
        len = read(fd, out, sizeof(field_t));
        char extra;
        if (len > 0 && read(fd, &extra, 1) != 0)
            len = -1;
    }
    if (len <= 0 || (size_t)len == sizeof(field_t) || memchr(out, 0, len))
        return -1;
    if (out[len - 1] == '\n')
        --len;
    out[len] = 0;
    return len ? 0 : -1;
}

static int read_field(int dir, const char *name, field_t out, bool private)
{
    int fd = openat(dir, name, SD_READ);
    if (fd < 0)
        return errno == ENOENT ? 1 : -1;
    int result = read_field_fd(fd, out, private);
    close(fd);
    return result;
}

static int field(int dir, const char *name, field_t out)
{
    return read_field(dir, name, out, false);
}

static int settings_dir(void)
{
    int dir = open(SD_SETTINGS, SD_READ | O_DIRECTORY);
    if (dir < 0)
        return -1;
    struct stat st;
    if (fstat(dir, &st) || st.st_uid != geteuid() || (st.st_mode & 022)) {
        close(dir);
        errno = EACCES;
        return -1;
    }
    return dir;
}

static int receipt_field(field_t saved)
{
    int dir = settings_dir();
    if (dir < 0)
        return errno == ENOENT ? 1 : -1;
    int result = read_field(dir, "card.cid", saved, true);
    close(dir);
    return result;
}

static bool decimal(const char *s, uint64_t *value)
{
    if (!*s || strspn(s, "0123456789") != strlen(s))
        return false;
    errno = 0;
    *value = strtoull(s, NULL, 10);
    return errno == 0;
}

static bool read_dev(int dir, dev_t *device)
{
    field_t buf;
    if (field(dir, "dev", buf))
        return false;
    char *split = strchr(buf, ':');
    if (!split)
        return false;
    *split++ = 0;
    uint64_t major_id, minor_id;
    if (!decimal(buf, &major_id) || !decimal(split, &minor_id))
        return false;
    *device = makedev(major_id, minor_id);
    return major(*device) == major_id && minor(*device) == minor_id &&
           major_id != 0;
}

static bool valid_cid(field_t cid)
{
    if (strlen(cid) != 32)
        return false;
    for (int i = 0; i < 32; i++) {
        if (!isxdigit((unsigned char)cid[i]))
            return false;
        cid[i] = (char)tolower((unsigned char)cid[i]);
    }
    return strspn(cid, "0") != 32 && strspn(cid, "f") != 32;
}

/* A slow verification may finish after shutdown. Do not begin a write
 * or launch the formatter when the caller has already given up. */
static bool caller_present(int channel)
{
    struct pollfd pfd = {.fd = channel, .events = POLLIN};
    return poll(&pfd, 1, 0) == 0;
}

/* An empty prefix is not evidence of a blank card. Fail closed on a single
 * nonzero byte, a short read, or a timeout. Ordinary status checks never scan. */
static deneb_sd_state_t inspect_bytes(int fd, uint64_t bytes, int channel)
{
    unsigned char block[16384];
    if (!bytes)
        return DENEB_SD_UNKNOWN;
    while (bytes) {
        size_t n = bytes < sizeof(block) ? (size_t)bytes : sizeof(block);
        if ((channel >= 0 && !caller_present(channel)) || read(fd, block, n) != (ssize_t)n)
            return DENEB_SD_UNKNOWN;
        if (block[0] || memcmp(block, block + 1, n - 1))
            return DENEB_SD_NO_VOLUME;
        bytes -= n;
    }
    return DENEB_SD_EMPTY;
}

static deneb_sd_state_t scan_device(dev_t disk, uint64_t sectors)
{
    int fd = open(SD_DEVICE, SD_READ);
    if (fd < 0)
        return DENEB_SD_UNKNOWN;
    struct stat st;
    deneb_sd_state_t state = DENEB_SD_UNKNOWN;
    if (!fstat(fd, &st) && S_ISBLK(st.st_mode) && st.st_rdev == disk &&
        lseek(fd, 0, SEEK_END) == (off_t)(sectors * 512) &&
        lseek(fd, 0, SEEK_SET) == 0)
        state = inspect_bytes(fd, sectors * 512, -1);
    close(fd);
    return state;
}

/* Only the standalone --check-empty command requests this scan. A block
 * read can sleep indefinitely even with O_NONBLOCK. Keep the device in a
 * worker and wait on its Linux process descriptor, never on the device. */
static deneb_sd_state_t check_blank(int dir, uint64_t sectors)
{
    dev_t disk;
    if (!read_dev(dir, &disk))
        return DENEB_SD_UNKNOWN;
    pid_t child = fork();
    if (child < 0)
        return DENEB_SD_UNKNOWN;
    if (child == 0) {
        /* A wedged worker must not hold the caller's output pipes open. */
        close(STDIN_FILENO);
        close(STDOUT_FILENO);
        close(STDERR_FILENO);
        _exit(scan_device(disk, sectors));
    }

    int pidfd = syscall(SYS_pidfd_open, child, 0);
    int status;
    struct pollfd pfd = {.fd = pidfd, .events = POLLIN};
    if (pidfd >= 0 && poll(&pfd, 1, DENEB_SD_SCAN_TIMEOUT_MS) == 1 &&
        (pfd.revents & POLLIN)) {
        close(pidfd);
        if (waitpid(child, &status, WNOHANG) == child && WIFEXITED(status)) {
            int result = WEXITSTATUS(status);
            if (result == DENEB_SD_EMPTY || result == DENEB_SD_NO_VOLUME)
                return result;
        }
    } else {
        /* Uninterruptible kernel I/O can outlive SIGKILL. Never wait
         * indefinitely to reap it. The standalone parent exits next. */
        kill(child, SIGKILL);
        if (pidfd >= 0) {
            (void)poll(&pfd, 1, 100);
            close(pidfd);
        }
        (void)waitpid(child, &status, WNOHANG);
    }
    return DENEB_SD_UNKNOWN;
}

static bool writable_fd(int fd, dev_t dev)
{
    struct stat st;
    struct statvfs fs;
    return !fstat(fd, &st) && st.st_dev == dev &&
           !fstatvfs(fd, &fs) && !(fs.f_flag & ST_RDONLY) &&
           fs.f_bavail && faccessat(fd, ".", W_OK | X_OK, 0) == 0;
}

static bool writable_directory(const char *path, dev_t dev, bool optional)
{
    int fd = open(path, SD_READ | O_DIRECTORY);
    if (fd < 0)
        return optional && errno == ENOENT;
    bool ok = writable_fd(fd, dev);
    close(fd);
    return ok;
}

/* The first eight bytes of the reserved MBR boot area distinguish a
 * Deneb layout from an ordinary two-partition card. Never fall back to
 * using the log partition for data after an interrupted format. The
 * descriptor must be at the start of the disk. 1 for a Deneb layout, 0 for
 * an ordinary card, -1 for an unsupported marker or another device.
 * MARKER_UNKNOWN when the marker was not read, or not in time: a later
 * read can succeed. */
#define MARKER_UNKNOWN (-2)

static int layout_tag(int fd, dev_t disk)
{
    char tag[8];
    struct stat st;
    if (fstat(fd, &st) || !S_ISBLK(st.st_mode) || st.st_rdev != disk)
        return -1;
    if (read(fd, tag, sizeof(tag)) != sizeof(tag))
        return MARKER_UNKNOWN;
    if (memcmp(tag, "DENEBSD", 7))
        return 0;
    return tag[7] == '1' ? 1 : -1;
}

static int read_layout_marker(dev_t disk)
{
    int fd = open(SD_DEVICE, SD_READ);
    if (fd < 0)
        return MARKER_UNKNOWN;
    int result = layout_tag(fd, disk);
    close(fd);
    return result;
}

/* A task in block I/O can delay reaping its entire thread group. Isolate
 * the device and drop every inherited lease, socket and pipe before open.
 * Only the worker waits for this child, so caller exit remains independent
 * and a late probe is reaped even if there are no further inspections. */
static int probe_layout_marker(dev_t disk, struct timespec until)
{
    /* Serialize probes across services and short-lived status commands.
     * Only the worker waits on the lock. A request can expire while another
     * process owns it, so check the deadline again before creating a child. */
    int slot = open(SD_MARKER_LOCK, SD_READ | O_CREAT, 0600);
    if (slot < 0)
        return MARKER_UNKNOWN;
    struct stat st;
    struct timespec now;
    if (fstat(slot, &st) || !S_ISREG(st.st_mode) || st.st_nlink != 1 ||
        st.st_uid != geteuid() || flock(slot, LOCK_EX) ||
        clock_gettime(CLOCK_MONOTONIC, &now) || now.tv_sec > until.tv_sec ||
        (now.tv_sec == until.tv_sec && now.tv_nsec >= until.tv_nsec)) {
        close(slot);
        return MARKER_UNKNOWN;
    }
    pid_t child = fork();
    if (!child) {
        /* Retain only the probe lock through device close. Never keep
         * the maintenance lock, even when called under an active lease. */
        if (dup2(slot, STDIN_FILENO) < 0 || syscall(SYS_close_range, 1U, ~0U, 0))
            _exit(3);
        int result = read_layout_marker(disk);
        _exit(result == MARKER_UNKNOWN ? 3 : result < 0 ? 2 : result);
    }
    close(slot);
    if (child < 0)
        return MARKER_UNKNOWN;
    int status;
    pid_t done;
    do {
        done = waitpid(child, &status, 0);
    } while (done < 0 && errno == EINTR);
    if (done != child || !WIFEXITED(status) || WEXITSTATUS(status) > 2)
        return MARKER_UNKNOWN;
    return WEXITSTATUS(status) == 2 ? -1 : WEXITSTATUS(status);
}

/* Serve recurring checks in arrival order. A caller owns its request until
 * it is removed under the lock. Copy the device and deadline before I/O. */
struct marker_request {
    struct marker_request *next;
    struct timespec until;
    dev_t disk;
    int result;
    bool done;
};

static struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    enum { MARKER_OFF, MARKER_IDLE, MARKER_READING, MARKER_EXPIRED } state;
    struct marker_request *first;
} marker = {.lock = PTHREAD_MUTEX_INITIALIZER};

static void *marker_worker(void *unused)
{
    (void)unused;
    pthread_mutex_lock(&marker.lock);
    for (;;) {
        while (!marker.first)
            pthread_cond_wait(&marker.changed, &marker.lock);
        dev_t disk = marker.first->disk;
        struct timespec until = marker.first->until;
        marker.state = MARKER_READING;
        pthread_mutex_unlock(&marker.lock);
        int result = probe_layout_marker(disk, until);
        pthread_mutex_lock(&marker.lock);
        if (marker.state != MARKER_EXPIRED) {
            marker.first->result = result;
            marker.first->done = true;
            marker.first = marker.first->next;
        }
        marker.state = MARKER_IDLE;
        pthread_cond_broadcast(&marker.changed);
    }
    return NULL;
}

static bool start_marker_worker(void)
{
    pthread_condattr_t attr;
    if (pthread_condattr_init(&attr))
        return false;
    bool ok = !pthread_condattr_setclock(&attr, CLOCK_MONOTONIC) &&
              !pthread_cond_init(&marker.changed, &attr);
    pthread_condattr_destroy(&attr);
    if (!ok)
        return false;
    pthread_t thread;
    if (pthread_create(&thread, NULL, marker_worker, NULL)) {
        pthread_cond_destroy(&marker.changed);
        return false;
    }
    pthread_detach(thread);
    marker.state = MARKER_IDLE;
    return true;
}

/* The panel, a running print and repeated checks cannot wait for a busy
 * card. An action that somebody asked for can: a card may stay busy for some
 * hundred milliseconds after a large write, and refusing then loses the job.
 * Its limit is the second that a command reply may take as well. */
#ifndef MARKER_CHECK_MS
#define MARKER_CHECK_MS 25
#endif
#define MARKER_ACTION_MS 1000

/* Set while this thread takes a lease for an action: the end of its wait. */
static _Thread_local struct timespec action_until;
/* Set while this thread takes a lease that another thread will confirm. */
static _Thread_local bool leave_unread;

static bool deadline(struct timespec *until, long ms)
{
    if (clock_gettime(CLOCK_MONOTONIC, until))
        return false;
    until->tv_sec += ms / 1000;
    until->tv_nsec += ms % 1000 * 1000000L;
    if (until->tv_nsec >= 1000000000L) {
        until->tv_sec++;
        until->tv_nsec -= 1000000000L;
    }
    return true;
}

static int layout_marker(dev_t disk)
{
    /* Share one budget between contention and the read itself. */
    struct timespec until;
    if (!deadline(&until, MARKER_CHECK_MS))
        return MARKER_UNKNOWN;
    bool action = action_until.tv_sec > until.tv_sec ||
                  (action_until.tv_sec == until.tv_sec && action_until.tv_nsec > until.tv_nsec);
    if (action)
        until = action_until;
    struct marker_request request = {.disk = disk, .until = until, .result = MARKER_UNKNOWN};
    /* A cancelled wait must not strand the mutex or a stack request. */
    int cancel, rc = 0;
    if (pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &cancel))
        return MARKER_UNKNOWN;
    pthread_mutex_lock(&marker.lock);
    /* While a late read is still in the device, a check fails at once. An
     * action waits for its end and then gets a read of its own. */
    if ((marker.state == MARKER_EXPIRED && !action) ||
        (marker.state == MARKER_OFF && !start_marker_worker()))
        goto out;
    struct marker_request **slot = &marker.first;
    while (*slot)
        slot = &(*slot)->next;
    *slot = &request;
    if (marker.state == MARKER_IDLE)
        pthread_cond_broadcast(&marker.changed);
    while (!request.done && (action || marker.state != MARKER_EXPIRED) && !rc)
        rc = pthread_cond_timedwait(&marker.changed, &marker.lock, &until);
    if (!request.done) {
        /* Discard an in-flight read even if another caller is waiting for
         * the same disk. No new probes may start until the child exits. */
        if (marker.first == &request && marker.state == MARKER_READING) {
            marker.state = MARKER_EXPIRED;
            pthread_cond_broadcast(&marker.changed);
        }
        slot = &marker.first;
        while (*slot != &request)
            slot = &(*slot)->next;
        *slot = request.next;
    }
out:
    pthread_mutex_unlock(&marker.lock);
    pthread_setcancelstate(cancel, NULL);
    return rc ? MARKER_UNKNOWN : request.result;
}

static bool read_sequence(uint64_t *seq)
{
    field_t text;
    return !field(AT_FDCWD, SD_SYS "/diskseq", text) && decimal(text, seq) && *seq;
}

/* A format needs the exclusive maintenance lock. While this process holds
 * a lease, the marker of the card in the slot cannot change, so one read
 * serves every check until the last lease ends. Another card has another
 * disk sequence. Without a sequence, every check reads the marker. */
static struct {
    pthread_mutex_t lock;
    unsigned leases;
    uint64_t hold; /* changes when the first lease begins and the last one ends */
    uint64_t seq;  /* 0 while no marker is kept */
    dev_t disk;
    int marker;
} held = {.lock = PTHREAD_MUTEX_INITIALIZER};

/* Only while the shared maintenance lock of that lease is held. */
static void count_lease(bool begin)
{
    pthread_mutex_lock(&held.lock);
    if (begin ? !held.leases++ : held.leases && !--held.leases) {
        held.hold++;
        held.seq = 0;
    }
    pthread_mutex_unlock(&held.lock);
}

#ifdef DENEB_SD_FORMAT_BACKEND
/* Set by a format thread whose device process confirmed the completion
 * marker. That thread still holds maintenance until it clears this, so
 * its acceptance checks never reopen the released card. */
static _Thread_local struct format_marker {
    dev_t disk;
    uint64_t seq;
} confirmed;
#endif

static int card_marker(dev_t disk)
{
    uint64_t seq, end;
    if (!read_sequence(&seq))
        return layout_marker(disk);
#ifdef DENEB_SD_FORMAT_BACKEND
    if (confirmed.disk == disk && confirmed.seq == seq)
        return 1;
#endif
    pthread_mutex_lock(&held.lock);
    uint64_t hold = held.hold;
    int result = held.disk == disk && held.seq == seq ? held.marker : MARKER_UNKNOWN;
    pthread_mutex_unlock(&held.lock);
    if (result != MARKER_UNKNOWN)
        return result;
    result = layout_marker(disk);
    /* Keep only a supported marker, and only if the same hold and the same
     * card lasted for the whole read. */
    if (result >= 0 && read_sequence(&end) && end == seq) {
        pthread_mutex_lock(&held.lock);
        if (held.leases && held.hold == hold) {
            held.disk = disk;
            held.seq = seq;
            held.marker = result;
        }
        pthread_mutex_unlock(&held.lock);
    }
    return result;
}

static bool plan_layout(const deneb_sd_info_t *info, deneb_sd_layout_t *layout);
static bool mounted_layout(const deneb_sd_info_t *info, const deneb_sd_layout_t *layout);

/* Only the volume actually backing the application's paths is eligible.
 * A writable directory on the internal overlay must never pass. */
static deneb_sd_state_t inspect_card(DIR *card, deneb_sd_info_t *out, bool deep,
                                     field_t cid, char *previous, partition_t *next)
{
    int dir = dirfd(card);
    field_t value, saved;
    dev_t disk;
    if (field(dir, "device/type", value) || strcmp(value, "SD") ||
        !read_dev(dir, &disk) ||
        field(dir, "size", value) || !decimal(value, &out->sectors) ||
        !out->sectors || out->sectors > INT64_MAX / 512 ||
        field(dir, "device/cid", cid) || !valid_cid(cid))
        return DENEB_SD_UNKNOWN;
    if (out->sectors < SD_MIN_SECTORS)
        return DENEB_SD_TOO_SMALL;

    int receipt = receipt_field(saved);
    if (receipt < 0 || (!receipt && !valid_cid(saved)))
        return DENEB_SD_UNKNOWN;
    if (previous) {
        /* A replacement must differ from an existing, valid receipt. */
        if (receipt || !strcmp(cid, saved))
            return DENEB_SD_UNKNOWN;
        memcpy(previous, saved, 33);
    } else if (!receipt && strcmp(cid, saved)) {
        return DENEB_SD_CHANGED;
    }
    if (field(dir, "ro", value))
        return DENEB_SD_UNKNOWN;
    if (strcmp(value, "0"))
        return !strcmp(value, "1") ? DENEB_SD_READ_ONLY : DENEB_SD_UNKNOWN;

    const char prefix[] = "mmcblk0p";
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(card);
        if (!entry) {
            if (errno)
                return DENEB_SD_UNKNOWN;
            break;
        }
        if (strncmp(entry->d_name, prefix, sizeof(prefix) - 1))
            continue;
        uint64_t index;
        const char *number = entry->d_name + sizeof(prefix) - 1;
        if (*number == '0' || !decimal(number, &index) || index > 255)
            return DENEB_SD_UNKNOWN;
        /* opendir followed the class link to the disk. Its children are
         * real directories. Follow the corresponding class partition link
         * separately and verify it names this exact child of the disk. */
        int part = openat(dir, entry->d_name, SD_READ | O_DIRECTORY);
        if (part < 0)
            return DENEB_SD_UNKNOWN;
        dev_t device;
        struct stat child, linked;
        char path[sizeof(SD_SYS) + 12];
        snprintf(path, sizeof(path), SD_SYS "p%u", (unsigned)index);
        bool valid = !fstat(part, &child) && !stat(path, &linked) &&
                     child.st_dev == linked.st_dev && child.st_ino == linked.st_ino &&
                     !field(part, "partition", value) && !strcmp(value, number) &&
                     read_dev(part, &device) && device != disk && !field(part, "ro", value);
        close(part);
        if (!valid || (strcmp(value, "0") && strcmp(value, "1")))
            return DENEB_SD_UNKNOWN;
        out->partitions++;
        if (strcmp(value, "0"))
            continue;
        if (next && index > next->after && (!next->number || index < next->number)) {
            next->number = (unsigned)index;
            next->dev = device;
        }
        if (!writable_directory(SD_DATA, device, false) ||
            !writable_directory(SD_SPOOL, device, true))
            continue;
        if (out->data_partition)
            return DENEB_SD_UNKNOWN;
        out->data_partition = (unsigned)index;
    }
    if (!out->partitions && deep)
        return check_blank(dir, out->sectors);
    if (!out->data_partition)
        return DENEB_SD_NO_VOLUME;
    /* A restart between the two moves can leave just the print partition
     * mounted, with an ordinary directory where the log mount belongs. */
    int split = leave_unread ? 0 : card_marker(disk);
    deneb_sd_layout_t layout;
    if (split < 0 || (split && (!plan_layout(out, &layout) || !mounted_layout(out, &layout))))
        return DENEB_SD_UNKNOWN;
    if (previous)
        return DENEB_SD_CHANGED;
    return receipt ? DENEB_SD_FIRST_USE : DENEB_SD_READY;
}

static deneb_sd_state_t inspect_next(deneb_sd_info_t *out, bool check_empty,
                                     field_t cid, char *previous, partition_t *next)
{
    deneb_sd_info_t info = {0};
    DIR *card = opendir(SD_SYS);
    deneb_sd_state_t state = DENEB_SD_UNKNOWN;
    if (card) {
        struct stat before, after;
        state = inspect_card(card, &info, check_empty, cid, previous, next);
        if (fstat(dirfd(card), &before) || stat(SD_SYS, &after) ||
            before.st_dev != after.st_dev || before.st_ino != after.st_ino)
            state = DENEB_SD_UNKNOWN;
        closedir(card);
    } else if (errno == ENOENT)
        state = DENEB_SD_MISSING;
    if (out)
        *out = info;
    return state;
}

static deneb_sd_state_t inspect(deneb_sd_info_t *out, bool check_empty,
                                field_t cid, char *previous)
{
    return inspect_next(out, check_empty, cid, previous, NULL);
}

deneb_sd_state_t deneb_sd_inspect(deneb_sd_info_t *out, bool check_empty)
{
    field_t cid;
    return inspect(out, check_empty, cid, NULL);
}

deneb_sd_state_t deneb_sd_report(void)
{
    int lock = deneb_background_action_share(SD_LOCK);
    if (lock < 0)
        return DENEB_SD_UNKNOWN;
    deneb_sd_state_t state = deneb_sd_inspect(NULL, false);
    close(lock);
    return state;
}

static bool plan_layout(const deneb_sd_info_t *info, deneb_sd_layout_t *layout)
{
    if (info->sectors < SD_MIN_SECTORS || info->sectors > UINT32_MAX)
        return false;
    /* Leave one MiB for the partition table and alignment. Keep the full
     * tail, even when the reported disk size is not MiB-aligned. */
    layout->log_start = 2048;
    layout->log_sectors = 2097152;
    layout->data_start = layout->log_start + layout->log_sectors;
    layout->data_sectors = info->sectors - layout->data_start;
    return true;
}

bool deneb_sd_preview(deneb_sd_state_t state, const deneb_sd_info_t *info,
                      deneb_sd_layout_t *layout)
{
    *layout = (deneb_sd_layout_t){0};
    return state == DENEB_SD_EMPTY && !info->partitions && !info->data_partition &&
           plan_layout(info, layout);
}

static bool format_candidate(deneb_sd_info_t *info, field_t cid, deneb_sd_layout_t *layout)
{
    *layout = (deneb_sd_layout_t){0};
    field_t previous;
    deneb_sd_state_t state = inspect(info, false, cid, NULL);
    if (state == DENEB_SD_CHANGED)
        state = inspect(info, false, cid, previous);
    return (state == DENEB_SD_READY || state == DENEB_SD_FIRST_USE ||
            state == DENEB_SD_CHANGED || state == DENEB_SD_NO_VOLUME) &&
           plan_layout(info, layout);
}

bool deneb_sd_format_plan(deneb_sd_layout_t *layout)
{
    *layout = (deneb_sd_layout_t){0};
    int lock = deneb_background_action_exclusive(SD_LOCK);
    if (lock < 0)
        return false;
    deneb_sd_info_t info;
    field_t cid;
    bool ok = format_candidate(&info, cid, layout);
    close(lock);
    return ok;
}

static bool same_volume(int fd)
{
    struct stat pinned, current;
    return !fstat(fd, &pinned) &&
           !fstatat(AT_FDCWD, SD_DATA, &current, AT_SYMLINK_NOFOLLOW) &&
           pinned.st_dev == current.st_dev && pinned.st_ino == current.st_ino;
}

static bool partition_device(const char *path, uint64_t start, uint64_t sectors,
                             dev_t *dev)
{
    int dir = open(path, SD_READ | O_DIRECTORY);
    if (dir < 0)
        return false;
    field_t text;
    uint64_t n;
    bool ok = !field(dir, "start", text) && decimal(text, &n) && n == start &&
              !field(dir, "size", text) && decimal(text, &n) && n == sectors &&
              !field(dir, "ro", text) && !strcmp(text, "0") &&
              read_dev(dir, dev);
    close(dir);
    return ok;
}

static bool layout_devices(const deneb_sd_layout_t *layout, dev_t *logs, dev_t *data)
{
    return partition_device(SD_SYS "/mmcblk0p1", layout->log_start, layout->log_sectors, logs) &&
           partition_device(SD_SYS "/mmcblk0p2", layout->data_start, layout->data_sectors, data) &&
           *logs != *data;
}

static bool matches_layout(const deneb_sd_info_t *info, const deneb_sd_layout_t *layout,
                           int volume, int logs)
{
    dev_t log_dev, data_dev;
    return info->partitions == 2 && info->data_partition == 2 &&
           layout_devices(layout, &log_dev, &data_dev) &&
           writable_fd(logs, log_dev) && writable_fd(volume, data_dev);
}

static bool mounted_layout(const deneb_sd_info_t *info, const deneb_sd_layout_t *layout)
{
    int volume = open(SD_DATA, SD_READ | O_DIRECTORY);
    if (volume < 0)
        return false;
    int logs = openat(volume, "deneb-logs", SD_READ | O_DIRECTORY);
    bool valid = logs >= 0 && matches_layout(info, layout, volume, logs);
    if (logs >= 0)
        close(logs);
    close(volume);
    return valid;
}

/* A separate log mount must match both partitions of the accepted card.
 * No mount, enrollment or formatting is performed here. */
bool deneb_sd_log_partition_current(const deneb_sd_lease_t *lease, int logs)
{
    deneb_sd_info_t info;
    deneb_sd_layout_t layout;
    return lease->lock >= 0 && lease->volume >= 0 && logs >= 0 &&
           deneb_sd_inspect(&info, false) == DENEB_SD_READY && same_volume(lease->volume) &&
           plan_layout(&info, &layout) && matches_layout(&info, &layout, lease->volume, logs) &&
           deneb_sd_lease_current(lease);
}

#if defined(SD_INTERACTIVE) || defined(DENEB_SD_EXT4)
#include "sd_card_mount.h"
#endif

static bool replacement_matches(const char *cid, const char *previous, int volume)
{
    field_t current, saved;
    return inspect(NULL, false, current, saved) == DENEB_SD_CHANGED &&
           !strcmp(cid, current) && !strcmp(previous, saved) && same_volume(volume);
}

/* Both paths recheck after flushing the temporary receipt. First use can
 * only create a receipt. Replacement requires the exclusive lock and the
 * exact old and new identities from the prompt. */
static deneb_sd_state_t publish_receipt(const char *cid, const char *previous, int volume)
{
    field_t current;
    int dir = settings_dir();
    if (dir < 0)
        return DENEB_SD_UNKNOWN;
    bool ok = false;
    char name[64];
    snprintf(name, sizeof(name), ".card-%ld.tmp", (long)getpid());
    int fd = openat(dir, name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd >= 0) {
        bool written = write(fd, cid, 32) == 32 && !fsync(fd);
        if (!close(fd) && written) {
            if (previous) {
                ok = replacement_matches(cid, previous, volume) &&
                     !renameat(dir, name, dir, "card.cid");
            } else if (inspect(NULL, false, current, NULL) == DENEB_SD_FIRST_USE &&
                       !strcmp(cid, current)) {
                ok = !linkat(dir, name, dir, "card.cid", 0) || errno == EEXIST;
            }
        }
        if ((!previous || !ok) && unlinkat(dir, name, 0))
            ok = false;
        if (fsync(dir))
            ok = false;
    }
    close(dir);
    if (!ok)
        return DENEB_SD_UNKNOWN;
    deneb_sd_state_t state = inspect(NULL, false, current, NULL);
    if ((state == DENEB_SD_READY && strcmp(cid, current)) ||
        (previous && (state != DENEB_SD_READY || !same_volume(volume))))
        return DENEB_SD_UNKNOWN;
    return state;
}

static deneb_sd_state_t accept_first(const char *expected)
{
    field_t cid;
    deneb_sd_state_t state = inspect(NULL, false, cid, NULL);
    if (expected && (state == DENEB_SD_FIRST_USE || state == DENEB_SD_READY) &&
        strcmp(expected, cid))
        return DENEB_SD_UNKNOWN;
    if (state != DENEB_SD_FIRST_USE)
        return state;
    if (mkdir(SD_SETTINGS, 0700) && errno != EEXIST)
        return DENEB_SD_UNKNOWN;
    return publish_receipt(cid, NULL, -1);
}

#if defined(DENEB_SD_FORMAT_FIXTURE) || defined(DENEB_SD_FORMAT_BACKEND)
#include "sd_card_format.h"
#endif

int deneb_sd_format_lock(void)
{
    return deneb_background_action_exclusive(SD_LOCK);
}

/* No shipping image enables the experimental executor. */
#ifdef DENEB_SD_FORMAT_BACKEND
#ifdef DENEB_SD_EXT4
#include "sd_card_ext4.h"
#else
bool DENEB_SD_FORMAT_BACKEND(void *ctx, format_step_t step, uint64_t diskseq,
                             const deneb_sd_layout_t *layout);
#endif

bool deneb_sd_format_supported(void)
{
#ifdef DENEB_SD_EXT4
    return access(SD_MKE2FS, X_OK) == 0;
#else
    return true;
#endif
}

uint64_t deneb_sd_format_offer(deneb_sd_layout_t *layout)
{
    if (!deneb_sd_format_supported()) {
        format_token = 0;
        *layout = (deneb_sd_layout_t){0};
        return 0;
    }
    return offer_format(layout);
}

deneb_sd_state_t deneb_sd_format(uint64_t token, int lock)
{
#ifdef DENEB_SD_EXT4
    struct format_context ctx = {.published = -1, .lock = lock};
    bool ok = execute_confirmed(token, lock, format_ext4, &ctx);
    ok = stop_format_io(&ctx) && ok;
    deneb_sd_state_t result = ok ? deneb_sd_inspect(NULL, false) : DENEB_SD_UNKNOWN;
    confirmed = (struct format_marker){0};
    finish_mount(ctx.published, result);
    return result;
#else
    if (!execute_confirmed(token, lock, DENEB_SD_FORMAT_BACKEND, NULL))
        return DENEB_SD_UNKNOWN;
    return deneb_sd_inspect(NULL, false);
#endif
}
#else
bool deneb_sd_format_supported(void)
{
    return false;
}

uint64_t deneb_sd_format_offer(deneb_sd_layout_t *layout)
{
    *layout = (deneb_sd_layout_t){0};
    return 0;
}

deneb_sd_state_t deneb_sd_format(uint64_t token, int lock)
{
    (void)token;
    (void)lock;
    return DENEB_SD_UNKNOWN;
}
#endif

/* The single-threaded UI holds one offer. Neither identity appears in the
 * token. Runtime admission and ordinary inspection never create offers. */
static struct {
    field_t cid, previous;
    uint64_t token, reformat, diskseq;
} offer;

uint64_t deneb_sd_replacement_choices(uint64_t *reformat)
{
    static uint64_t generation;
    offer.token = offer.reformat = 0;
#ifdef DENEB_SD_FORMAT_BACKEND
    uint64_t end;
    bool tracked = reformat && read_sequence(&offer.diskseq);
#endif
    deneb_sd_state_t state = inspect(NULL, false, offer.cid, offer.previous);
#ifdef SD_INTERACTIVE
    if (state == DENEB_SD_NO_VOLUME && select_volume(offer.cid, offer.previous, NULL) > 0)
        state = DENEB_SD_CHANGED;
#endif
    if (state == DENEB_SD_CHANGED || state == DENEB_SD_NO_VOLUME) {
        if (++generation == 0)
            ++generation;
        if (state == DENEB_SD_CHANGED)
            offer.token = generation;
#ifdef DENEB_SD_FORMAT_BACKEND
        if (tracked && read_sequence(&end) && end == offer.diskseq)
            offer.reformat = generation;
#endif
    }
    if (reformat)
        *reformat = offer.reformat;
    return offer.token;
}

uint64_t deneb_sd_offer_replacement(void)
{
    return deneb_sd_replacement_choices(NULL);
}

bool deneb_sd_replacement_matches(uint64_t replacement, uint64_t format)
{
    if (!replacement || replacement != offer.reformat)
        return false;
    offer.reformat = offer.token = 0;
#ifdef DENEB_SD_FORMAT_BACKEND
    return format && format == format_token && offer.diskseq == proposed.diskseq &&
           !strcmp(offer.cid, proposed.cid) && !strcmp(offer.previous, proposed.saved);
#else
    (void)format;
    return false;
#endif
}

deneb_sd_state_t deneb_sd_accept_replacement(uint64_t token)
{
    if (!token || offer.token != token)
        return DENEB_SD_UNKNOWN;
    offer.token = offer.reformat = 0;
    int lock = deneb_background_action_exclusive(SD_LOCK);
    if (lock < 0)
        return DENEB_SD_UNKNOWN;
    deneb_sd_state_t state = DENEB_SD_UNKNOWN;
#ifdef SD_INTERACTIVE
    int published = -1;
    (void)select_volume(offer.cid, offer.previous, &published);
#endif
    int volume = open(SD_DATA, SD_READ | O_DIRECTORY);
    if (volume >= 0) {
        if (replacement_matches(offer.cid, offer.previous, volume))
            state = publish_receipt(offer.cid, offer.previous, volume);
        close(volume);
    }
#ifdef SD_INTERACTIVE
    finish_mount(published, state);
#endif
    close(lock);
    return state;
}

#ifdef SD_FIRST_SETUP
/* UI startup and the setup/Print prompts are the only callers. Transfer
 * the exclusive maintenance lock to one detached worker. It owns its
 * snapshot independently of the confirmed reformat offer. */
static atomic_bool preparing;
static format_card_t first;
static int first_lock;

static void *prepare_first(void *unused)
{
    (void)unused;
    struct format_context ctx = {.published = -1, .lock = first_lock, .first = &first};
    bool ok = first_target(&ctx) && execute_locked(&first, DENEB_SD_FORMAT_BACKEND, &ctx);
    ok = stop_format_io(&ctx) && ok;
    confirmed = (struct format_marker){0};
    finish_mount(ctx.published, ok ? DENEB_SD_READY : DENEB_SD_UNKNOWN);
    close(ctx.lock);
    atomic_store(&preparing, false);
    return NULL;
}

static bool start_first(int lock, const char *cid, uint64_t insertion)
{
    static uint64_t attempted;
    if (!insertion || insertion == attempted || !deneb_sd_format_supported() ||
        !format_snapshot(&first) || first.diskseq != insertion || strcmp(cid, first.cid) ||
        first.info.partitions || first.saved[0])
        return false;
    pthread_attr_t attr;
    pthread_t worker;
    if (pthread_attr_init(&attr))
        return false;
    first_lock = lock;
    attempted = insertion;
    atomic_store(&preparing, true);
    bool ok = !pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED) &&
              !pthread_create(&worker, &attr, prepare_first, NULL);
    pthread_attr_destroy(&attr);
    if (!ok)
        atomic_store(&preparing, false);
    return ok;
}
#endif

deneb_sd_state_t deneb_sd_prepare(void)
{
#ifdef SD_INTERACTIVE
    field_t cid;
    deneb_sd_info_t info;
#ifdef SD_FIRST_SETUP
    if (atomic_load(&preparing))
        return DENEB_SD_PREPARING;
    uint64_t insertion;
    if (!read_sequence(&insertion))
        insertion = 0;
#endif
    deneb_sd_state_t found = inspect(&info, false, cid, NULL);
    if ((found == DENEB_SD_NO_VOLUME || found == DENEB_SD_CHANGED) && volume_removed()) {
        int lock = deneb_background_action_exclusive(SD_LOCK);
        if (lock < 0)
            return DENEB_SD_UNKNOWN;
        detach_removed();
        close(lock);
        found = inspect(&info, false, cid, NULL);
    }
    if (found == DENEB_SD_NO_VOLUME) {
        int lock = deneb_background_action_exclusive(SD_LOCK);
        if (lock < 0)
            return DENEB_SD_UNKNOWN;
#ifdef SD_FIRST_SETUP
        if (!info.partitions) {
            if (start_first(lock, cid, insertion))
                return DENEB_SD_PREPARING;
            close(lock);
            return DENEB_SD_NO_VOLUME;
        }
#endif
        int published = -1;
        deneb_sd_state_t state = DENEB_SD_UNKNOWN;
        if (select_volume(cid, NULL, &published) >= 0)
            state = accept_first(cid);
        finish_mount(published, state);
        close(lock);
        return state;
    }
#endif
    int fd = deneb_background_action_share(SD_LOCK);
    if (fd < 0)
        return DENEB_SD_UNKNOWN;
    deneb_sd_state_t state = accept_first(NULL);
    close(fd);
    return state;
}

void deneb_sd_release(deneb_sd_lease_t *lease)
{
    if (lease->volume >= 0)
        close(lease->volume);
    if (lease->lock >= 0) {
        /* Forget the marker before a format can start. */
        count_lease(false);
        close(lease->lock);
    }
    *lease = (deneb_sd_lease_t)DENEB_SD_LEASE_INIT;
}

static int acquire_volume(deneb_sd_lease_t *lease, bool enroll)
{
    *lease = (deneb_sd_lease_t)DENEB_SD_LEASE_INIT;
    lease->lock = deneb_background_action_share(SD_LOCK);
    if (lease->lock < 0)
        return DENEB_SD_LEASE_UNAVAILABLE;
    count_lease(true);
    lease->volume = open(SD_DATA, SD_READ | O_DIRECTORY);
    deneb_sd_state_t state = DENEB_SD_UNKNOWN;
    if (lease->volume >= 0)
        state = enroll && !leave_unread ? accept_first(NULL) : deneb_sd_inspect(NULL, false);
    else if (!enroll && errno == ENOENT)
        state = deneb_sd_inspect(NULL, false);
    if (leave_unread && enroll && state == DENEB_SD_FIRST_USE)
        state = DENEB_SD_READY; /* The confirmation accepts it. */
    if (state != DENEB_SD_READY || lease->volume < 0 || !same_volume(lease->volume)) {
        deneb_sd_release(lease);
        if (state == DENEB_SD_READ_ONLY)
            return DENEB_SD_LEASE_READ_ONLY;
        return state == DENEB_SD_MISSING ? DENEB_SD_LEASE_ABSENT : DENEB_SD_LEASE_UNAVAILABLE;
    }
    return 0;
}

int deneb_sd_acquire(deneb_sd_lease_t *lease)
{
    return acquire_volume(lease, true) ? -1 : 0;
}

int deneb_sd_acquire_ready(deneb_sd_lease_t *lease)
{
    return acquire_volume(lease, false);
}

int deneb_sd_acquire_action(deneb_sd_lease_t *lease, bool enroll)
{
    if (!deadline(&action_until, MARKER_ACTION_MS))
        action_until = (struct timespec){0};
    int result = acquire_volume(lease, enroll);
    action_until = (struct timespec){0};
    return result;
}

int deneb_sd_acquire_unread(deneb_sd_lease_t *lease, bool enroll)
{
    leave_unread = true;
    int result = acquire_volume(lease, enroll);
    leave_unread = false;
    return result;
}

bool deneb_sd_confirm_action(const deneb_sd_lease_t *lease, bool enroll)
{
    if (!deadline(&action_until, MARKER_ACTION_MS))
        action_until = (struct timespec){0};
    deneb_sd_state_t state = enroll ? accept_first(NULL) : deneb_sd_inspect(NULL, false);
    action_until = (struct timespec){0};
    return state == DENEB_SD_READY && same_volume(lease->volume);
}

bool deneb_sd_lease_current(const deneb_sd_lease_t *lease)
{
    return lease->lock >= 0 && lease->volume >= 0 &&
           deneb_sd_inspect(NULL, false) == DENEB_SD_READY && same_volume(lease->volume);
}

/* Receipts are replaced atomically on explicit approval. Hold the inode
 * across an outage so a retry can never migrate to a newly approved card. */
int deneb_sd_pin_approval(void)
{
    int dir = settings_dir();
    if (dir < 0)
        return -1;
    int fd = openat(dir, "card.cid", SD_READ);
    close(dir);
    field_t saved;
    if (fd >= 0 && (read_field_fd(fd, saved, true) || !valid_cid(saved))) {
        close(fd);
        return -1;
    }
    return fd;
}

bool deneb_sd_approval_current(int pin)
{
    int current = deneb_sd_pin_approval();
    if (current < 0)
        return false;
    struct stat a, b;
    bool same = !fstat(pin, &a) && !fstat(current, &b) &&
                a.st_dev == b.st_dev && a.st_ino == b.st_ino;
    close(current);
    return same;
}
