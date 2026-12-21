/* SPDX-License-Identifier: MPL-2.0 */
/* One installed Web Jobs request. Hold the private read-only USB mount
 * only until the listing or the guarded card copy has finished. */
#include "usb_import.h"
#include "backend_comm.h"
#include "command_format.h"
#include "print_import.h"
#include "print_utf8.h"
#include "json_string.h"
#include <dirent.h>
#include <errno.h>
#include <linux/msdos_fs.h>
#include <signal.h>
#include <sys/ioctl.h>

enum { PAGE = 8, LAST_OFFSET = 99992, REPLY_SIZE = 4096 };

/* A Web timeout gets the same cooperative cleanup as Back on the panel.
 * This process handles one request and exits. */
static print_import_t request;
static void cancel_save(int signo)
{
    (void)signo;
    atomic_store(&request.cancel, true);
}

static bool valid_path(const char *path)
{
    const unsigned char *p = (const unsigned char *)path;
    if (strlen(path) >= sizeof(request.relative))
        return false;
    while (*p) {
        if (*p == '.' || *p == '/')
            return false;
        while (*p && *p != '/') {
            if (*p < 32 || *p == 127 || *p == '\\')
                return false;
            size_t n = *p < 128 ? 1 : utf8_character_length(p);
            if (!n)
                return false;
            p += n;
        }
        if (*p) {
            ++p;
            if (!*p)
                return false;
        }
    }
    return true;
}

/* A FAT hidden bit is independent of the name. Only skip known hidden
 * entries in a listing. A failed attribute read invalidates the request. */
enum { ENTRY_HIDDEN = -2 };
static int open_visible(int parent, const char *name, int flags)
{
    int fd = deneb_print_job_open_at(parent, name, flags);
    if (fd < 0)
        return -1;
    __u32 attrs;
    if (!usb_media_on_mount(fd) || ioctl(fd, FAT_IOCTL_GET_ATTRIBUTES, &attrs)) {
        close(fd);
        return -1;
    }
    if (attrs & ATTR_HIDDEN) {
        close(fd);
        return ENTRY_HIDDEN;
    }
    return fd;
}

/* FAT can open a hidden directory through a different short name. Accept
 * only exact directory entries, just as they appeared in a listing. */
static DIR *open_folder(int root, const char *folder)
{
    char buffer[sizeof(request.relative)];
    char *path = strcpy(buffer, folder);
    int fd = deneb_print_job_open_at(root, ".", O_DIRECTORY);
    while (fd >= 0) {
        DIR *dir = fdopendir(fd);
        if (!dir) {
            close(fd);
            return NULL;
        }
        if (!*path)
            return dir;
        char *slash = strchr(path, '/');
        if (slash)
            *slash = 0;
        struct dirent *entry;
        while ((entry = readdir(dir)) && strcmp(entry->d_name, path)) {}
        fd = entry ? open_visible(fd, path, O_DIRECTORY) : -1;
        closedir(dir);
        path = slash ? slash + 1 : "";
    }
    return NULL;
}

/* FAT inode numbers may change on remount. Between requests bind the
 * disk sequence, path, size, timestamps, review bytes and card approval.
 * Within one mount keep the full inode-based identity for the copy. */
static bool identify(print_import_t *job, bool saving, char id[65])
{
    deneb_sha256_t selection, review;
    const struct stat *s = &job->listed;
    if (deneb_print_job_review_init(&selection, &job->approval) ||
        deneb_print_job_review_init(&review, s))
        return false;
    uint64_t fields[] = {job->mount.disk, s->st_size, s->st_mtim.tv_sec, s->st_mtim.tv_nsec,
                         s->st_ctim.tv_sec, s->st_ctim.tv_nsec};
    deneb_sha256_update(&selection, (const uint8_t *)fields, sizeof(fields));
    deneb_sha256_update(&selection, (const uint8_t *)job->relative, strlen(job->relative) + 1);
    size_t size = s->st_size < DENEB_REVIEW_BYTES ? (size_t)s->st_size : DENEB_REVIEW_BYTES;
    for (size_t offset = 0; offset < size;) {
        uint8_t buf[4096];
        size_t left = size - offset;
        ssize_t n = pread(job->source, buf, left < sizeof(buf) ? left : sizeof(buf), offset);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        deneb_sha256_update(&selection, buf, n);
        if (saving)
            deneb_sha256_update(&review, buf, n);
        offset += n;
    }
    uint8_t digest[32];
    deneb_sha256_final(&selection, digest);
    deneb_sha256_hex(digest, id);
    if (saving) {
        deneb_sha256_final(&review, digest);
        deneb_sha256_hex(digest, job->review.token);
    }
    return deneb_print_job_identity_current(job->source, s) &&
           usb_media_id(job->source) == job->mount.disk;
}

/* This child runs before UI startup. Use its own bounded RPC and release
 * the sockets before copying or launching an archive reader. */
static bool confirm_idle(void)
{
    bool idle = !backend_init() && !backend_send_command(DENEB_COMMAND_VERB_CHECK_IDLE, "{}");
    backend_deinit();
    return idle;
}

static int save(print_import_t *job, int root, char *reply)
{
    print_save_result_t result = print_import_save(job, root, confirm_idle);
    if (result)
        return result;
    char name[2 * sizeof(job->saved.filename)];
    deneb_json_escape_string(job->saved.filename, name, sizeof(name));
    snprintf(reply, REPLY_SIZE, "{\"saved\":true,\"name\":\"%s\"}", name);
    return 0;
}

/* A save looks up only the selected leaf. A list skips eligible entries
 * in directory order and reads headers only for the eight it returns. */
static int scan(print_import_t *job, int root, DIR *dir, const char *folder, unsigned offset,
                const char *leaf, const char *expected, char *reply)
{
    size_t used = snprintf(reply, REPLY_SIZE, "{\"files\":[");
    unsigned count = 0;
    bool more = false;
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(dir);
        if (!entry) {
            if (errno)
                return PRINT_SAVE_FAILED;
            break;
        }
        const char *name = entry->d_name;
        if ((leaf && strcmp(leaf, name)) || !valid_path(name))
            continue;
        int n = snprintf(job->relative, sizeof(job->relative), "%s%s%s", folder, *folder ? "/" : "", name);
        if (n < 0 || (size_t)n >= sizeof(job->relative))
            continue;
        bool candidate = print_import_plan(name, &job->saved);
        if (!candidate && entry->d_type != DT_DIR && entry->d_type != DT_UNKNOWN)
            continue;
        if (fstatat(dirfd(dir), name, &job->listed, AT_SYMLINK_NOFOLLOW))
            return PRINT_SAVE_CHANGED;
        bool directory = S_ISDIR(job->listed.st_mode);
        bool file = candidate && S_ISREG(job->listed.st_mode) &&
                    job->listed.st_nlink == 1 && job->listed.st_size > 0;
        if (!file && (!directory || leaf))
            continue;
        int fd = open_visible(dirfd(dir), name, directory ? O_DIRECTORY : O_NONBLOCK);
        if (fd == ENTRY_HIDDEN && !leaf)
            continue;
        if (fd < 0)
            return PRINT_SAVE_CHANGED;
        if (offset) {
            close(fd);
            --offset;
            continue;
        }
        if (count == PAGE) {
            close(fd);
            more = true;
            break;
        }
        char escaped[2 * sizeof(job->relative)], id[65];
        deneb_json_escape_string(name, escaped, sizeof(escaped));
        const char *comma = count++ ? "," : "";
        if (directory) {
            close(fd);
            n = snprintf(reply + used, REPLY_SIZE - used,
                         "%s{\"name\":\"%s\",\"folder\":true}", comma, escaped);
        } else {
            job->source = fd;
            bool ok = identify(job, leaf != NULL, id);
            int result = PRINT_SAVE_CHANGED;
            if (ok && leaf && !memcmp(expected, id, 64))
                result = save(job, root, reply);
            close(job->source);
            if (!ok || leaf)
                return result;
            n = snprintf(reply + used, REPLY_SIZE - used,
                         "%s{\"name\":\"%s\",\"bytes\":%lld,\"id\":\"%s\"}", comma, escaped,
                         (long long)job->listed.st_size, id);
        }
        if (n < 0 || (size_t)n >= REPLY_SIZE - used)
            return PRINT_SAVE_FAILED;
        used += n;
    }
    if (leaf)
        return PRINT_SAVE_CHANGED;
    int n = snprintf(reply + used, REPLY_SIZE - used, "],\"more\":%s}", more ? "true" : "false");
    return n < 0 || (size_t)n >= REPLY_SIZE - used ? PRINT_SAVE_FAILED : 0;
}

int usb_jobs_child(int argc, char *argv[])
{
    if (argc != 3)
        return PRINT_SAVE_CHANGED;
    const char *arg = argv[2], *sep = strchr(arg, '\n');
    if (!sep || sep == arg || !valid_path(sep + 1))
        return PRINT_SAVE_CHANGED;
    const char *leaf = NULL;
    unsigned offset = 0;
    char folder[sizeof(request.relative)];
    strcpy(folder, sep + 1);
    if (!strcmp(argv[1], "--web-usb-list")) {
        if (sep - arg > 5 || strspn(arg, "0123456789") != (size_t)(sep - arg))
            return PRINT_SAVE_CHANGED;
        offset = strtoul(arg, NULL, 10);
        if (offset > LAST_OFFSET || offset % PAGE)
            return PRINT_SAVE_CHANGED;
    } else if (!strcmp(argv[1], "--web-usb-save")) {
        if (sep - arg != 64 || strspn(arg, "0123456789abcdef") != 64 || !*folder)
            return PRINT_SAVE_CHANGED;
        char *slash = strrchr(folder, '/');
        if (slash) {
            *slash = 0;
            leaf = slash + 1;
        } else {
            *folder = 0;
            leaf = sep + 1;
        }
        struct sigaction action = { .sa_handler = cancel_save };
        sigemptyset(&action.sa_mask);
        if (sigaction(SIGTERM, &action, NULL))
            return PRINT_SAVE_FAILED;
    } else {
        return PRINT_SAVE_CHANGED;
    }

    int root = usb_media_import_root();
    if (root < 0)
        return root == USB_MEDIA_BUSY ? PRINT_SAVE_BUSY : PRINT_SAVE_NO_USB;
    request.mount.disk = usb_media_id(root);
    char reply[REPLY_SIZE];
    int result = PRINT_SAVE_BUSY;
    int pin = deneb_sd_pin_approval();
    if (pin >= 0 && !fstat(pin, &request.approval) && !deneb_sd_acquire_ready(&request.card)) {
        result = PRINT_SAVE_CHANGED;
        DIR *dir = request.mount.disk ? open_folder(root, folder) : NULL;
        if (dir) {
            result = scan(&request, root, dir, folder, offset, leaf, arg, reply);
            closedir(dir);
            if (!leaf && !result && (usb_media_id(root) != request.mount.disk ||
                                     !print_card_current(&request.card, &request.approval)))
                result = PRINT_SAVE_CHANGED;
        }
        deneb_sd_release(&request.card);
    }
    if (pin >= 0)
        close(pin);
    usb_media_import_done(root);
    if (result)
        return result;
    size_t length = strlen(reply);
    return write(STDOUT_FILENO, reply, length) == (ssize_t)length ? 0 : PRINT_SAVE_FAILED;
}
