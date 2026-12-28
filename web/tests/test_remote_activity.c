/* SPDX-License-Identifier: MPL-2.0 */
#define DENEB_ADMIN_ROOT "."
#include "../../common/tests/fixture_host.h"
#include "remote_activity.h"

static void check_history(void)
{
    deneb_remote_event_t rows[DENEB_ACTIVITY_ROWS];
    deneb_remote_attempt("/api/v1/print_job", "POST", true);
    deneb_remote_attempt("/api/v1/printer", "PUT", false);
    deneb_remote_attempt("/api/v1/deneb/admin", "POST", true);
    deneb_remote_attempt("/api/v1/print_job", "PUT", false);
    deneb_remote_attempt("/cluster-api/v1/print_jobs/private-name", "DELETE", false);
    EXPECT_AFTER(deneb_remote_attempt("/api/v1/printer", "POST", true), deneb_remote_history(rows) == 5);
    assert(rows[0].group == LAN_PRINTER && rows[0].denied && !strcmp(rows[0].method, "POST"));
    assert(rows[1].group == LAN_CLUSTER && !rows[1].denied && !strcmp(rows[1].method, "DELETE"));
    assert(rows[2].group == LAN_JOB && !rows[2].denied && !strcmp(rows[2].method, "PUT"));
    assert(rows[3].group == LAN_SETTINGS && rows[3].denied);
    assert(rows[4].group == LAN_PRINTER && !rows[4].denied);

    int fd = open(DENEB_ACTIVITY_PATH, O_WRONLY);
    assert(fd >= 0 && !ftruncate(fd, DENEB_EVENT_SIZE));
    const struct { const char *text; unsigned count; } cases[] = {
        {"0 routedsettings post", 0}, {"0 routed job untrusted", 0},
        {"0 routed job put extra", 0}, {"999999999999999999 routed job put", 0},
        {"0 routed job put", 1}
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char line[DENEB_EVENT_SIZE + 1];
        assert(snprintf(line, sizeof(line), "%-63s\n", cases[i].text) == DENEB_EVENT_SIZE);
        assert(pwrite(fd, line, DENEB_EVENT_SIZE, 0) == DENEB_EVENT_SIZE);
        assert(deneb_remote_history(rows) == cases[i].count);
    }
    struct timespec now;
    assert(!clock_gettime(CLOCK_MONOTONIC, &now));
    assert(deneb_remote_history(rows) == 1 && rows[0].age >= now.tv_sec);
    assert(!close(fd));
    assert(!rename(DENEB_ACTIVITY_PATH, "old") && !symlink("../old", DENEB_ACTIVITY_PATH));
    assert(!deneb_remote_history(rows));
    assert(!unlink(DENEB_ACTIVITY_PATH) && !unlink("old"));
}

int main(void)
{
    deneb_remote_event_t rows[DENEB_ACTIVITY_ROWS];
    char root[] = "/tmp/deneb-activity-XXXXXX";
    assert(mkdtemp(root) && !chdir(root) && !mkdir("tmp", 0700));
    deneb_remote_attempt("/api/v1/deneb/admin", "GET", false);
    deneb_remote_attempt("/api/v1/deneb/auth", "POST", false);
    deneb_remote_attempt("/cluster-api/v1/materials/", "POST", false);
    assert(access(DENEB_ACTIVITY_PATH, F_OK) && !deneb_remote_recent());
    assert(!deneb_remote_history(rows));
    check_history();

    for (int i = 0; i < DENEB_EVENT_LIMIT + 1; i++)
        deneb_remote_attempt("/api/v1/print_job", "POST", false);
    struct stat st;
    assert(!stat(DENEB_ACTIVITY_PATH, &st) && st.st_size == DENEB_EVENT_SIZE);
    assert(deneb_remote_recent());
    assert(deneb_remote_history(rows) == 1 && rows[0].group == LAN_JOB);
    assert(!chmod(DENEB_ACTIVITY_PATH, 0644) && !deneb_remote_recent());
    assert(!deneb_remote_history(rows));
    assert(!chmod(DENEB_ACTIVITY_PATH, 0600));
    assert(!truncate(DENEB_ACTIVITY_PATH, 7) && !deneb_remote_recent());
    assert(!deneb_remote_history(rows));
    EXPECT_AFTER(deneb_remote_attempt("/cluster-api/v1/print_jobs/", "DELETE", true), deneb_remote_recent());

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
