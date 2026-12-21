/* SPDX-License-Identifier: MPL-2.0 */
#include "background_action.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int open_action_file(const char *path, int access_mode)
{
    int fd = open(path, O_CREAT | O_NOFOLLOW | O_NONBLOCK | access_mode, 0600);
    if (fd < 0)
        return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_uid != geteuid() || st.st_nlink != 1) {
        close(fd);
        return -1;
    }
    return fd;
}

/* Lock files normally contain no data. A restart owner marks its tmpfs
 * lock before handing off to init. Check after flock, including for a
 * descriptor opened before the owner marked and released the lock. */
static int try_lock(int fd, int mode)
{
    struct stat st;
    if (flock(fd, mode | LOCK_NB) || fstat(fd, &st))
        return -1;
    if (st.st_size) {
        errno = EBUSY;
        return -1;
    }
    return 0;
}

int deneb_background_action_seal(int lock)
{
    if (lock < 0 || try_lock(lock, LOCK_EX))
        return -1;
    return ftruncate(lock, 1);
}

static int acquire(const char *lock_path, int mode)
{
    int fd = open_action_file(lock_path, O_RDWR | O_CLOEXEC);
    if (fd < 0)
        return -1;
    if (try_lock(fd, mode)) {
        close(fd);
        return -1;
    }
    return fd;
}

int deneb_background_action_share(const char *lock_path)
{
    return acquire(lock_path, LOCK_SH);
}

int deneb_background_action_exclusive(const char *lock_path)
{
    return acquire(lock_path, LOCK_EX);
}

int deneb_background_action_running(const char *lock_path)
{
    int fd = deneb_background_action_exclusive(lock_path);
    if (fd < 0)
        return 1; /* Unknown ownership fails closed. */
    close(fd);
    return 0;
}

int deneb_background_action_start(const char *lock_path, const char *command,
                                   const char *log_path, pid_t *pid)
{
    if (!lock_path || !command || !log_path || !pid)
        return -1;
    int fd = open_action_file(lock_path, O_RDWR);
    if (fd < 0)
        return -1;
    if (try_lock(fd, LOCK_EX)) {
        close(fd);
        return -1;
    }
    int log_fd = open_action_file(log_path, O_WRONLY);
    if (log_fd < 0 || ftruncate(log_fd, 0) != 0) {
        if (log_fd >= 0)
            close(log_fd);
        close(fd);
        return -1;
    }
    pid_t child = fork();
    if (child == 0) {
        if (dup2(log_fd, STDOUT_FILENO) < 0 || dup2(log_fd, STDERR_FILENO) < 0)
            _exit(126);
        close(log_fd);
        /* fd intentionally remains inherited to own the operation lock. */
        execl("/bin/sh", "sh", "-c", command, (char *)0);
        _exit(127);
    }
    close(log_fd);
    close(fd);
    if (child < 0)
        return -1;
    *pid = child;
    return 0;
}

int deneb_background_action_poll(pid_t *pid)
{
    int status;
    if (!pid || *pid <= 0)
        return -1;
    pid_t rc = waitpid(*pid, &status, WNOHANG);
    if (rc == 0 || (rc < 0 && errno == EINTR))
        return 0;
    *pid = 0;
    return rc > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 1 : -1;
}
