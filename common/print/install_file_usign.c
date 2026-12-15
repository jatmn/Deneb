/* SPDX-License-Identifier: MPL-2.0
 * The printer's Ed25519 verifier for install_file_classify. It hands the
 * signed bytes to OpenWrt's usign, which the image already carries, with
 * the trusted key the image build installs. The signature format does not
 * change: a raw 64-byte Ed25519 signature over bytes [0, length), which
 * usign checks as pure Ed25519, like the host checkers' openssl.
 */
#include "install_file.h"
#include "install_file_internal.h"

#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/wait.h>

/* The group order L, little-endian. RFC 8032 requires S < L. openssl
 * checks it and usign does not, so check it here: both then refuse a
 * signature with S increased by L. */
static const uint8_t group_order[32] = {
    0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10,
};

static bool scalar_canonical(const uint8_t s[32])
{
    for (int i = 31; i >= 0; --i)
        if (s[i] != group_order[i])
            return s[i] < group_order[i];
    return false;
}

static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static size_t base64_encode(const uint8_t *in, size_t length, char *out)
{
    size_t n = 0;
    for (size_t i = 0; i < length; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < length)
            v |= (uint32_t)in[i + 1] << 8;
        if (i + 2 < length)
            v |= in[i + 2];
        out[n++] = alphabet[v >> 18];
        out[n++] = alphabet[v >> 12 & 63];
        out[n++] = i + 1 < length ? alphabet[v >> 6 & 63] : '=';
        out[n++] = i + 2 < length ? alphabet[v & 63] : '=';
    }
    return n;
}

/* The trusted key: one comment line, then exactly 56 base64 characters
 * for "Ed", an 8-byte fingerprint and the 32-byte key. */
static bool read_key(const char *path, uint8_t fingerprint[8])
{
    static const char comment[] = "untrusted comment: ";
    char text[256];
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return false;
    ssize_t n = read(fd, text, sizeof(text) - 1);
    close(fd);
    if (n <= 0)
        return false;
    text[n] = '\0';
    char *line = strchr(text, '\n');
    if (strncmp(text, comment, sizeof(comment) - 1) || !line || strlen(text) != (size_t)n)
        return false;
    ++line;
    size_t length = strlen(line);
    if (length == 57 && line[56] == '\n')
        length = 56;
    if (length != 56)
        return false;
    uint8_t key[42];
    for (size_t i = 0; i < 56; i += 4) {
        uint32_t v = 0;
        for (size_t j = 0; j < 4; ++j) {
            const char *c = line[i + j] ? strchr(alphabet, line[i + j]) : NULL;
            if (!c)
                return false;
            v = v << 6 | (uint32_t)(c - alphabet);
        }
        key[i / 4 * 3] = (uint8_t)(v >> 16);
        key[i / 4 * 3 + 1] = (uint8_t)(v >> 8);
        key[i / 4 * 3 + 2] = (uint8_t)v;
    }
    if (memcmp(key, "Ed", 2))
        return false;
    memcpy(fingerprint, key + 2, 8);
    return true;
}

/* Keep both pipe ends above the descriptors the child sets up. */
static int above_three(int fd)
{
    if (fd < 0 || fd > 3)
        return fd;
    int moved = fcntl(fd, F_DUPFD_CLOEXEC, 4);
    close(fd);
    return moved;
}

static bool send_all(int socket, const unsigned char *data, size_t length)
{
    while (length) {
        ssize_t n = send(socket, data, length, MSG_NOSIGNAL);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return false;
        data += n;
        length -= (size_t)n;
    }
    return true;
}

static bool run_usign(struct install_file_usign *usign, int fd, uint64_t length, const char *signature_text,
                      size_t signature_length)
{
    int message[2] = {-1, -1}, sig[2] = {-1, -1};
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, message) || pipe(sig) ||
        fcntl(sig[0], F_SETFD, FD_CLOEXEC) || fcntl(sig[1], F_SETFD, FD_CLOEXEC)) {
        for (int i = 0; i < 2; ++i) {
            if (message[i] >= 0)
                close(message[i]);
            if (sig[i] >= 0)
                close(sig[i]);
        }
        usign->error = true;
        return false;
    }
    message[1] = above_three(message[1]);
    sig[0] = above_three(sig[0]);
    bool written = message[1] >= 0 && sig[0] >= 0 &&
                   write(sig[1], signature_text, signature_length) == (ssize_t)signature_length;
    close(sig[1]);
    /* usign reads the signature from descriptor 3 and the signed bytes
     * from standard input, and says nothing. The empty environment keeps
     * the caller's settings out of it. */
    char *const args[] = {"usign", "-V", "-q", "-p", (char *)usign->key, "-x", "/proc/self/fd/3",
                          "-m", "-", NULL};
    char *const env[] = {NULL};
    posix_spawn_file_actions_t actions;
    pid_t pid = -1;
    if (written && !posix_spawn_file_actions_init(&actions)) {
        if (posix_spawn_file_actions_adddup2(&actions, message[1], STDIN_FILENO) ||
            posix_spawn_file_actions_adddup2(&actions, sig[0], 3) ||
            posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0) ||
            posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0) ||
            posix_spawn(&pid, usign->program, &actions, NULL, args, env))
            pid = -1;
        posix_spawn_file_actions_destroy(&actions);
    }
    if (message[1] >= 0)
        close(message[1]);
    if (sig[0] >= 0)
        close(sig[0]);
    if (pid < 0) {
        close(message[0]);
        usign->error = true;
        return false;
    }
    /* A read error is not a verdict on the file. usign stopping early is
     * its refusal, which its exit status reports. */
    unsigned char buffer[16384];
    bool sent = true;
    for (uint64_t offset = 0; sent && offset < length;) {
        size_t n = length - offset < sizeof(buffer) ? (size_t)(length - offset) : sizeof(buffer);
        if (!install_read_at(fd, buffer, n, offset)) {
            usign->error = true;
            break;
        }
        sent = send_all(message[0], buffer, n);
        offset += n;
    }
    close(message[0]);
    int status = 0;
    pid_t waited;
    while ((waited = waitpid(pid, &status, 0)) < 0 && errno == EINTR)
        ;
    if (waited != pid || !WIFEXITED(status) || WEXITSTATUS(status) > 1)
        usign->error = true;
    return sent && !usign->error && !WEXITSTATUS(status);
}

bool install_file_usign_verify(void *context, int fd, uint64_t length, const uint8_t signature[64])
{
    struct install_file_usign *usign = context;
    uint8_t record[74] = {'E', 'd'};
    if (!scalar_canonical(signature + 32))
        return false;
    if (!read_key(usign->key, record + 2)) {
        usign->error = true;
        return false;
    }
    memcpy(record + 10, signature, 64);
    char text[160] = "untrusted comment: deneb\n";
    size_t used = strlen(text);
    used += base64_encode(record, sizeof(record), text + used);
    text[used++] = '\n';
    return run_usign(usign, fd, length, text, used);
}
