/* SPDX-License-Identifier: MPL-2.0
 * Install a USB file from a private copy. The file is copied into RAM
 * first, and only that copy is verified and written. Nothing here reads the
 * USB file again after the copy. The write itself is compiled only with
 * DENEB_IMAGE_INSTALL, which no image defines.
 */
#include "image_install.h"
#include "install_file_internal.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#ifndef DENEB_INSTALL_MEMINFO
#define DENEB_INSTALL_MEMINFO "/proc/meminfo"
#endif
/* Free RAM to leave after the copy: OpenWrt's sysupgrade moves to a RAM
 * root with busybox and its libraries, saves the settings archive in /tmp
 * and keeps the services running until stage 2. See
 * docs/evidence/IMAGE_INSTALL_FLOW_2026-12-14.md. */
#ifndef DENEB_INSTALL_RESERVE
#define DENEB_INSTALL_RESERVE (16ULL << 20)
#endif

int image_install_private(void)
{
    if (mkdir(DENEB_INSTALL_DIR, 0700) && errno != EEXIST)
        return -1;
    int dir = open(DENEB_INSTALL_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dir < 0)
        return -1;
    struct stat st;
    int fd = -1;
    if (!fstat(dir, &st) && st.st_uid == geteuid() && !(st.st_mode & 077) &&
        (!unlinkat(dir, "image", 0) || errno == ENOENT))
        fd = openat(dir, "image", O_RDWR | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    close(dir);
    return fd;
}

/* MemAvailable in bytes, or 0 when it cannot be read. */
static uint64_t available_memory(void)
{
    FILE *meminfo = fopen(DENEB_INSTALL_MEMINFO, "re");
    if (!meminfo)
        return 0;
    char line[128];
    unsigned long long kib = 0;
    while (fgets(line, sizeof(line), meminfo))
        if (sscanf(line, "MemAvailable: %llu kB", &kib) == 1)
            break;
    fclose(meminfo);
    return kib > UINT64_MAX / 1024 ? 0 : kib * 1024;
}

static bool room_for(int private_fd, uint64_t size)
{
    struct statvfs fs;
    return available_memory() >= size + DENEB_INSTALL_RESERVE && !fstatvfs(private_fd, &fs) &&
           (uint64_t)fs.f_bavail * fs.f_frsize >= size;
}

enum image_install_verdict image_install_copy(int source, int private_fd, const atomic_bool *cancel)
{
    struct stat st;
    if (fstat(source, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0)
        return IMAGE_INSTALL_COPY_FAILED;
    uint64_t size = (uint64_t)st.st_size;
    /* No install file is larger than the firmware partition. */
    if (size > FIRMWARE_LIMIT)
        return IMAGE_INSTALL_WRONG_BOARD;
    if (!room_for(private_fd, size))
        return IMAGE_INSTALL_NO_SPACE;
    unsigned char buffer[16384];
    enum image_install_verdict result = IMAGE_INSTALL_COPIED;
    for (uint64_t offset = 0; offset < size && result == IMAGE_INSTALL_COPIED;) {
        if (cancel && atomic_load(cancel)) {
            result = IMAGE_INSTALL_COPY_FAILED;
            break;
        }
        size_t want = size - offset < sizeof(buffer) ? (size_t)(size - offset) : sizeof(buffer);
        ssize_t got = pread(source, buffer, want, (off_t)offset);
        if (got < 0 && errno == EINTR)
            continue;
        /* A short file or a read error: the copy is incomplete. */
        if (got <= 0) {
            result = IMAGE_INSTALL_COPY_FAILED;
            break;
        }
        for (ssize_t done = 0; done < got;) {
            ssize_t n = pwrite(private_fd, buffer + done, (size_t)(got - done), (off_t)(offset + (uint64_t)done));
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0) {
                result = n < 0 && (errno == ENOSPC || errno == EDQUOT) ? IMAGE_INSTALL_NO_SPACE
                                                                       : IMAGE_INSTALL_COPY_FAILED;
                break;
            }
            done += n;
        }
        offset += (uint64_t)got;
    }
    struct stat copy;
    if (result == IMAGE_INSTALL_COPIED && (fstat(private_fd, &copy) || (uint64_t)copy.st_size != size))
        result = IMAGE_INSTALL_COPY_FAILED;
    /* Give the RAM back at once. */
    if (result != IMAGE_INSTALL_COPIED && ftruncate(private_fd, 0))
        result = IMAGE_INSTALL_COPY_FAILED;
    return result;
}

static void remember(int fd, struct image_install_plan *plan)
{
    struct stat st;
    if (fchmod(fd, 0400) || fstat(fd, &st)) {
        plan->verdict = IMAGE_INSTALL_CHECK_ERROR;
        return;
    }
    plan->size = (uint64_t)st.st_size;
    plan->dev = st.st_dev;
    plan->ino = st.st_ino;
    plan->mtime_sec = st.st_mtim.tv_sec;
    plan->mtime_nsec = st.st_mtim.tv_nsec;
}

/* Only releases can be ordered. Recovery changes the OS ordering rule
 * alone. No path can program different controller firmware. */
static enum image_install_verdict decide(const char *installed_os, const char *installed_controller,
                                         const struct install_file_report *report)
{
    if (!installed_os || !install_file_version_release(installed_os))
        return IMAGE_INSTALL_NO_VERSION;
    int os = install_file_version_compare(installed_os, report->os);
    int controller = install_file_version_compare(installed_controller, report->controller);
    if (os == INSTALL_FILE_VERSION_INVALID || controller == INSTALL_FILE_VERSION_INVALID)
        return IMAGE_INSTALL_NO_VERSION;
    enum image_install_verdict verdict = IMAGE_INSTALL_UPDATE;
    if (os <= 0) {
#ifdef DENEB_IMAGE_INSTALL_RECOVERY
        /* Test builds sign as 0.0.0, older than every release. */
        if (!install_file_version_release(report->os))
            return IMAGE_INSTALL_NOT_NEWER;
        verdict = os == 0 ? IMAGE_INSTALL_REINSTALL : IMAGE_INSTALL_DOWNGRADE;
#else
        return IMAGE_INSTALL_NOT_NEWER;
#endif
    }
    return controller ? IMAGE_INSTALL_CONTROLLER : verdict;
}

void image_install_check(int fd, const struct install_file_verifier *verifier, const bool *check_error,
                         const char *installed_os, const char *installed_controller,
                         struct image_install_plan *plan)
{
    memset(plan, 0, sizeof(*plan));
    struct install_file_report report;
    enum install_file_kind kind = install_file_classify(fd, verifier, &report);
    if (check_error && *check_error)
        kind = INSTALL_FILE_READ_ERROR;
    unsigned char header[64];
    struct stat st;
    switch (kind) {
    case INSTALL_FILE_DENEB_SIGNED_VALID:
        snprintf(plan->os, sizeof(plan->os), "%s", report.os);
        snprintf(plan->controller, sizeof(plan->controller), "%s", report.controller);
        plan->verdict = decide(installed_os, installed_controller, &report);
        if (!image_install_offered(plan->verdict))
            break;
#ifdef DENEB_IMAGE_INSTALL_RECOVERY
        snprintf(plan->installed_os, sizeof(plan->installed_os), "%s", installed_os);
#endif
        /* sysupgrade takes the signed payload: drop the Deneb envelope. The
         * signed bytes before it are unchanged. */
        if (ftruncate(fd, (off_t)report.payload_size) || fstat(fd, &st) ||
            (uint64_t)st.st_size != report.payload_size)
            plan->verdict = IMAGE_INSTALL_CHECK_ERROR;
        break;
    case INSTALL_FILE_STOCK_ULTIMAKER:
        /* omega2.bin is a uImage that sysupgrade can write. The download
         * is a gzip archive around it and is never unpacked here. */
        plan->verdict = !fstat(fd, &st) && install_uimage_header(fd, (uint64_t)st.st_size, header)
                            ? IMAGE_INSTALL_STOCK : IMAGE_INSTALL_STOCK_ARCHIVE;
        break;
    case INSTALL_FILE_DENEB_BAD_SIGNATURE:
        plan->verdict = IMAGE_INSTALL_BAD_SIGNATURE;
        break;
    case INSTALL_FILE_WRONG_BOARD_OR_LAYOUT:
        plan->verdict = IMAGE_INSTALL_WRONG_BOARD;
        break;
    case INSTALL_FILE_RAW_OPENWRT:
        plan->verdict = IMAGE_INSTALL_RAW_OPENWRT;
        break;
    case INSTALL_FILE_LEGACY_DENEB_PACKAGE:
        plan->verdict = IMAGE_INSTALL_LEGACY;
        break;
    case INSTALL_FILE_READ_ERROR:
        plan->verdict = IMAGE_INSTALL_CHECK_ERROR;
        break;
    default:
        plan->verdict = IMAGE_INSTALL_UNKNOWN;
        break;
    }
    if (image_install_offered(plan->verdict))
        remember(fd, plan);
}

bool image_install_unchanged(int fd, const struct image_install_plan *plan)
{
#ifdef DENEB_IMAGE_INSTALL_RECOVERY
    /* An update or reinstall must never silently become a downgrade
     * that keeps settings. Recheck at confirmation and handoff. */
    if (image_install_offered(plan->verdict) && plan->verdict != IMAGE_INSTALL_STOCK) {
        char installed[INSTALL_FILE_VERSION_SIZE];
        if (!install_file_read_version(DENEB_VERSION_FILE, installed) || strcmp(installed, plan->installed_os))
            return false;
    }
#endif
    struct stat open_copy, named;
    return image_install_offered(plan->verdict) &&
           !fstat(fd, &open_copy) && !lstat(DENEB_INSTALL_FILE, &named) && S_ISREG(named.st_mode) &&
           named.st_dev == plan->dev && named.st_ino == plan->ino && open_copy.st_dev == plan->dev &&
           open_copy.st_ino == plan->ino && (uint64_t)open_copy.st_size == plan->size &&
           (open_copy.st_mode & 0777) == 0400 && open_copy.st_mtim.tv_sec == plan->mtime_sec &&
           open_copy.st_mtim.tv_nsec == plan->mtime_nsec;
}

void image_install_discard(int fd)
{
    struct stat open_copy, named;
    if (fd < 0)
        return;
    if (!fstat(fd, &open_copy) && !lstat(DENEB_INSTALL_FILE, &named) && named.st_dev == open_copy.st_dev &&
        named.st_ino == open_copy.st_ino)
        unlink(DENEB_INSTALL_FILE);
    close(fd);
}

#ifdef DENEB_IMAGE_INSTALL
#include "background_action.h"

#include <spawn.h>
#include <sys/wait.h>

#ifndef DENEB_SYSUPGRADE
#define DENEB_SYSUPGRADE "/sbin/sysupgrade"
#endif
#ifndef DENEB_SETUP_LOCK
#define DENEB_SETUP_LOCK "/tmp/deneb-maintenance.lock"
#endif

/* The caller, not another process, holds the lock exclusively: a shared
 * probe fails with EWOULDBLOCK only while an exclusive owner exists. */
static bool locked(void)
{
    int probe = deneb_background_action_share(DENEB_SETUP_LOCK);
    if (probe >= 0) {
        close(probe);
        return false;
    }
    return errno == EWOULDBLOCK;
}

enum image_install_write_result image_install_write(int fd, const struct image_install_plan *plan)
{
    if (!locked() || !image_install_unchanged(fd, plan))
        return IMAGE_INSTALL_WRITE_NOT_STARTED;
    /* An update keeps settings as /lib/upgrade/keep.d lists them. UltiMaker
     * firmware takes none, and has no OpenWrt metadata for sysupgrade to
     * check: its exact SHA-256 was checked on this copy instead. */
    char *const update[] = {"sysupgrade", DENEB_INSTALL_FILE, NULL};
    char *const stock[] = {"sysupgrade", "-n", "-F", DENEB_INSTALL_FILE, NULL};
    char *const *args = plan->verdict == IMAGE_INSTALL_STOCK ? stock : update;
#ifdef DENEB_IMAGE_INSTALL_RECOVERY
    /* Discard incompatible settings without forcing past OpenWrt checks. */
    char *const downgrade[] = {"sysupgrade", "-n", DENEB_INSTALL_FILE, NULL};
    if (plan->verdict == IMAGE_INSTALL_DOWNGRADE)
        args = downgrade;
#endif
    char *const env[] = {"PATH=/usr/sbin:/usr/bin:/sbin:/bin", NULL};
    fprintf(stderr, "deneb-image-install-executor: %s %s\n",
            plan->verdict == IMAGE_INSTALL_STOCK ? "UltiMaker firmware" : plan->os, DENEB_INSTALL_FILE);
    pid_t pid;
    if (posix_spawn(&pid, DENEB_SYSUPGRADE, NULL, NULL, args, env))
        return IMAGE_INSTALL_WRITE_NOT_STARTED;
    int status;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR)
            return IMAGE_INSTALL_WRITE_FAILED;
    return WIFEXITED(status) && !WEXITSTATUS(status) ? IMAGE_INSTALL_WRITE_DONE : IMAGE_INSTALL_WRITE_FAILED;
}
#endif
