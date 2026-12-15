/* SPDX-License-Identifier: MPL-2.0 */
#include "motion_firmware.h"
#include "file_write.h"
#include "sha256.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

int deneb_motion_firmware_hash_file(const char *path, char out_hex[65])
{
    struct stat st;
    uint8_t buf[512];
    uint8_t digest[32];
    deneb_sha256_t sha;

    if (!path || !out_hex)
        return -1;

    /* A FIFO must not stall startup before the service can report a fault.
     * Hash exactly one regular file and reject a size change during the read. */
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return -1;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        close(fd);
        return -1;
    }

    deneb_sha256_init(&sha);
    off_t remaining = st.st_size;
    ssize_t n;
    while ((n = read(fd, buf, sizeof(buf))) > 0) {
        if (n > remaining)
            break;
        deneb_sha256_update(&sha, buf, (size_t)n);
        remaining -= n;
    }
    if (close(fd) != 0 || n != 0 || remaining != 0)
        return -1;

    deneb_sha256_final(&sha, digest);
    deneb_sha256_hex(digest, out_hex);
    return 0;
}

static int read_cache_hash(const char *path, char out_hex[65])
{
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0)
        return -1;
    /* Accept one digest, with or without a final newline. A matching
     * prefix of a damaged receipt cannot authorize controller access. */
    struct stat st;
    char record[66];
    int valid = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
                (st.st_size == 64 || st.st_size == 65) &&
                read(fd, record, sizeof(record)) == st.st_size &&
                (st.st_size == 64 || record[64] == '\n');
    if (close(fd) != 0 || !valid)
        return -1;
    memcpy(out_hex, record, 64);
    out_hex[64] = '\0';
    return 0;
}

static int write_cache_hash(const char *path, const char hash[65])
{
    FILE *f = deneb_fopen_write(path, 0644);
    if (!f)
        return -1;
    int ok = fprintf(f, "%s\n", hash) == 65;
    fclose(f);
    return ok ? 0 : -1;
}

deneb_motion_fw_result_t deneb_motion_firmware_check_cache(const char *hex_path,
                                                           const char *cache_path,
                                                           char out_hex[65])
{
    char cached[65];

    if (deneb_motion_firmware_hash_file(hex_path, out_hex) != 0)
        return DENEB_MOTION_FW_ERROR;

    if (read_cache_hash(cache_path, cached) == 0 && strcmp(cached, out_hex) == 0)
        return DENEB_MOTION_FW_CACHE_MATCH;

    return DENEB_MOTION_FW_PROGRAM_REQUIRED;
}

static int run_programmer(const char *programmer_path, const char *hex_path)
{
    pid_t pid = fork();
    if (pid < 0)
        return -1;
    if (pid == 0) {
        execl(programmer_path, programmer_path, hex_path, (char *)NULL);
        _exit(127);
    }

    int status = 0;
    if (waitpid(pid, &status, 0) < 0)
        return -1;
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0)
        return -1;
    return 0;
}

deneb_motion_fw_result_t deneb_motion_firmware_ensure(const char *hex_path,
                                                      const char *cache_path,
                                                      const char *programmer_path,
                                                      int allow_programming)
{
    char hash[65];
    deneb_motion_fw_result_t check =
        deneb_motion_firmware_check_cache(hex_path, cache_path, hash);

    if (check != DENEB_MOTION_FW_PROGRAM_REQUIRED)
        return check;
    if (!allow_programming)
        return DENEB_MOTION_FW_PROGRAM_REQUIRED;
    if (run_programmer(programmer_path, hex_path) != 0)
        return DENEB_MOTION_FW_ERROR;
    if (write_cache_hash(cache_path, hash) != 0)
        return DENEB_MOTION_FW_ERROR;
    return DENEB_MOTION_FW_PROGRAMMED;
}
