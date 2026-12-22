/* SPDX-License-Identifier: MPL-2.0
 * The touchscreen install flow in a private temporary directory: a
 * simulated USB stick, private storage, a stand-in usign that gives the
 * verdict and, in the executor build, a stand-in sysupgrade that records
 * each call. Synthetic fixtures only: the stock build swaps the recorded
 * UltiMaker identity for a made-up one. No device is touched.
 */
#undef NDEBUG
#include <errno.h>
#include <sys/types.h>
#include <unistd.h>

static void after_copy(void);
#define INSTALL_AFTER_COPY() after_copy()
#define DENEB_USB_ROOTS "usb"
#include "../src/screens/screen_image_update.c"
#include "../src/screens/screen_image_install.c"

/* Fail reads of one source past an offset, and writes to the private copy,
 * to model a stick that stops answering and a full RAM disk. */
static int fail_read_fd = -1;
static off_t fail_read_from;
static bool fail_write;
static ssize_t test_pread(int fd, void *buffer, size_t length, off_t offset)
{
    if (fd == fail_read_fd && offset + (off_t)length > fail_read_from) {
        errno = EIO;
        return -1;
    }
    return pread(fd, buffer, length, offset);
}
static ssize_t test_pwrite(int fd, const void *buffer, size_t length, off_t offset)
{
    if (fail_write) {
        errno = ENOSPC;
        return -1;
    }
    return pwrite(fd, buffer, length, offset);
}
#define pread test_pread
#define pwrite test_pwrite
#include "../../common/print/image_install.c"
#undef pread
#undef pwrite

#include "app_fonts.h"

#include <assert.h>
#include <stdlib.h>

static bool printing, stopping, disconnected;
int backend_manual_action_allowed(void) { return !disconnected; }
int backend_has_active_print_context(void) { return printing; }
int backend_is_stop_print_inflight(void) { return stopping; }

/* ---- Fixtures ---- */

static unsigned char *data;
static size_t used, capacity;
static unsigned filesystem_padding;

static void put(const void *bytes, size_t length)
{
    if (used + length > capacity) {
        capacity = (used + length) * 2;
        data = realloc(data, capacity);
        assert(data);
    }
    memcpy(data + used, bytes, length);
    used += length;
}

static void put_be32(uint32_t value)
{
    unsigned char b[4] = {value >> 24, value >> 16, value >> 8, value};
    put(b, 4);
}

static void set_be32(size_t offset, uint32_t value)
{
    unsigned char b[4] = {value >> 24, value >> 16, value >> 8, value};
    memcpy(data + offset, b, 4);
}

static uint32_t crc32_bits(const unsigned char *p, size_t length)
{
    uint32_t crc = 0xffffffffU;
    for (size_t i = 0; i < length; ++i) {
        crc ^= p[i];
        for (int bit = 0; bit < 8; ++bit)
            crc = crc >> 1 ^ (crc & 1 ? 0xedb88320U : 0);
    }
    return ~crc;
}

/* A sysupgrade image for the given fwtool board, as in test_install_file.c. */
static size_t sysupgrade_image(const char *board)
{
    static const unsigned char kernel[] = "fake";
    used = 0;
    put_be32(0x27051956U);
    put_be32(0);
    put_be32(0);
    put_be32(4);
    put_be32(0x80000000U);
    put_be32(0x80000000U);
    put_be32(crc32_bits(kernel, 4));
    put_be32(0x05050203U);
    static const unsigned char name[32];
    put(name, sizeof(name));
    set_be32(4, crc32_bits(data, 64));
    put(kernel, 4);
    unsigned char fs[96] = "hsqs";
    fs[28] = 4;
    /* SquashFS bytes_used, little-endian. */
    uint32_t bytes = sizeof(fs) + filesystem_padding;
    for (int i = 0; i < 4; ++i)
        fs[40 + i] = bytes >> (8 * i);
    put(fs, sizeof(fs));
    static const unsigned char block[4096];
    assert(!(filesystem_padding % sizeof(block)));
    for (unsigned i = 0; i < filesystem_padding; i += sizeof(block))
        put(block, sizeof(block));
    size_t info = used;
    char json[256];
    snprintf(json, sizeof(json),
             "{\"metadata_version\":\"1.1\",\"compat_version\":\"1.0\","
             "\"supported_devices\":[\"ultimaker,um2-connect\"],"
             "\"version\":{\"target\":\"ramips/mt76x8\",\"board\":\"%s\"}}", board);
    put("\0\0\0\0\0\0\0\0", 8);
    put(json, strlen(json));
    size_t record = used - info;
    put("FWx0", 4);
    put_be32(0);
    put_be32(0x01000000U);
    put_be32((uint32_t)record + 16);
    set_be32(used - 12, crc32_bits(data, used - 16) ^ 0xffffffffU);
    return used;
}

/* A signed Deneb update. The stand-in usign decides the signature, so it
 * is 64 zero bytes, which also passes the group-order check. */
static size_t deneb_update(const char *board, const char *os)
{
    size_t payload = sysupgrade_image(board);
    char metadata[512], digits[17];
    assert(!install_file_metadata(os, "2022.4.4", metadata, sizeof(metadata)));
    put(metadata, strlen(metadata));
    snprintf(digits, sizeof(digits), "%08zuDENEB002", strlen(metadata));
    put(digits, 16);
    static const unsigned char signature[64];
    put(signature, sizeof(signature));
    return payload;
}

static void write_file(const char *name, const void *bytes, size_t length)
{
    int fd = open(name, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, 0600);
    assert(fd >= 0 && write(fd, bytes, length) == (ssize_t)length && !close(fd));
}

static void write_text(const char *name, const char *text)
{
    write_file(name, text, strlen(text));
}

#ifdef DENEB_USB_MEDIA
/* The scan and the copy each start a fresh process. Substitute only the
 * mount operations and disk identity, keeping the real socket replies. */
static const unsigned long long disk = 4294967301ULL;

usb_lookup_t usb_media_lookup(unsigned long long *drive)
{
    *drive = disk;
    return USB_LOOKUP_READY;
}

void usb_media_lookup_fresh(void) {}
void usb_media_lookup_end(void) {}

unsigned long long usb_media_root(const char *drive, char *path, size_t size)
{
    assert(!strcmp(drive, "4294967301") && size >= sizeof("usb"));
    memcpy(path, "usb", sizeof("usb"));
    if (!access("replace-copy", F_OK)) {
        assert(!rename(DENEB_INSTALL_FILE, "install/previous"));
        write_text(DENEB_INSTALL_FILE, "replacement");
    }
    return disk;
}

unsigned long long usb_media_id(int fd)
{
    struct stat st;
    assert(!fstat(fd, &st) && S_ISDIR(st.st_mode));
    return access("changed-drive", F_OK) ? disk : disk + 1;
}

bool usb_media_on_mount(int fd)
{
    struct stat st;
    assert(!fstat(fd, &st) && S_ISREG(st.st_mode));
    return access("wrong-mount", F_OK) != 0;
}

static int web_media, held_root = -1;

int usb_media_import_root(void)
{
    assert(held_root == -1);
    if (web_media)
        return web_media;
    held_root = open("usb", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(held_root >= 0);
    return held_root;
}

void usb_media_import_done(int root)
{
    assert(root == held_root && !close(root));
    held_root = -1;
}

static void web_scan(bool versions, int code, const char *expected)
{
    int channel[2], saved = dup(STDOUT_FILENO);
    assert(saved >= 0 && !pipe(channel));
    assert(dup2(channel[1], STDOUT_FILENO) >= 0 && !close(channel[1]));
    assert(usb_web_updates_child(versions) == code && held_root == -1);
    assert(dup2(saved, STDOUT_FILENO) >= 0 && !close(saved));
    char reply[256];
    assert(read(channel[0], reply, sizeof(reply)) == (ssize_t)strlen(expected));
    assert(!memcmp(reply, expected, strlen(expected)) && !close(channel[0]));
}
#endif

static void script(const char *name, const char *body)
{
    char text[1024];
    snprintf(text, sizeof(text), "#!/bin/sh\n%s", body);
    write_text(name, text);
    assert(!chmod(name, 0700));
}

static void usign_exits(int status)
{
    char body[64];
    snprintf(body, sizeof(body), "cat > /dev/null\nexit %d\n", status);
    script("usign", body);
}

static void stock_payload(const char *name)
{
    unsigned char *bytes = calloc(1, STOCK_PAYLOAD_SIZE);
    assert(bytes);
    memcpy(bytes, "\x27\x05\x19\x56", 4);
    write_file(name, bytes, STOCK_PAYLOAD_SIZE);
    free(bytes);
}

static void stock_archive(const char *name)
{
    unsigned char *bytes = calloc(1, STOCK_ARCHIVE_SIZE);
    assert(bytes);
    memcpy(bytes, "\x1f\x8b\x08", 3);
    write_file(name, bytes, STOCK_ARCHIVE_SIZE);
    free(bytes);
}

static void legacy_package(const char *name)
{
    char tar[2048] = "update.sh";
    memcpy(tar + 100, "0000644", 7);
    memcpy(tar + 124, "00000000004", 11);
    tar[156] = '0';
    memcpy(tar + 257, "ustar\00000", 8);
    memset(tar + 148, ' ', 8);
    unsigned sum = 0;
    for (int i = 0; i < 512; ++i)
        sum += (unsigned char)tar[i];
    snprintf(tar + 148, 8, "%06o", sum);
    memcpy(tar + 512, "true", 4);
    write_file(name, tar, sizeof(tar));
}

static bool same_bytes(const char *name, const void *bytes, size_t length)
{
    int fd = open(name, O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return false;
    unsigned char *copy = malloc(length + 1);
    assert(copy);
    ssize_t n = read(fd, copy, length + 1);
    bool same = n == (ssize_t)length && !memcmp(copy, bytes, length);
    free(copy);
    close(fd);
    return same;
}

static off_t file_size(const char *name)
{
    struct stat st;
    return stat(name, &st) ? -1 : st.st_size;
}

static void memory(unsigned long long kib)
{
    char text[96];
    snprintf(text, sizeof(text), "MemTotal: 123456 kB\nMemFree: 1 kB\nMemAvailable: %llu kB\n", kib);
    write_text("meminfo", text);
}

static const char trusted_key[] = "untrusted comment: test key\n"
                                  "RWQxMjM0NTY3OGtra2tra2tra2tra2tra2tra2tra2tra2tra2tra2tr\n";

/* ---- The copy and the decision on it ---- */

static enum image_install_verdict copy_named(const char *name, int *fd_out)
{
    int fd = image_install_private();
    assert(fd >= 0);
    int source = open(name, O_RDONLY | O_CLOEXEC);
    assert(source >= 0);
    enum image_install_verdict verdict = image_install_copy(source, fd, NULL);
    assert(!close(source));
    *fd_out = fd;
    return verdict;
}

static enum image_install_verdict check_with(int fd, int usign_status, const char *os, const char *controller,
                                             struct image_install_plan *plan)
{
    usign_exits(usign_status);
    struct install_file_usign usign = {"./usign", "update-key.pub", false};
    const struct install_file_verifier verifier = {install_file_usign_verify, &usign};
    image_install_check(fd, &verifier, &usign.error, os, controller, plan);
    return plan->verdict;
}

static enum image_install_verdict judge(const char *name, int usign_status, const char *os,
                                        const char *controller)
{
    int fd;
    assert(copy_named(name, &fd) == IMAGE_INSTALL_COPIED);
    struct image_install_plan plan;
    enum image_install_verdict verdict = check_with(fd, usign_status, os, controller, &plan);
    image_install_discard(fd);
    assert(access(DENEB_INSTALL_FILE, F_OK) && errno == ENOENT);
    return verdict;
}

static void check_versions(void)
{
    assert(install_file_version_compare("1.2.0", "1.2.1") == 1);
    assert(install_file_version_compare("1.2.0", "1.10.0") == 1);
    assert(install_file_version_compare("1.9.999999", "2.0.0") == 1);
    assert(install_file_version_compare("1.2.0", "1.2.0") == 0);
    assert(install_file_version_compare("1.10.0", "1.9.0") == -1);
    assert(install_file_version_compare("2.0.0", "1.999999.999999") == -1);
    const char *invalid[] = {"abcdef012345", "0.0.0-test+319359d207d3", "0.0.0-test+319359d207d3.dirty",
                             "1.2", "1.02.0", "1.2.3-rc", "", "1000000.0.0"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        assert(install_file_version_compare(invalid[i], "1.2.0") == INSTALL_FILE_VERSION_INVALID);
        assert(install_file_version_compare("1.2.0", invalid[i]) == INSTALL_FILE_VERSION_INVALID);
    }
    assert(install_file_version_compare(NULL, "1.2.0") == INSTALL_FILE_VERSION_INVALID);
    /* image/version.sh: a release is valid and not 0.0.0; a test build is
     * 0.0.0-test+ and 12 lowercase hex digits, then .dirty or nothing. */
    assert(install_file_version_release("1.2.0") && install_file_version_release("0.0.1"));
    assert(!install_file_version_release("0.0.0") && !install_file_version_release("0.0.0-test+319359d207d3"));
    assert(install_file_version_test("0.0.0-test+319359d207d3"));
    assert(install_file_version_test("0.0.0-test+319359d207d3.dirty"));
    const char *not_test[] = {"0.0.0-test+319359d207d", "0.0.0-test+319359d207d3a", "0.0.0-test+319359D207D3",
                              "0.0.0-test+319359d207d3-dirty", "0.0.0-test+319359d207d3.dirty.dirty",
                              "1.2.3-test+319359d207d3", "0.0.0-test+", "1.2.0"};
    for (size_t i = 0; i < sizeof(not_test) / sizeof(*not_test); ++i)
        assert(!install_file_version_test(not_test[i]));
    /* The version file: one version and a newline, as image/version.sh
     * writes and reads it. */
    char version[INSTALL_FILE_VERSION_SIZE];
    const char *files[] = {"1.2.0\n", "0.0.0-test+319359d207d3\n", "0.0.0-test+319359d207d3.dirty\n"};
    for (size_t i = 0; i < sizeof(files) / sizeof(*files); ++i) {
        write_text("version", files[i]);
        assert(install_file_read_version("version", version));
        assert(strlen(version) + 1 == strlen(files[i]) && !strncmp(version, files[i], strlen(version)));
    }
    const char *bad_files[] = {"1.2.0", "1.2.0\n\n", "\n1.2.0\n", " 1.2.0\n", "1.2.0\r\n", "0.0.0\n", "01.2.0\n",
                               "v1.2.0\n", "0.0.0-test+319359d207d3.other\n", "\n", "",
                               "1.2.0\n                                                                \n"};
    for (size_t i = 0; i < sizeof(bad_files) / sizeof(*bad_files); ++i) {
        write_text("version", bad_files[i]);
        assert(!install_file_read_version("version", version) && !version[0]);
    }
    write_file("version", "1.2.0\0\n", 7);
    assert(!install_file_read_version("version", version));
    write_file("version", "1.2.0\n\0", 7);
    assert(!install_file_read_version("version", version));
    write_text("release", "1.2.0\n");
    assert(!unlink("version") && !symlink("release", "version"));
    assert(!install_file_read_version("version", version));
    assert(!unlink("version") && !mkdir("version", 0700));
    assert(!install_file_read_version("version", version));
    assert(!rmdir("version"));
    assert(!install_file_read_version("version", version));
    assert(!unlink("release"));
    write_text("version", "1.2.0\n");
}

#ifdef DENEB_USB_MEDIA
static void check_web_versions(void)
{
    /* The filenames deliberately disagree with their signed records. */
    const char *files[] = {"usb/0.1.0", "usb/same", "usb/9.9.9", "usb/3.0.0", "usb/other"};
    const char *versions[] = {"1.10.0", "1.2.0", "1.1.999999", "0.0.0", "4.0.0"};
    for (size_t i = 0; i < sizeof(files) / sizeof(*files); ++i) {
        deneb_update(i == 4 ? "ultimaker_other" : "ultimaker_um2-connect", versions[i]);
        write_file(files[i], data, used);
    }
    usign_exits(0);
    web_scan(true, 0, "{\"signed\":4,\"bad_signature\":0,\"wrong_board\":1,\"stock\":0,\"raw\":0,\"legacy\":0,"
                      "\"newer\":1,\"same\":1,\"older\":1,\"unordered\":1}");
    const char *unordered = "{\"signed\":4,\"bad_signature\":0,\"wrong_board\":1,\"stock\":0,\"raw\":0,\"legacy\":0,"
                            "\"newer\":0,\"same\":0,\"older\":0,\"unordered\":4}";
    write_text("version", "0.0.0-test+319359d207d3.dirty\n");
    web_scan(true, 0, unordered);
    write_text("version", "1.02.0\n");
    web_scan(true, 0, unordered);
    assert(!unlink("version"));
    web_scan(true, 0, unordered);
    write_text("version", "1.2.0\n");
    script("usign", "cat > /dev/null\nprintf '1.4.0\\n' > version\n");
    web_scan(true, 0, unordered);
    write_text("version", "1.2.0\n");
    usign_exits(1);
    web_scan(true, 0, "{\"signed\":0,\"bad_signature\":5,\"wrong_board\":0,\"stock\":0,\"raw\":0,\"legacy\":0,"
                      "\"newer\":0,\"same\":0,\"older\":0,\"unordered\":0}");
    usign_exits(2);
    web_scan(true, 1, "");
    for (size_t i = 0; i < sizeof(files) / sizeof(*files); ++i)
        assert(!unlink(files[i]));
}
#endif

static void check_copy_failures(void)
{
    size_t payload = deneb_update("ultimaker_um2-connect", "1.3.0");
    write_file("usb/update.deneb", data, used);
    int fd = image_install_private();
    int source = open("usb/update.deneb", O_RDONLY | O_CLOEXEC);
    assert(fd >= 0 && source >= 0);
    /* The stick stops answering partway through. */
    fail_read_fd = source;
    fail_read_from = (off_t)payload / 2;
    assert(image_install_copy(source, fd, NULL) == IMAGE_INSTALL_COPY_FAILED);
    fail_read_fd = -1;
    assert(file_size(DENEB_INSTALL_FILE) == 0);
    /* A cancelled copy. */
    atomic_bool cancel = true;
    assert(image_install_copy(source, fd, &cancel) == IMAGE_INSTALL_COPY_FAILED);
    assert(file_size(DENEB_INSTALL_FILE) == 0);
    /* Free RAM below the file plus the reserve refuses before any write. */
    memory((used + DENEB_INSTALL_RESERVE) / 1024 - 1);
    assert(image_install_copy(source, fd, NULL) == IMAGE_INSTALL_NO_SPACE);
    assert(file_size(DENEB_INSTALL_FILE) == 0);
    assert(!unlink("meminfo"));
    assert(image_install_copy(source, fd, NULL) == IMAGE_INSTALL_NO_SPACE);
    write_text("meminfo", "MemTotal: 123456 kB\n");
    assert(image_install_copy(source, fd, NULL) == IMAGE_INSTALL_NO_SPACE);
    memory((used + DENEB_INSTALL_RESERVE + 1023) / 1024);
    /* The RAM disk fills while copying. */
    fail_write = true;
    assert(image_install_copy(source, fd, NULL) == IMAGE_INSTALL_NO_SPACE);
    fail_write = false;
    assert(file_size(DENEB_INSTALL_FILE) == 0);
    /* Enough room: an exact copy. */
    assert(image_install_copy(source, fd, NULL) == IMAGE_INSTALL_COPIED);
    assert(same_bytes(DENEB_INSTALL_FILE, data, used));
    assert(!close(source));
    image_install_discard(fd);
    memory(65536);
    /* A directory and a file larger than the firmware partition. */
    fd = image_install_private();
    source = open("usb", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(fd >= 0 && source >= 0);
    assert(image_install_copy(source, fd, NULL) == IMAGE_INSTALL_COPY_FAILED);
    assert(!close(source));
    source = open("usb/huge.bin", O_CREAT | O_RDWR | O_TRUNC | O_CLOEXEC, 0600);
    assert(source >= 0 && !ftruncate(source, 0x1f30000 + 1));
    assert(image_install_copy(source, fd, NULL) == IMAGE_INSTALL_WRONG_BOARD);
    assert(!close(source) && !unlink("usb/huge.bin"));
    image_install_discard(fd);
    /* The screen keeps every verdict the copy gives, from the child too. */
    assert(copy_reply(IMAGE_INSTALL_COPIED) == IMAGE_INSTALL_COPIED);
    assert(copy_reply(IMAGE_INSTALL_NO_SPACE) == IMAGE_INSTALL_NO_SPACE);
    assert(copy_reply(IMAGE_INSTALL_WRONG_BOARD) == IMAGE_INSTALL_WRONG_BOARD);
    assert(copy_reply(IMAGE_INSTALL_COPY_FAILED) == IMAGE_INSTALL_COPY_FAILED);
    assert(copy_reply(IMAGE_INSTALL_UPDATE) == IMAGE_INSTALL_COPY_FAILED);
    assert(copy_reply(IMAGE_INSTALL_STOCK) == IMAGE_INSTALL_COPY_FAILED);
#ifdef DENEB_IMAGE_INSTALL_RECOVERY
    assert(copy_reply(IMAGE_INSTALL_REINSTALL) == IMAGE_INSTALL_COPY_FAILED);
    assert(copy_reply(IMAGE_INSTALL_DOWNGRADE) == IMAGE_INSTALL_COPY_FAILED);
#endif
    assert(copy_reply(-1) == IMAGE_INSTALL_COPY_FAILED);
    assert(copy_reply(IMAGE_INSTALL_VERDICTS) == IMAGE_INSTALL_COPY_FAILED);
    /* The private directory must be ours alone. */
    assert(!chmod("install", 0755));
    assert(image_install_private() < 0);
    assert(!chmod("install", 0700));
    assert(!unlink("usb/update.deneb"));
}

static void check_verdicts(void)
{
    deneb_update("ultimaker_um2-connect", "1.3.0");
    write_file("usb/update.deneb", data, used);
    assert(judge("usb/update.deneb", 0, "1.2.0", "2022.4.4") == IMAGE_INSTALL_UPDATE);
    assert(judge("usb/update.deneb", 1, "1.2.0", "2022.4.4") == IMAGE_INSTALL_BAD_SIGNATURE);
    /* usign that cannot give a verdict is no verdict. */
    assert(judge("usb/update.deneb", 2, "1.2.0", "2022.4.4") == IMAGE_INSTALL_CHECK_ERROR);
#ifdef DENEB_IMAGE_INSTALL_RECOVERY
    assert(judge("usb/update.deneb", 0, "1.3.0", "2022.4.4") == IMAGE_INSTALL_REINSTALL);
    assert(judge("usb/update.deneb", 0, "1.10.0", "2022.4.4") == IMAGE_INSTALL_DOWNGRADE);
    assert(judge("usb/update.deneb", 0, "1.3.0", "2022.4.3") == IMAGE_INSTALL_CONTROLLER);
    assert(judge("usb/update.deneb", 0, "1.10.0", "2022.4.5") == IMAGE_INSTALL_CONTROLLER);
    assert(judge("usb/update.deneb", 1, "1.10.0", "2022.4.4") == IMAGE_INSTALL_BAD_SIGNATURE);
#else
    assert(judge("usb/update.deneb", 0, "1.3.0", "2022.4.4") == IMAGE_INSTALL_NOT_NEWER);
    assert(judge("usb/update.deneb", 0, "1.10.0", "2022.4.4") == IMAGE_INSTALL_NOT_NEWER);
#endif
    /* A test build, named 0.0.0-test+COMMIT by image/version.sh, has no
     * release version to order. */
    assert(judge("usb/update.deneb", 0, "0.0.0-test+319359d207d3", "2022.4.4") == IMAGE_INSTALL_NO_VERSION);
    assert(judge("usb/update.deneb", 0, "0.0.0-test+319359d207d3.dirty", "2022.4.4") == IMAGE_INSTALL_NO_VERSION);
    assert(judge("usb/update.deneb", 0, "abcdef012345", "2022.4.4") == IMAGE_INSTALL_NO_VERSION);
    assert(judge("usb/update.deneb", 0, "0.0.0", "2022.4.4") == IMAGE_INSTALL_NO_VERSION);
    assert(judge("usb/update.deneb", 0, "", "2022.4.4") == IMAGE_INSTALL_NO_VERSION);
    assert(judge("usb/update.deneb", 0, NULL, "2022.4.4") == IMAGE_INSTALL_NO_VERSION);
    /* Newer controller firmware: the image cannot program it yet. */
    assert(judge("usb/update.deneb", 0, "1.2.0", "2022.4.3") == IMAGE_INSTALL_CONTROLLER);
    assert(judge("usb/update.deneb", 0, "1.2.0", "2022.4.5") == IMAGE_INSTALL_CONTROLLER);
    /* A test image signs as 0.0.0, older than every release. */
    deneb_update("ultimaker_um2-connect", "0.0.0");
    write_file("usb/test-build.deneb", data, used);
    assert(judge("usb/test-build.deneb", 0, "0.0.1", "2022.4.4") == IMAGE_INSTALL_NOT_NEWER);
    assert(judge("usb/test-build.deneb", 0, "0.0.0-test+319359d207d3", "2022.4.4") == IMAGE_INSTALL_NO_VERSION);
    assert(!unlink("usb/test-build.deneb"));
    deneb_update("ultimaker_other", "1.3.0");
    write_file("usb/other.deneb", data, used);
    assert(judge("usb/other.deneb", 0, "1.2.0", "2022.4.4") == IMAGE_INSTALL_WRONG_BOARD);
    assert(judge("usb/other.deneb", 0, "1.10.0", "2022.4.4") == IMAGE_INSTALL_WRONG_BOARD);
    sysupgrade_image("ultimaker_um2-connect");
    write_file("usb/openwrt.bin", data, used);
    assert(judge("usb/openwrt.bin", 0, "1.2.0", "2022.4.4") == IMAGE_INSTALL_RAW_OPENWRT);
    stock_payload("usb/omega2.bin");
    assert(judge("usb/omega2.bin", 0, "1.2.0", "2022.4.4") == IMAGE_INSTALL_STOCK);
    stock_archive("usb/UM2C.img");
    assert(judge("usb/UM2C.img", 0, "1.2.0", "2022.4.4") == IMAGE_INSTALL_STOCK_ARCHIVE);
    legacy_package("usb/old.deneb");
    assert(judge("usb/old.deneb", 0, "1.2.0", "2022.4.4") == IMAGE_INSTALL_LEGACY);
    write_text("usb/notes.txt", "notes notes notes notes notes notes notes notes notes notes notes notes notes notes");
    assert(judge("usb/notes.txt", 0, "1.2.0", "2022.4.4") == IMAGE_INSTALL_UNKNOWN);
#ifdef DENEB_USB_MEDIA
    /* Stock includes both the recognized archive and its payload. A
     * failed verifier or unreadable mount invalidates the entire report. */
    web_scan(false, 0, "{\"signed\":1,\"bad_signature\":0,\"wrong_board\":1,\"stock\":2,\"raw\":1,\"legacy\":1}");
    usign_exits(1);
    web_scan(false, 0, "{\"signed\":0,\"bad_signature\":2,\"wrong_board\":0,\"stock\":2,\"raw\":1,\"legacy\":1}");
    usign_exits(2);
    web_scan(false, 1, "");
    usign_exits(0);
    write_text("wrong-mount", "");
    web_scan(false, 1, "");
    assert(!unlink("wrong-mount"));
    web_media = USB_MEDIA_ABSENT;
    web_scan(false, 2, "");
    web_scan(true, 2, "");
    web_media = USB_MEDIA_BUSY;
    web_scan(false, 3, "");
    web_scan(true, 3, "");
    web_media = 0;
#endif
    const char *names[] = {"other.deneb", "openwrt.bin", "omega2.bin", "UM2C.img", "old.deneb", "notes.txt"};
    char path[32];
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i) {
        snprintf(path, sizeof(path), "usb/%s", names[i]);
        assert(!unlink(path));
    }

    /* An update is cut to its signed sysupgrade payload and made
     * read-only. Any later change to the copy is detected. */
    size_t payload = deneb_update("ultimaker_um2-connect", "1.3.0");
    write_file("usb/update.deneb", data, used);
    int fd;
    struct image_install_plan plan;
    assert(copy_named("usb/update.deneb", &fd) == IMAGE_INSTALL_COPIED);
    assert(check_with(fd, 0, "1.2.0", "2022.4.4", &plan) == IMAGE_INSTALL_UPDATE);
    assert(!strcmp(plan.os, "1.3.0") && !strcmp(plan.controller, "2022.4.4") && plan.size == payload);
    assert(same_bytes(DENEB_INSTALL_FILE, data, payload));
    struct stat st;
    assert(!stat(DENEB_INSTALL_FILE, &st) && (st.st_mode & 0777) == 0400);
    assert(image_install_unchanged(fd, &plan));
    assert(!fchmod(fd, 0600));
    assert(!image_install_unchanged(fd, &plan));
    assert(!fchmod(fd, 0400));
    assert(image_install_unchanged(fd, &plan));
    /* A write in a later clock tick changes the modification time. */
    usleep(20000);
    assert(pwrite(fd, "x", 1, 0) == 1);
    assert(!image_install_unchanged(fd, &plan));
    image_install_discard(fd);
    /* The name must still be the checked copy. */
    assert(copy_named("usb/update.deneb", &fd) == IMAGE_INSTALL_COPIED);
    assert(check_with(fd, 0, "1.2.0", "2022.4.4", &plan) == IMAGE_INSTALL_UPDATE);
    assert(!rename(DENEB_INSTALL_FILE, "install/moved"));
    write_file(DENEB_INSTALL_FILE, data, payload);
    assert(!chmod(DENEB_INSTALL_FILE, 0400));
    assert(!image_install_unchanged(fd, &plan));
    assert(!unlink("install/moved"));
    image_install_discard(fd);
    assert(!unlink(DENEB_INSTALL_FILE));
    /* Refused plans are never unchanged copies. */
    plan.verdict = IMAGE_INSTALL_NOT_NEWER;
    assert(!image_install_unchanged(-1, &plan));
}

/* Replace the USB file after the copy. The verdict must come from the copy. */
static void check_swap_after_copy(void)
{
    size_t payload = deneb_update("ultimaker_um2-connect", "1.3.0");
    unsigned char *original = malloc(payload);
    assert(original);
    memcpy(original, data, payload);
    write_file("usb/update.deneb", data, used);
    int fd;
    struct image_install_plan plan;
    assert(copy_named("usb/update.deneb", &fd) == IMAGE_INSTALL_COPIED);
    sysupgrade_image("ultimaker_um2-connect");
    write_file("usb/update.deneb", data, used);
    assert(check_with(fd, 0, "1.2.0", "2022.4.4", &plan) == IMAGE_INSTALL_UPDATE);
    assert(same_bytes(DENEB_INSTALL_FILE, original, payload));
    image_install_discard(fd);
    /* The other way: a raw OpenWrt copy stays refused after the stick
     * gets a valid update. */
    assert(copy_named("usb/update.deneb", &fd) == IMAGE_INSTALL_COPIED);
    deneb_update("ultimaker_um2-connect", "1.3.0");
    write_file("usb/update.deneb", data, used);
    assert(check_with(fd, 0, "1.2.0", "2022.4.4", &plan) == IMAGE_INSTALL_RAW_OPENWRT);
    image_install_discard(fd);
    free(original);
    assert(!unlink("usb/update.deneb"));
}

/* ---- The screens ---- */

static int swap_after_copy;
static void after_copy(void)
{
    if (!swap_after_copy)
        return;
    swap_after_copy = 0;
    sysupgrade_image("ultimaker_um2-connect");
    write_file("usb/update.deneb", data, used);
}

static lv_obj_t *visible(void)
{
    lv_obj_t *screen = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_update_layout(screen);
    return screen;
}

static void tap(lv_obj_t *button)
{
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
}

static void scan_stick(void)
{
    screen_mgr_push(&screen_update);
    tap(scan_button);
    for (int i = 0; i < 5000 && atomic_load(&result) == SCANNING; i++)
        usleep(1000);
    assert(atomic_load(&result) >= 0);
    screen_update.refresh();
}

static int sysupgrade_calls(void)
{
    off_t size = file_size("sysupgrade.log");
    if (size <= 0)
        return 0;
    char text[512];
    int fd = open("sysupgrade.log", O_RDONLY | O_CLOEXEC);
    ssize_t n = read(fd, text, sizeof(text) - 1);
    assert(fd >= 0 && n >= 0 && !close(fd));
    text[n] = 0;
    int calls = 0;
    for (const char *p = text; (p = strstr(p, "call\n")); p += 5)
        ++calls;
    return calls;
}

/* Open the installer from the scan screen and prepare the file at index. */
static enum image_install_verdict prepare_choice(int index)
{
    assert(!lv_obj_has_state(install_button, LV_STATE_DISABLED));
    tap(install_button);
    assert(!strcmp(screen_mgr_current_name(), "install.title"));
    assert(ui.count >= index + 1 && !lv_obj_is_hidden(ui.files[index]));
    assert(lv_obj_has_state(ui.confirm, LV_STATE_DISABLED));
    tap(ui.files[index]);
    for (int i = 0; i < 10000 && ui.preparing; i++) {
        usleep(1000);
        screen_image_install.refresh();
    }
    assert(!ui.preparing && atomic_load(&worker_state) == IDLE);
    for (int i = 0; i < ui.count; ++i)
        assert(lv_obj_is_hidden(ui.files[i]));
    if (!image_install_offered(ui.plan.verdict))
        assert(ui.fd < 0 && lv_obj_has_state(ui.confirm, LV_STATE_DISABLED));
    return ui.plan.verdict;
}

/* The scan's words for a kind, after "Refused: ". */
static bool refused_with(const char *key)
{
    char text[160];
    snprintf(text, sizeof(text), "%s%s", locale_get("update.refused"), locale_get(key));
    return !strcmp(lv_label_get_text(ui.text), text);
}

static void leave_installer(void)
{
    tap(ui.cancel);
    assert(!strcmp(screen_mgr_current_name(), "maintenance.update_firmware"));
    assert(access(DENEB_INSTALL_FILE, F_OK) && errno == ENOENT);
}

static void stick_fixtures(void)
{
    deneb_update("ultimaker_um2-connect", "1.3.0");
    write_file("usb/update.deneb", data, used);
    stock_payload("usb/omega2.bin");
    sysupgrade_image("ultimaker_um2-connect");
    write_file("usb/openwrt.bin", data, used);
    legacy_package("usb/old.deneb");
}

static void check_offer(void)
{
    usign_exits(0);
    stick_fixtures();
    scan_stick();
    /* Only the signed update and UltiMaker firmware are offered. */
    assert(offered_count == 2);
    for (int i = 0; i < offered_count; ++i)
        assert(!strcmp(offered[i].name, "update.deneb") || !strcmp(offered[i].name, "omega2.bin"));
    lv_obj_t *screen = visible();
    assert(lv_obj_get_y2(lv_obj_get_child(screen, 2)) < lv_obj_get_y(install_button));
    /* A refused signature offers nothing. */
    usign_exits(1);
    assert(!unlink("usb/omega2.bin"));
    tap(scan_button);
    for (int i = 0; i < 5000 && atomic_load(&result) == SCANNING; i++)
        usleep(1000);
    screen_update.refresh();
    assert(offered_count == 0 && lv_obj_has_state(install_button, LV_STATE_DISABLED));
    screen_mgr_pop();
    usign_exits(0);
    stock_payload("usb/omega2.bin");
}

static int index_of(const char *name)
{
    for (int i = 0; i < ui.count; ++i)
        if (!strcmp(ui.choices[i].name, name))
            return i;
    assert(0);
    return -1;
}

static void check_prepared_update(void)
{
    assert(prepare_choice(index_of("update.deneb")) == IMAGE_INSTALL_UPDATE);
    const char *text = lv_label_get_text(ui.text);
    assert(strstr(text, "1.3.0") && strstr(text, "2022.4.4"));
    assert(!strcmp(lv_label_get_text(ui.confirm_label), locale_get("install.confirm")));
    assert(!access(DENEB_INSTALL_FILE, F_OK));
}

/* The installer reads the installed version from the image's version
 * file, as image/version.sh writes it. A release offers a newer release; a
 * test build, or a missing or malformed file, offers nothing. */
static void check_installed_version(void)
{
    screen_mgr_push(&screen_update);
    tap(scan_button);
    for (int i = 0; i < 5000 && atomic_load(&result) == SCANNING; i++)
        usleep(1000);
    screen_update.refresh();
    /* Open the installer once so it lists the stick's files. */
    tap(install_button);
    tap(ui.cancel);
    write_text("version", "1.2.999999\n");
    check_prepared_update();
    leave_installer();
    write_text("version", "1.3.0\n");
#ifdef DENEB_IMAGE_INSTALL_RECOVERY
    assert(prepare_choice(index_of("update.deneb")) == IMAGE_INSTALL_REINSTALL);
    assert(!lv_obj_has_state(ui.confirm, LV_STATE_DISABLED));
    assert(!strcmp(lv_label_get_text(ui.confirm_label), "Reinstall"));
#else
    assert(prepare_choice(index_of("update.deneb")) == IMAGE_INSTALL_NOT_NEWER);
    assert(lv_obj_has_state(ui.confirm, LV_STATE_DISABLED));
    leave_installer();
    write_text("version", "1.10.0\n");
    assert(prepare_choice(index_of("update.deneb")) == IMAGE_INSTALL_NOT_NEWER);
    assert(lv_obj_has_state(ui.confirm, LV_STATE_DISABLED));
#endif
    leave_installer();
    const char *refused[] = {"0.0.0-test+319359d207d3\n", "0.0.0-test+319359d207d3.dirty\n", "0.0.0\n",
                             "1.2.0", "1.2.0\n\n", "v1.2.0\n", ""};
    for (size_t i = 0; i <= sizeof(refused) / sizeof(*refused); ++i) {
        if (i < sizeof(refused) / sizeof(*refused))
            write_text("version", refused[i]);
        else
            assert(!unlink("version"));
        assert(prepare_choice(index_of("update.deneb")) == IMAGE_INSTALL_NO_VERSION);
        assert(!strcmp(lv_label_get_text(ui.text), locale_get("install.no_version")));
        assert(lv_obj_has_state(ui.confirm, LV_STATE_DISABLED));
        leave_installer();
    }
    write_text("version", "1.2.0\n");
    screen_mgr_pop();
}

#ifdef DENEB_IMAGE_INSTALL
/* The updating state's next tick, after it was drawn, runs the write. */
static void run_write(void)
{
    assert(!strcmp(screen_mgr_current_name(), "install.updating"));
    screen_image_installing.refresh();
}

static void simulate_restart(void)
{
    assert(!strcmp(screen_mgr_current_name(), "install.updating"));
    lv_obj_t *buttons = visible();
    assert(lv_obj_get_child_count(buttons) == 1);
    /* Nothing leaves the updating state: no Back, a locked installer. */
    image_install_offer(offered, offered_count);
    assert(!strcmp(screen_mgr_current_name(), "install.updating"));
    assert(deneb_background_action_share(DENEB_SETUP_LOCK) < 0 && errno == EWOULDBLOCK);
    screen_mgr_pop();
    tap(ui.cancel);
    assert(!strcmp(screen_mgr_current_name(), "install.title"));
    assert(!close(ui.lock));
    ui.lock = -1;
    screen_mgr_pop();
    assert(!deneb_background_action_running(DENEB_SETUP_LOCK));
    assert(!unlink("sysupgrade.log"));
}

static void check_refusals(void)
{
    script("sysupgrade", "echo call >> sysupgrade.log\nexit 0\n");
    screen_mgr_push(&screen_update);
    tap(scan_button);
    for (int i = 0; i < 5000 && atomic_load(&result) == SCANNING; i++)
        usleep(1000);
    screen_update.refresh();
    bool *flags[] = {&printing, &stopping, &disconnected};
    for (size_t i = 0; i < sizeof(flags) / sizeof(*flags); ++i) {
        /* Refused when the file is chosen... */
        *flags[i] = true;
        tap(install_button);
        tap(ui.files[0]);
        assert(!ui.preparing && !strcmp(lv_label_get_text(ui.text), locale_get("install.busy")));
        *flags[i] = false;
        leave_installer();
        /* ...and when Install is tapped. */
        check_prepared_update();
        *flags[i] = true;
        tap(ui.confirm);
        *flags[i] = false;
        assert(!strcmp(lv_label_get_text(ui.text), locale_get("install.busy")));
        assert(lv_obj_has_state(ui.confirm, LV_STATE_DISABLED) && ui.lock < 0);
        leave_installer();
    }
    /* An upload holds a shared lease on the maintenance lock. */
    int upload = deneb_background_action_share(DENEB_SETUP_LOCK);
    assert(upload >= 0);
    tap(install_button);
    tap(ui.files[0]);
    assert(!strcmp(lv_label_get_text(ui.text), locale_get("install.busy")));
    leave_installer();
    assert(!close(upload));
    /* An upload that starts after the check. */
    check_prepared_update();
    upload = deneb_background_action_share(DENEB_SETUP_LOCK);
    assert(upload >= 0);
    tap(ui.confirm);
    assert(!strcmp(lv_label_get_text(ui.text), locale_get("install.busy")) && ui.lock < 0);
    assert(!close(upload));
    leave_installer();
    /* A copy changed after the check is not written. */
    check_prepared_update();
    assert(!chmod(DENEB_INSTALL_FILE, 0600));
    tap(ui.confirm);
    assert(!strcmp(lv_label_get_text(ui.text), locale_get("install.check_error")) && ui.lock < 0);
    leave_installer();
    /* The executor refuses without the lock. */
    check_prepared_update();
    assert(image_install_write(ui.fd, &ui.plan) == IMAGE_INSTALL_WRITE_NOT_STARTED);
    leave_installer();
    /* Cancel after the check. */
    check_prepared_update();
    leave_installer();
    assert(sysupgrade_calls() == 0);
}

static void check_update_install(void)
{
    /* The stick changes after the copy. The checked copy is written. */
    size_t payload = deneb_update("ultimaker_um2-connect", "1.3.0");
    unsigned char *original = malloc(payload);
    assert(original);
    memcpy(original, data, payload);
    swap_after_copy = 1;
    check_prepared_update();
    assert(!swap_after_copy);
    script("sysupgrade",
           "for last; do :; done\n"
           "{ echo call; printf '%s\\n' \"$@\"; } >> sysupgrade.log\n"
           "cat \"$last\" > sysupgrade.image\n"
           "test ! -f sysupgrade.fail\n");
    tap(ui.confirm);
    /* Nothing is written until the updating state has been drawn. */
    assert(!strcmp(screen_mgr_current_name(), "install.updating") && sysupgrade_calls() == 0);
    assert(!strcmp(lv_label_get_text(installing_status), locale_get("install.installing")));
    run_write();
    assert(sysupgrade_calls() == 1);
    char expected[96];
    snprintf(expected, sizeof(expected), "call\n%s\n", DENEB_INSTALL_FILE);
    assert(same_bytes("sysupgrade.log", expected, strlen(expected)));
    assert(same_bytes("sysupgrade.image", original, payload));
    assert(!strcmp(lv_label_get_text(installing_status), locale_get("install.installing")));
    simulate_restart();
    assert(!unlink("sysupgrade.image"));
    /* Restore the stick. */
    deneb_update("ultimaker_um2-connect", "1.3.0");
    write_file("usb/update.deneb", data, used);
    free(original);

    /* A failed sysupgrade keeps the locked updating state. */
    write_text("sysupgrade.fail", "");
    check_prepared_update();
    tap(ui.confirm);
    run_write();
    assert(sysupgrade_calls() == 1);
    assert(!strcmp(lv_label_get_text(installing_status), locale_get("install.failed")));
    simulate_restart();
    assert(!unlink("sysupgrade.fail") && !unlink("sysupgrade.image"));

    /* sysupgrade cannot start: nothing ran, so the screen returns to the
     * installer, releases the lock and discards the copy. */
    assert(!rename("sysupgrade", "sysupgrade.saved"));
    check_prepared_update();
    tap(ui.confirm);
    run_write();
    assert(!strcmp(screen_mgr_current_name(), "install.title"));
    assert(!strcmp(lv_label_get_text(ui.text), locale_get("install.not_started")));
    assert(ui.lock < 0 && !deneb_background_action_running(DENEB_SETUP_LOCK));
    assert(lv_obj_has_state(ui.confirm, LV_STATE_DISABLED) && !lv_obj_has_state(ui.cancel, LV_STATE_DISABLED));
    leave_installer();
    assert(!rename("sysupgrade.saved", "sysupgrade") && sysupgrade_calls() == 0);
}

#ifdef DENEB_IMAGE_INSTALL_RECOVERY
static void check_recovery_install(void)
{
    int index = index_of("update.deneb");
    /* Use the same recorder as a normal update. Require the exact signed
     * message on the private copy, including its version metadata. */
    size_t payload = deneb_update("ultimaker_um2-connect", "1.3.0");
    write_file("expected", data, used - 64);
    script("usign", "cmp -s expected -\n");
    write_text("version", "1.3.0\n");
    assert(prepare_choice(index) == IMAGE_INSTALL_REINSTALL);
    assert(strstr(lv_label_get_text(ui.text), "Reinstall Deneb 1.3.0"));
    assert(strstr(lv_label_get_text(ui.text), "Settings, passwords and SD card files are kept"));
    assert(!strcmp(lv_label_get_text(ui.confirm_label), "Reinstall"));
    assert(lv_color_eq(lv_obj_get_style_text_color(ui.text, 0), lv_color_hex(UI_COLOR_DANGER)));
    /* The same file would now be a downgrade. Never keep settings on
     * the strength of stale confirmation. */
    write_text("version", "1.4.0\n");
    tap(ui.confirm);
    assert(!strcmp(lv_label_get_text(ui.text), locale_get("install.check_error")));
    assert(ui.lock < 0 && sysupgrade_calls() == 0);
    leave_installer();

    write_text("version", "1.3.0\n");
    assert(prepare_choice(index) == IMAGE_INSTALL_REINSTALL);
    tap(ui.confirm);
    assert(sysupgrade_calls() == 0);
    run_write();
    const char reinstall[] = "call\n" DENEB_INSTALL_FILE "\n";
    assert(same_bytes("sysupgrade.log", reinstall, sizeof(reinstall) - 1));
    assert(same_bytes("sysupgrade.image", data, payload));
    simulate_restart();
    assert(!unlink("sysupgrade.image"));

    /* Both versions at maximum width. Keep the warning and destructive
     * action visible together at 320 x 240. */
    write_text("version", "999999.999999.999999\n");
    payload = deneb_update("ultimaker_um2-connect", "999999.999999.999998");
    write_file("usb/update.deneb", data, used);
    assert(prepare_choice(index) == IMAGE_INSTALL_BAD_SIGNATURE);
    assert(ui.fd < 0 && lv_obj_has_state(ui.confirm, LV_STATE_DISABLED));
    leave_installer();
    write_file("expected", data, used - 64);
    assert(prepare_choice(index) == IMAGE_INSTALL_DOWNGRADE);
    visible();
    const char *text = lv_label_get_text(ui.text);
    assert(strstr(text, "999999.999999.999999 to 999999.999999.999998"));
    assert(strstr(text, "may lack security fixes") && strstr(text, "Erases settings and passwords"));
    assert(lv_color_eq(lv_obj_get_style_text_color(ui.text, 0), lv_color_hex(UI_COLOR_DANGER)));
    assert(!strcmp(lv_label_get_text(ui.confirm_label), "Erase & revert"));
    assert(lv_obj_get_y2(ui.text) < lv_obj_get_y(ui.confirm));
    assert(lv_obj_get_width(ui.confirm_label) <= lv_obj_get_content_width(ui.confirm));
    assert(lv_obj_get_height(ui.confirm_label) <= lv_obj_get_content_height(ui.confirm));
    assert(!lv_obj_has_state(ui.confirm, LV_STATE_DISABLED));
    assert(image_install_write(ui.fd, &ui.plan) == IMAGE_INSTALL_WRITE_NOT_STARTED);
    leave_installer();
    assert(sysupgrade_calls() == 0);

    assert(prepare_choice(index) == IMAGE_INSTALL_DOWNGRADE);
    int upload = deneb_background_action_share(DENEB_SETUP_LOCK);
    assert(upload >= 0);
    tap(ui.confirm);
    assert(!strcmp(lv_label_get_text(ui.text), locale_get("install.busy")));
    assert(!close(upload));
    leave_installer();
    /* Even after confirmation, a modified RAM copy stops the handoff. */
    assert(prepare_choice(index) == IMAGE_INSTALL_DOWNGRADE);
    tap(ui.confirm);
    assert(!chmod(DENEB_INSTALL_FILE, 0600));
    run_write();
    assert(!strcmp(lv_label_get_text(ui.text), locale_get("install.not_started")));
    leave_installer();
    assert(sysupgrade_calls() == 0);

    assert(prepare_choice(index) == IMAGE_INSTALL_DOWNGRADE);
    tap(ui.confirm);
    assert(sysupgrade_calls() == 0);
    run_write();
    const char downgrade[] = "call\n-n\n" DENEB_INSTALL_FILE "\n";
    assert(same_bytes("sysupgrade.log", downgrade, sizeof(downgrade) - 1));
    assert(same_bytes("sysupgrade.image", data, payload));
    simulate_restart();
    assert(!unlink("sysupgrade.image") && !unlink("expected"));
    write_text("version", "1.2.0\n");
    usign_exits(0);
}
#endif

static void check_stock_install(void)
{
    /* Named, warned in red, Cancel writes nothing. */
    assert(prepare_choice(index_of("omega2.bin")) == IMAGE_INSTALL_STOCK);
    assert(!strcmp(lv_label_get_text(ui.text), locale_get("install.stock_warning")));
    assert(lv_color_eq(lv_obj_get_style_text_color(ui.text, 0), lv_color_hex(UI_COLOR_DANGER)));
    assert(!strcmp(lv_label_get_text(ui.confirm_label), locale_get("install.confirm_stock")));
    assert(!lv_obj_has_state(ui.confirm, LV_STATE_DISABLED));
    leave_installer();
    assert(sysupgrade_calls() == 0);
    /* Confirm: settings are not kept and the format check is skipped,
     * because the full SHA-256 of the copy was checked instead. */
    assert(prepare_choice(index_of("omega2.bin")) == IMAGE_INSTALL_STOCK);
    tap(ui.confirm);
    run_write();
    char expected[96];
    snprintf(expected, sizeof(expected), "call\n-n\n-F\n%s\n", DENEB_INSTALL_FILE);
    assert(same_bytes("sysupgrade.log", expected, strlen(expected)));
    assert(file_size("sysupgrade.image") == STOCK_PAYLOAD_SIZE);
    simulate_restart();
    assert(!unlink("sysupgrade.image"));
}

/* The stick changes between the scan and the choice: the copy is raw
 * OpenWrt and is refused. */
static void check_swap_before_copy(void)
{
    sysupgrade_image("ultimaker_um2-connect");
    write_file("usb/update.deneb", data, used);
    assert(prepare_choice(index_of("update.deneb")) == IMAGE_INSTALL_RAW_OPENWRT);
    assert(refused_with("update.openwrt"));
    assert(lv_obj_has_state(ui.confirm, LV_STATE_DISABLED));
    leave_installer();
    /* A bad signature, a wrong board and a test image, through the screen. */
    usign_exits(1);
    deneb_update("ultimaker_um2-connect", "1.3.0");
    write_file("usb/update.deneb", data, used);
    assert(prepare_choice(index_of("update.deneb")) == IMAGE_INSTALL_BAD_SIGNATURE);
    assert(refused_with("update.bad_signature"));
    leave_installer();
    usign_exits(0);
    deneb_update("ultimaker_other", "1.3.0");
    write_file("usb/update.deneb", data, used);
    assert(prepare_choice(index_of("update.deneb")) == IMAGE_INSTALL_WRONG_BOARD);
    leave_installer();
    deneb_update("ultimaker_um2-connect", "1.2.0");
    write_file("usb/update.deneb", data, used);
#ifdef DENEB_IMAGE_INSTALL_RECOVERY
    assert(prepare_choice(index_of("update.deneb")) == IMAGE_INSTALL_REINSTALL);
    assert(!strcmp(lv_label_get_text(ui.confirm_label), "Reinstall"));
#else
    assert(prepare_choice(index_of("update.deneb")) == IMAGE_INSTALL_NOT_NEWER);
    assert(!strcmp(lv_label_get_text(ui.text), locale_get("install.not_newer")));
#endif
    leave_installer();
    deneb_update("ultimaker_um2-connect", "0.0.0");
    write_file("usb/update.deneb", data, used);
    assert(prepare_choice(index_of("update.deneb")) == IMAGE_INSTALL_NOT_NEWER);
    assert(!strcmp(lv_label_get_text(ui.text), locale_get("install.not_newer")));
    leave_installer();
    deneb_update("ultimaker_um2-connect", "1.3.0");
    write_file("usb/update.deneb", data, used);
}
#endif

/* Both the direct copy and the USB child must preserve copy errors. */
static void check_copy_refusals(void)
{
    /* Not enough RAM for the copy. */
    memory(1024);
    assert(prepare_choice(index_of("update.deneb")) == IMAGE_INSTALL_NO_SPACE);
    assert(!strcmp(lv_label_get_text(ui.text), locale_get("install.no_space")));
    leave_installer();
    memory(65536);
    /* A file larger than the firmware partition, named as the scan saw. */
    assert(!rename("usb/update.deneb", "update.saved"));
    int huge = open("usb/update.deneb", O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0600);
    assert(huge >= 0 && !ftruncate(huge, 0x1f30000 + 1) && !close(huge));
    assert(prepare_choice(index_of("update.deneb")) == IMAGE_INSTALL_WRONG_BOARD);
    assert(refused_with("update.wrong_board"));
    leave_installer();
    assert(!rename("update.saved", "usb/update.deneb"));
    /* The file is gone when it is copied. */
    assert(!rename("usb/update.deneb", "update.saved"));
    assert(prepare_choice(index_of("update.deneb")) == IMAGE_INSTALL_COPY_FAILED);
    leave_installer();
    assert(!rename("update.saved", "usb/update.deneb"));
    assert(sysupgrade_calls() == 0);
}

#ifndef DENEB_IMAGE_INSTALL
/* Every image: the copy is checked, but nothing can be written. */
static void check_disabled(void)
{
    script("sysupgrade", "echo call >> sysupgrade.log\n");
    assert(!executor);
    /* Exercise many reads in both children with a roughly release-sized
     * fixture. Accept only the expected signed message, on the stick and
     * again when the installer checks its private copy. */
    filesystem_padding = 6U << 20;
    size_t payload = deneb_update("ultimaker_um2-connect", "1.3.0");
    write_file("usb/update.deneb", data, used);
    write_file("expected", data, used - 64);
    script("usign", "printf . >> checks\ncmp -s expected -\n");
    scan_stick();
    assert(file_size("checks") == 1);
    tap(install_button);
    assert(!strcmp(lv_label_get_text(ui.notice), locale_get("install.disabled")));
    tap(ui.cancel);
    check_prepared_update();
    assert(file_size("checks") == 2);
    assert(same_bytes(DENEB_INSTALL_FILE, data, payload));
    assert(lv_obj_has_state(ui.confirm, LV_STATE_DISABLED));
    tap(ui.confirm);
    assert(ui.lock < 0 && !strcmp(screen_mgr_current_name(), "install.title"));
    leave_installer();

    /* Only the signed version changes after discovery, at the same name
     * and size. The earlier positive verdict must not reach confirmation. */
    int update = index_of("update.deneb");
    assert(!rename("usb/update.deneb", "scanned"));
    deneb_update("ultimaker_um2-connect", "1.4.0");
    write_file("usb/update.deneb", data, used);
    assert(prepare_choice(update) == IMAGE_INSTALL_BAD_SIGNATURE);
    assert(file_size("checks") == 3 && refused_with("update.bad_signature") && ui.fd < 0);
    leave_installer();
    assert(!rename("scanned", "usb/update.deneb"));

    check_copy_refusals();
    assert(file_size("checks") == 3);

    const char *changes[] = {"changed-drive", "wrong-mount", "replace-copy"};
    for (size_t i = 0; i < sizeof(changes) / sizeof(*changes); ++i) {
        write_text(changes[i], "");
        assert(prepare_choice(update) == IMAGE_INSTALL_COPY_FAILED);
        assert(file_size("checks") == 3 && ui.fd < 0 && lv_obj_has_state(ui.confirm, LV_STATE_DISABLED));
        assert(!unlink(changes[i]));
        if (!strcmp(changes[i], "replace-copy")) {
            /* The child must not write the replacement, and the parent
             * must not discard a name it no longer owns. */
            assert(same_bytes(DENEB_INSTALL_FILE, "replacement", 11));
            assert(!unlink(DENEB_INSTALL_FILE) && !unlink("install/previous"));
        }
        leave_installer();
    }
    assert(prepare_choice(index_of("omega2.bin")) == IMAGE_INSTALL_STOCK);
    assert(lv_color_eq(lv_obj_get_style_text_color(ui.text, 0), lv_color_hex(UI_COLOR_DANGER)));
    assert(lv_obj_has_state(ui.confirm, LV_STATE_DISABLED));
    tap(ui.confirm);
    leave_installer();
    assert(sysupgrade_calls() == 0);
    screen_mgr_pop();
}
#endif

static void check_caption(lv_obj_t *button)
{
    lv_obj_t *caption = lv_obj_get_child(button, 0);
    assert(lv_obj_get_width(caption) <= lv_obj_get_content_width(button));
    assert(lv_obj_get_height(caption) <= lv_obj_get_content_height(button));
}

static void check_confirmation(enum image_install_verdict verdict, const char *button,
                               const char *first, const char *second)
{
    ui.plan.verdict = verdict;
    show_plan();
    lv_refr_now(NULL);
    const char *text = lv_label_get_text(ui.text);
    if (first) {
        const char *a = strstr(text, first), *b = strstr(text, second);
        assert(a && b && a < b);
    } else {
        assert(!strcmp(text, locale_get("install.stock_warning")));
    }
    assert(lv_obj_get_y2(ui.text) < lv_obj_get_y(executor ? ui.confirm : ui.notice));
    assert(!strcmp(lv_label_get_text(ui.confirm_label), locale_get(button)));
    check_caption(ui.confirm);
}

/* Exercise the largest scan and offer without starting a scan, copy or write. */
static void check_install_locales(void)
{
    static const char *const langs[] = {"en", "de", "fr", "nl", "zh-Hans", "en-1337", "en-pirate"};
    static const char *const warnings[] = {
        "update.stock_warning", "update.disabled", "install.disabled", "install.update_fmt",
        "install.stock_warning", "install.installing", "install.failed", "install.not_started",
#ifdef DENEB_IMAGE_INSTALL_RECOVERY
        "install.reinstall_fmt", "install.downgrade_fmt",
#endif
    };
    char english[sizeof(warnings) / sizeof(*warnings)][128];
    for (size_t i = 0; i < sizeof(langs) / sizeof(*langs); i++) {
        assert(!locale_set(langs[i]));
        for (size_t j = 0; j < sizeof(warnings) / sizeof(*warnings); j++) {
            const char *value = locale_get(warnings[j]);
            assert(*value && strcmp(value, warnings[j]));
            if (!i)
                snprintf(english[j], sizeof(english[j]), "%s", value);
            else
                assert(strcmp(value, english[j])); /* No silent fallback. */
        }
        assert(strcmp(locale_get("install.failed"), locale_get("install.not_started")));
        assert(strstr(locale_get("install.stock_archive"), "omega2.bin"));

        screen_mgr_push(&screen_update);
        int kinds = (1 << INSTALL_FILE_DENEB_SIGNED_VALID) | (1 << INSTALL_FILE_DENEB_BAD_SIGNATURE) |
                    (1 << INSTALL_FILE_WRONG_BOARD_OR_LAYOUT) | (1 << INSTALL_FILE_RAW_OPENWRT) |
                    (1 << INSTALL_FILE_LEGACY_DENEB_PACKAGE);
        for (int stock = 0; stock <= 1; stock++) {
            kinds |= stock << INSTALL_FILE_STOCK_ULTIMAKER;
            show_found(UPDATE_LIMIT | (kinds << KIND_SHIFT));
            place_notice();
            lv_refr_now(NULL);
            check_caption(scan_button);
            check_caption(install_button);
            assert(strstr(lv_label_get_text(label), locale_get("update.legacy")));
            assert(lv_obj_get_y2(label) < lv_obj_get_y(notice));
            assert(lv_obj_get_y2(notice) < lv_obj_get_y(scan_button));
        }
        screen_mgr_pop();

        struct install_choice choices[INSTALL_CHOICES] = {
            {.name = "update.deneb"}, {.name = "previous.deneb"}, {.name = "omega2.bin"},
        };
        image_install_offer(choices, INSTALL_CHOICES);
        lv_refr_now(NULL);
        assert(lv_obj_get_y2(ui.text) < lv_obj_get_y(ui.files[0]));
        assert(lv_obj_get_y2(ui.files[INSTALL_CHOICES - 1]) < lv_obj_get_y(executor ? ui.cancel : ui.notice));
        for (int j = 0; j < INSTALL_CHOICES; j++)
            lv_obj_set_hidden(ui.files[j], true);
        strcpy(ui.plan.os, "999999.999999.999998");
        strcpy(ui.plan.controller, "2022.4.4");
        check_confirmation(IMAGE_INSTALL_UPDATE, "install.confirm", ui.plan.os, ui.plan.controller);
#ifdef DENEB_IMAGE_INSTALL_RECOVERY
        check_confirmation(IMAGE_INSTALL_REINSTALL, "install.confirm_reinstall", ui.plan.os, ui.plan.controller);
        strcpy(ui.plan.installed_os, "999999.999999.999999");
        check_confirmation(IMAGE_INSTALL_DOWNGRADE, "install.confirm_downgrade", ui.plan.installed_os, ui.plan.os);
#endif
        check_confirmation(IMAGE_INSTALL_STOCK, "install.confirm_stock", NULL, NULL);
        refuse("install.not_started");
        lv_refr_now(NULL);
        assert(lv_obj_get_y2(ui.text) < lv_obj_get_y(executor ? ui.confirm : ui.notice));
        screen_mgr_pop();

        screen_mgr_push(&screen_image_installing);
        lv_refr_now(NULL);
        assert(lv_obj_get_y(installing_status) >= 0);
        lv_label_set_text(installing_status, locale_get("install.failed"));
        lv_refr_now(NULL);
        assert(lv_obj_get_y(installing_status) >= 0);
        screen_mgr_pop();
    }
    assert(!locale_set("en"));
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    (void)pixels;
    lv_display_flush_ready(display);
}

static lv_obj_t *home_create(void)
{
    return ui_create_screen(10, 0, false);
}

int main(int argc, char **argv)
{
#ifdef DENEB_USB_MEDIA
    if (argc == 3 && !strcmp(argv[1], "--scan-usb-updates"))
        return usb_update_child(argv[2]);
    if (argc == 5 && !strcmp(argv[1], "--copy-usb-install"))
        return usb_install_copy_child(argv[2], argv[3], argv[4]);
#endif
    assert(argc == 2);
    static uint16_t draw_buffer[320 * 40];
    lv_init();
    deneb_fonts_init();
    assert(!locale_init("en"));
    lv_display_t *display = lv_display_create(320, 240);
    assert(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, draw_buffer, NULL, sizeof(draw_buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    screen_mgr_init();
    static const screen_ops_t home = {.name = "home", .create = home_create};
    screen_mgr_push(&home);
    int cwd = open(".", O_RDONLY | O_DIRECTORY);
    assert(cwd >= 0 && !chdir(argv[1]));
    check_install_locales();
    assert(!fchdir(cwd) && !close(cwd));

    char root[] = "./image-install-XXXXXX";
    assert(mkdtemp(root) && !chdir(root));
    assert(!mkdir("usb", 0700));
    write_text("update-key.pub", trusted_key);
    write_text("version", "1.2.0\n");
    memory(65536);

    check_versions();
#ifdef DENEB_USB_MEDIA
    check_web_versions();
#endif
    check_copy_failures();
    check_verdicts();
    check_swap_after_copy();
    check_offer();
    check_installed_version();
#ifdef DENEB_IMAGE_INSTALL
    check_refusals();
    check_update_install();
#ifdef DENEB_IMAGE_INSTALL_RECOVERY
    check_recovery_install();
#endif
    check_stock_install();
    check_swap_before_copy();
    check_copy_refusals();
    screen_mgr_pop();
#else
    check_disabled();
#endif
    assert(access("sysupgrade.log", F_OK) && errno == ENOENT);

    char command[64];
    snprintf(command, sizeof(command), "rm -rf -- '%s'", root);
    assert(!chdir("..") && !system(command));
    free(data);
    locale_deinit();
    lv_deinit();
    return 0;
}
