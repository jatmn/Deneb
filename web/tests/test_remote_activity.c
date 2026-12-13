/* SPDX-License-Identifier: MPL-2.0 */
#define DENEB_ADMIN_ROOT "."
#include "remote_activity.h"
#include <assert.h>
#include <stdlib.h>

int main(void)
{
    char root[] = "/tmp/deneb-activity-XXXXXX";
    assert(mkdtemp(root) && !chdir(root) && !mkdir("tmp", 0700));
    deneb_remote_attempt("/api/v1/deneb/admin", "GET", false);
    deneb_remote_attempt("/api/v1/deneb/auth", "POST", false);
    deneb_remote_attempt("/cluster-api/v1/materials/", "POST", false);
    assert(access(DENEB_ACTIVITY_PATH, F_OK) && !deneb_remote_recent());

    for (int i = 0; i < DENEB_EVENT_LIMIT + 1; i++)
        deneb_remote_attempt("/api/v1/print_job", "POST", false);
    struct stat st;
    assert(!stat(DENEB_ACTIVITY_PATH, &st) && st.st_size == DENEB_EVENT_SIZE);
    assert(deneb_remote_recent());
    assert(!chmod(DENEB_ACTIVITY_PATH, 0644) && !deneb_remote_recent());
    assert(!chmod(DENEB_ACTIVITY_PATH, 0600));
    assert(!truncate(DENEB_ACTIVITY_PATH, 7) && !deneb_remote_recent());
    deneb_remote_attempt("/cluster-api/v1/print_jobs/", "DELETE", true);
    assert(deneb_remote_recent());

    char line[DENEB_EVENT_SIZE + 1] = {0};
    int fd = open(DENEB_ACTIVITY_PATH, O_RDWR);
    assert(fd >= 0 && read(fd, line, DENEB_EVENT_SIZE) == DENEB_EVENT_SIZE);
    assert(strstr(line, " denied cluster delete "));
    assert(pwrite(fd, "999999999999999999 ", 19, 0) == 19 && !close(fd));
    assert(!deneb_remote_recent());
    assert(!rename(DENEB_ACTIVITY_PATH, "old") && !symlink("../old", DENEB_ACTIVITY_PATH));
    deneb_remote_attempt("/api/v1/print_job", "PUT", false);
    assert(!stat("old", &st) && st.st_size == DENEB_EVENT_SIZE);
    char after[DENEB_EVENT_SIZE];
    fd = open("old", O_RDONLY | O_NOFOLLOW);
    assert(fd >= 0 && read(fd, after, sizeof(after)) == sizeof(after) && !close(fd));
    assert(!memcmp(after, "999999999999999999 ", 19));
    assert(!memcmp(after + 19, line + 19, sizeof(after) - 19));
    assert(!unlink(DENEB_ACTIVITY_PATH) && !unlink("old") && !rmdir("tmp"));
    assert(!chdir("/") && !rmdir(root));
    return 0;
}
