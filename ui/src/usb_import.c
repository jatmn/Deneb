/* SPDX-License-Identifier: MPL-2.0 */
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "usb_import.h"

#if defined(BACKEND_COMM_STUB) && !defined(DENEB_USB_FIXTURE)
#include <string.h>
usb_import_result_t usb_import_text(const char *name, char *text, size_t size, size_t *length)
{
    (void)name;
    if (text && size)
        text[0] = '\0';
    if (length)
        *length = 0;
    return USB_IMPORT_NO_DRIVE;
}
int usb_text_child(const char *name) { (void)name; return 1; }
usb_import_result_t usb_import_materials(usb_material_import_t *result)
{
    result->count = result->refused = 0;
    return result->status = USB_IMPORT_NO_DRIVE;
}
int usb_materials_child(void) { return 1; }
#else
#include "print_job_file.h"
#include "print_profile.h"
#include "usb_child.h"
#include "usb_media.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

/* Only names in the root, never a path or a hidden file. */
static bool root_name(const char *name)
{
    size_t length = name ? strlen(name) : 0;
    return length && length < 64 && name[0] != '.' && !strchr(name, '/');
}

/* Regular files on this child's own mount only. A link, device or FIFO
 * is never opened, and the open neither follows a link nor waits. */
static int open_regular(int dir, const char *name, const struct stat *named)
{
    if (!S_ISREG(named->st_mode)) {
        errno = EINVAL;
        return -1;
    }
    struct stat st;
    int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return -1;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_dev != named->st_dev ||
        st.st_ino != named->st_ino || st.st_size != named->st_size || !usb_media_on_mount(fd)) {
        close(fd);
        errno = EINVAL;
        return -1;
    }
    return fd;
}

struct text_reply {
    int status;
    unsigned length;
    char data[USB_IMPORT_TEXT_MAX];
};

static int read_file(int root, const char *name, struct text_reply *reply)
{
    struct stat st;
    if (fstatat(root, name, &st, AT_SYMLINK_NOFOLLOW))
        return errno == ENOENT ? USB_IMPORT_NO_FILE : USB_IMPORT_FAILED;
    int fd = open_regular(root, name, &st);
    if (fd < 0)
        return errno == ELOOP || errno == EINVAL ? USB_IMPORT_INVALID : USB_IMPORT_FAILED;
    int status = USB_IMPORT_INVALID;
    if (st.st_size <= USB_IMPORT_TEXT_MAX) {
        /* Read one byte past the limit so a file that grew is refused. */
        char extra;
        size_t used = 0;
        ssize_t n;
        while (used < (size_t)st.st_size &&
               ((n = read(fd, reply->data + used, (size_t)st.st_size - used)) > 0 ||
                (n < 0 && errno == EINTR)))
            used += n > 0 ? (size_t)n : 0;
        if (used == (size_t)st.st_size && (n = read(fd, &extra, 1)) == 0) {
            reply->length = (unsigned)used;
            status = USB_IMPORT_OK;
        } else {
            status = USB_IMPORT_FAILED;
        }
    }
    close(fd);
    return status;
}

static int read_text(const char *name, struct text_reply *reply)
{
    reply->length = 0;
    if (!root_name(name))
        return reply->status = USB_IMPORT_INVALID;
    int root = usb_media_import_root();
    if (root < 0)
        return reply->status = root == USB_MEDIA_BUSY ? USB_IMPORT_BUSY : USB_IMPORT_NO_DRIVE;
    int status = read_file(root, name, reply);
#ifdef DENEB_USB_IMPORT_TEST_HOOK
    DENEB_USB_IMPORT_TEST_HOOK();
#endif
    /* usb_media_id checks the disk pinned when the mount was opened.
     * Zero means it disappeared or changed, even if the read succeeded. */
    if (status == USB_IMPORT_OK && !usb_media_id(root))
        status = USB_IMPORT_FAILED;
    usb_media_import_done(root);
    if (status != USB_IMPORT_OK) {
        explicit_bzero(reply->data, sizeof(reply->data));
        reply->length = 0;
    }
    return reply->status = status;
}

int usb_text_child(const char *name)
{
    struct text_reply reply;
    read_text(name, &reply);
    size_t size = offsetof(struct text_reply, data) + reply.length;
    bool sent = send(STDOUT_FILENO, &reply, size, MSG_NOSIGNAL | MSG_DONTWAIT) == (ssize_t)size;
    explicit_bzero(&reply, sizeof(reply));
    return !sent;
}

static bool valid_status(int status)
{
    return status >= USB_IMPORT_OK && status <= USB_IMPORT_FAILED;
}

/* A killed reader may stay in kernel I/O. Never start a second one. */
static pid_t text_pending, material_pending;

usb_import_result_t usb_import_text(const char *name, char *text, size_t size, size_t *length)
{
    if (!text || !length || size <= USB_IMPORT_TEXT_MAX)
        return USB_IMPORT_FAILED;
    text[0] = '\0';
    *length = 0;
    if (!root_name(name))
        return USB_IMPORT_INVALID;
    char *const args[] = {"deneb-ui", "--usb-read", (char *)name, NULL};
    int fd = usb_child_scan(args, &text_pending, NULL);
    if (fd < 0)
        return USB_IMPORT_FAILED;
    struct text_reply reply;
    ssize_t n = recv(fd, &reply, sizeof(reply), MSG_DONTWAIT | MSG_TRUNC);
    close(fd);
    size_t header = offsetof(struct text_reply, data);
    usb_import_result_t status = USB_IMPORT_FAILED;
    if (n >= (ssize_t)header && (size_t)n <= sizeof(reply) && valid_status(reply.status) &&
        reply.length <= USB_IMPORT_TEXT_MAX && (size_t)n == header + reply.length &&
        (reply.status == USB_IMPORT_OK || !reply.length)) {
        status = (usb_import_result_t)reply.status;
        memcpy(text, reply.data, reply.length);
        text[reply.length] = '\0';
        *length = reply.length;
    }
    explicit_bzero(&reply, sizeof(reply));
    return status;
}

/* Material profiles. Keep the preferred record of each GUID, as readers do. */
static void add_record(usb_material_import_t *out, const deneb_material_record_t *record)
{
    for (unsigned i = 0; i < out->count; ++i) {
        if (strcasecmp(out->records[i].guid, record->guid))
            continue;
        if (deneb_material_catalog_prefer(record, &out->records[i]))
            out->records[i] = *record;
        return;
    }
    if (out->count < USB_IMPORT_MATERIAL_LIMIT)
        out->records[out->count++] = *record;
    else
        ++out->refused;
}

static void read_profile(int dir, const char *name, const struct stat *named,
                         usb_material_import_t *out)
{
    deneb_material_record_t record;
    int fd = open_regular(dir, name, named);
    if (fd >= 0 && !deneb_material_catalog_parse_record_fd(fd, &record))
        add_record(out, &record);
    else
        ++out->refused;
    if (fd >= 0)
        close(fd);
}

/* Cura puts the materials of a print job in its .ufp file, and can save all it
 * has as one .umm archive. Both hold profiles that this printer has built in, the
 * second one also those for thinner filament. Neither is a failure. */
static bool is_archive(const char *name)
{
    return deneb_print_job_file_has_extension(name, ".umm") ||
           deneb_print_job_file_has_extension(name, ".ufp");
}

static void take_profile(void *context, const unsigned char *data, size_t size)
{
    usb_material_import_t *out = context;
    deneb_material_record_t record;
    int rc = deneb_material_catalog_parse_record(data, size, &record);
    if (rc < 0)
        ++out->refused;
    if (rc)
        return;
    const deneb_print_profile_material_choice_t *builtin =
        deneb_print_profile_builtin_from_guid(record.guid);
    if (!builtin || record.version > builtin->version)
        add_record(out, &record);
}

static void read_archive(int dir, const char *name, const struct stat *named,
                         unsigned *budget, usb_material_import_t *out)
{
    int fd = open_regular(dir, name, named);
    if (fd < 0 || deneb_print_job_file_read_archive(fd, ".fdm_material", DENEB_MATERIAL_PROFILE_MAX,
                                                    budget, take_profile, out))
        ++out->refused;
    if (fd >= 0)
        close(fd);
}

/* Walk at most the catalog's depth below the root, without following any
 * link. Every directory must belong to this child's mount. */
static void walk(int dir, int depth, unsigned *budget, usb_material_import_t *out)
{
    int fd = openat(dir, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    DIR *entries = fd >= 0 ? fdopendir(fd) : NULL;
    if (!entries) {
        if (fd >= 0)
            close(fd);
        ++out->refused;
        return;
    }
    for (;;) {
        errno = 0;
        struct dirent *entry = readdir(entries);
        if (!entry) {
            if (errno)
                ++out->refused;
            break;
        }
        const char *name = entry->d_name;
        if (name[0] == '.')
            continue;
        if (!*budget) {
            ++out->refused;
            break;
        }
        --*budget;
        struct stat st;
        if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW)) {
            ++out->refused;
        } else if (S_ISDIR(st.st_mode)) {
            if (depth <= 0)
                continue;
            struct stat opened;
            int child = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (child >= 0 && !fstat(child, &opened) && opened.st_dev == st.st_dev &&
                opened.st_ino == st.st_ino && usb_media_on_mount(child))
                walk(child, depth - 1, budget, out);
            else
                ++out->refused;
            if (child >= 0)
                close(child);
        } else if (deneb_material_catalog_file_is_candidate(name)) {
            read_profile(dir, name, &st, out);
        } else if (is_archive(name)) {
            read_archive(dir, name, &st, budget, out);
        }
    }
    closedir(entries);
}

static void read_materials(usb_material_import_t *out)
{
    out->count = out->refused = 0;
    int root = usb_media_import_root();
    if (root < 0) {
        out->status = root == USB_MEDIA_BUSY ? USB_IMPORT_BUSY : USB_IMPORT_NO_DRIVE;
        return;
    }
    unsigned budget = USB_IMPORT_MATERIAL_ENTRIES;
    walk(root, DENEB_MATERIAL_IMPORT_MAX_DEPTH, &budget, out);
#ifdef DENEB_USB_IMPORT_TEST_HOOK
    DENEB_USB_IMPORT_TEST_HOOK();
#endif
    out->status = usb_media_id(root) ? USB_IMPORT_OK : USB_IMPORT_FAILED;
    if (out->status != USB_IMPORT_OK)
        out->count = out->refused = 0;
    usb_media_import_done(root);
}

static usb_material_import_t material_reply;

int usb_materials_child(void)
{
    read_materials(&material_reply);
    size_t size = offsetof(usb_material_import_t, records) +
        material_reply.count * sizeof(material_reply.records[0]);
    return send(STDOUT_FILENO, &material_reply, size, MSG_NOSIGNAL | MSG_DONTWAIT) != (ssize_t)size;
}

usb_import_result_t usb_import_materials(usb_material_import_t *result)
{
    result->count = result->refused = 0;
    char *const args[] = {"deneb-ui", "--usb-materials", NULL};
    int fd = usb_child_scan(args, &material_pending, NULL);
    if (fd < 0)
        return result->status = USB_IMPORT_FAILED;
    ssize_t n = recv(fd, result, sizeof(*result), MSG_DONTWAIT | MSG_TRUNC);
    close(fd);
    size_t header = offsetof(usb_material_import_t, records);
    if (n < (ssize_t)header || (size_t)n > sizeof(*result) || !valid_status(result->status) ||
        result->count > USB_IMPORT_MATERIAL_LIMIT ||
        (size_t)n != header + result->count * sizeof(result->records[0]) ||
        (result->status != USB_IMPORT_OK && (result->count || result->refused))) {
        result->count = result->refused = 0;
        return result->status = USB_IMPORT_FAILED;
    }
    return (usb_import_result_t)result->status;
}
#endif
