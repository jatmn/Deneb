/* SPDX-License-Identifier: MPL-2.0
 * Host driver for the install file rules in common/print. The shell
 * checkers in tools/ build it with the host cc and take their verdicts from
 * it. Ed25519 goes through the host openssl command. Offline only.
 *   classify FILE PUBLIC_KEY.der SCRATCH  kind, reason, payload, squashfs, os
 *                                         and controller lines
 *   classify-usign FILE USIGN KEY.pub     the same, with the printer's usign
 *                                         verifier and its key file
 *   layout FILE                           the SquashFS offset
 *   decision INSTALLED OFFERED            upgrade or keep, for two versions
 *   metadata OS CONTROLLER                the signed metadata record
 *   version-file FILE                     an image version file as the
 *                                         touchscreen reads it
 *   controller-digest                     the pinned controller SHA-256
 * Exit 0 on a pass, 1 on a refusal with the reason on stdout, 2 on misuse.
 */
#include "install_file.h"

#include <fcntl.h>
#include <inttypes.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;
static const char *public_key, *scratch;

static bool copy_range(int from, uint64_t length, const char *path)
{
    int to = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (to < 0)
        return false;
    char buffer[65536];
    bool ok = true;
    for (uint64_t offset = 0; ok && offset < length;) {
        size_t n = length - offset < sizeof(buffer) ? (size_t)(length - offset) : sizeof(buffer);
        ok = pread(from, buffer, n, (off_t)offset) == (ssize_t)n && write(to, buffer, n) == (ssize_t)n;
        offset += n;
    }
    return !close(to) && ok;
}

static bool openssl_verify(void *context, int fd, uint64_t length, const uint8_t signature[64])
{
    (void)context;
    char message[4096], sigfile[4096];
    if (snprintf(message, sizeof(message), "%s/install-file-message", scratch) >= (int)sizeof(message) ||
        snprintf(sigfile, sizeof(sigfile), "%s/install-file-signature", scratch) >= (int)sizeof(sigfile))
        return false;
    int sig = open(sigfile, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (sig < 0)
        return false;
    bool written = write(sig, signature, 64) == 64;
    if (close(sig) || !written || !copy_range(fd, length, message))
        return false;
    char *const args[] = {"openssl", "pkeyutl", "-verify", "-keyform", "DER", "-pubin", "-inkey",
                          (char *)public_key, "-rawin", "-in", message, "-sigfile", sigfile, NULL};
    posix_spawn_file_actions_t actions;
    pid_t pid;
    int status = -1;
    if (posix_spawn_file_actions_init(&actions))
        return false;
    if (posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0) ||
        posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) ||
        posix_spawnp(&pid, "openssl", &actions, NULL, args, environ) || waitpid(pid, &status, 0) != pid)
        status = -1;
    posix_spawn_file_actions_destroy(&actions);
    unlink(message);
    unlink(sigfile);
    return WIFEXITED(status) && !WEXITSTATUS(status);
}

static int open_regular(const char *path, uint64_t *size)
{
    struct stat st;
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd >= 0 && (fstat(fd, &st) || !S_ISREG(st.st_mode))) {
        close(fd);
        fd = -1;
    }
    if (fd >= 0 && size)
        *size = (uint64_t)st.st_size;
    return fd;
}

static int refused(const char *reason)
{
    puts(reason);
    return 1;
}

static int classify(const char *path, const struct install_file_verifier *verifier, const bool *error)
{
    int fd = open_regular(path, NULL);
    if (fd < 0)
        return 2;
    struct install_file_report report;
    enum install_file_kind kind = install_file_classify(fd, verifier, &report);
    close(fd);
    if (error && *error) {
        puts("kind=read-error\nreason=signature check could not run");
        return 2;
    }
    printf("kind=%s\n", install_file_kind_name(kind));
    if (kind != INSTALL_FILE_DENEB_SIGNED_VALID) {
        printf("reason=%s\n", report.reason ? report.reason : "unknown file");
        return 1;
    }
    printf("payload=%" PRIu64 "\nsquashfs=%" PRIu64 "\nos=%s\ncontroller=%s\n", report.payload_size,
           64 + report.kernel_size, report.os, report.controller);
    return 0;
}

static int layout(const char *path)
{
    uint64_t size, kernel = 0;
    int fd = open_regular(path, &size);
    if (fd < 0)
        return 2;
    const char *reason = install_file_check_layout(fd, size, &kernel);
    close(fd);
    if (reason)
        return refused(reason);
    printf("%" PRIu64 "\n", 64 + kernel);
    return 0;
}

/* The touchscreen's version rule: upgrade only to a newer version. */
static int decision(const char *installed, const char *offered)
{
    int order = install_file_version_compare(installed, offered);
    if (order == INSTALL_FILE_VERSION_INVALID)
        return refused("expected three bounded decimal version components");
    puts(order > 0 ? "upgrade" : "keep");
    return 0;
}

static int metadata(const char *os, const char *controller)
{
    char record[512];
    const char *reason = install_file_metadata(os, controller, record, sizeof(record));
    if (reason)
        return refused(reason);
    fputs(record, stdout);
    return 0;
}

int main(int argc, char **argv)
{
    int result = 2;
    if (argc == 5 && !strcmp(argv[1], "classify")) {
        public_key = argv[3];
        scratch = argv[4];
        const struct install_file_verifier verifier = {openssl_verify, NULL};
        result = classify(argv[2], &verifier, NULL);
    } else if (argc == 5 && !strcmp(argv[1], "classify-usign")) {
        struct install_file_usign usign = {argv[3], argv[4], false};
        const struct install_file_verifier verifier = {install_file_usign_verify, &usign};
        result = classify(argv[2], &verifier, &usign.error);
    } else if (argc == 3 && !strcmp(argv[1], "layout")) {
        result = layout(argv[2]);
    } else if (argc == 4 && !strcmp(argv[1], "decision")) {
        result = decision(argv[2], argv[3]);
    } else if (argc == 4 && !strcmp(argv[1], "metadata")) {
        result = metadata(argv[2], argv[3]);
    } else if (argc == 3 && !strcmp(argv[1], "version-file")) {
        /* The touchscreen's reading of an image version file: whether it
         * is a release, and the version, or exit 1. */
        char version[INSTALL_FILE_VERSION_SIZE];
        if (install_file_read_version(argv[2], version)) {
            printf("%s %s\n", install_file_version_release(version) ? "release" : "test", version);
            result = 0;
        } else {
            result = 1;
        }
    } else if (argc == 2 && !strcmp(argv[1], "controller-digest")) {
        puts(install_file_controller_sha256);
        result = 0;
    } else {
        fputs("usage: install-file-check classify FILE PUBLIC_KEY.der SCRATCH |\n"
              "       classify-usign FILE USIGN KEY.pub | layout FILE |\n"
              "       decision INSTALLED OFFERED | metadata OS CONTROLLER | version-file FILE |\n"
              "       controller-digest\n", stderr);
    }
    return fflush(stdout) || ferror(stdout) ? 2 : result;
}
