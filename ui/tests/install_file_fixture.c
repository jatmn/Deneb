/* SPDX-License-Identifier: MPL-2.0
 * Host fixture only. Classify one file with the shared C classifier and
 * check Ed25519 through the host openssl command, so the C result can be
 * compared with tools/check-image-update.sh on the same fixtures.
 * Usage: install_file_fixture FILE PUBLIC_KEY.pem SCRATCH_DIRECTORY
 */
#include "install_file.h"

#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
    snprintf(message, sizeof(message), "%s/message", scratch);
    snprintf(sigfile, sizeof(sigfile), "%s/signature", scratch);
    int sig = open(sigfile, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (sig < 0 || write(sig, signature, 64) != 64 || close(sig) || !copy_range(fd, length, message))
        return false;
    char *const args[] = {"openssl", "pkeyutl", "-verify", "-pubin", "-inkey", (char *)public_key,
                          "-rawin", "-in", message, "-sigfile", sigfile, NULL};
    posix_spawn_file_actions_t actions;
    pid_t pid;
    int status = -1;
    if (posix_spawn_file_actions_init(&actions) ||
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0) ||
        posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) ||
        posix_spawnp(&pid, "openssl", &actions, NULL, args, environ) || waitpid(pid, &status, 0) != pid)
        status = -1;
    posix_spawn_file_actions_destroy(&actions);
    return WIFEXITED(status) && !WEXITSTATUS(status);
}

int main(int argc, char **argv)
{
    if (argc != 4)
        return 2;
    public_key = argv[2];
    scratch = argv[3];
    int fd = open(argv[1], O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return 2;
    const struct install_file_verifier verifier = {openssl_verify, NULL};
    puts(install_file_kind_name(install_file_classify(fd, &verifier)));
    return close(fd) ? 2 : 0;
}
