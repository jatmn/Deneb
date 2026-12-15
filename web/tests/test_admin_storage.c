/* SPDX-License-Identifier: MPL-2.0 */
/* The HTTPS fixture measures its working directory. Exercise the image
 * worker here with a simulated card and the real upload reserve. */
#include "../src/api_admin.c"
#include <assert.h>
#include <stdlib.h>
#include <sys/statvfs.h>

static int lease_result, acquisitions, readings;
static int volume = -1;
static unsigned free_blocks;
static bool stat_error;

int api_auth_is_setup_complete(void) { return 1; }

int deneb_sd_acquire_ready(deneb_sd_lease_t *lease)
{
    ++acquisitions;
    if (lease_result) return lease_result;
    assert(volume < 0);
    volume = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(volume >= 0);
    lease->volume = volume;
    return 0;
}

void deneb_sd_release(deneb_sd_lease_t *lease)
{
    assert(lease->volume == volume);
    if (volume >= 0) assert(!close(volume));
    volume = lease->volume = -1;
}

int __wrap_fstatvfs(int fd, struct statvfs *fs)
{
    assert(volume >= 0 && fd == volume);
    ++readings;
    if (stat_error) return -1;
    *fs = (struct statvfs){ .f_frsize = 4096, .f_bavail = free_blocks };
    return 0;
}

static void check_storage(unsigned blocks, const char *expected)
{
    http_request_t req = { .method = "GET", .image_https = 1 };
    http_response_t resp;
    api_http_response_init(&resp);
    free_blocks = blocks;
    acquisitions = readings = 0;
    api_admin_storage_get(&req, &resp);
    assert(resp.admin_action == ADMIN_STORAGE && !acquisitions);
    read_storage(&resp);
    assert(acquisitions == 1 && readings == !lease_result);
    assert(volume < 0);
    assert(resp.body);
    if (expected)
        assert(resp.status_code == 200 && !strcmp(resp.body, expected));
    else
        assert(resp.status_code == 503 && !strstr(resp.body, "free_bytes"));
    free(resp.body);
}

int main(void)
{
    /* 256 blocks are reserved for metadata. */
    check_storage(255, "{\"free_bytes\":0}");
    check_storage(256, "{\"free_bytes\":0}");
    check_storage(258, "{\"free_bytes\":8192}");
    stat_error = true;
    check_storage(258, NULL);
    stat_error = false;
    lease_result = DENEB_SD_LEASE_ABSENT;
    check_storage(258, NULL);
    lease_result = DENEB_SD_LEASE_UNAVAILABLE;
    check_storage(258, NULL);
    lease_result = DENEB_SD_LEASE_READ_ONLY;
    check_storage(258, NULL);
    return 0;
}
