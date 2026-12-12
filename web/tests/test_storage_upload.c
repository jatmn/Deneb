/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#define main deneb_api_main
#include "../src/main.c"
#undef main
#include "background_action.h"
#include <assert.h>

static deneb_sd_state_t storage = DENEB_SD_MISSING;

int deneb_sd_acquire(deneb_sd_lease_t *lease)
{
    if (storage != DENEB_SD_READY)
        return -1;
    lease->lock = deneb_background_action_share("lock");
    return lease->lock < 0 ? -1 : 0;
}

void deneb_sd_release(deneb_sd_lease_t *lease)
{
    assert(!close(lease->lock));
}

deneb_sd_state_t deneb_sd_inspect(deneb_sd_info_t *out, bool deep)
{
    assert(!out && !deep);
    return storage;
}

bool backend_zmq_poll(void) { return false; }
void __wrap_api_http_route(const http_request_t *req, http_response_t *resp)
{
    (void)req;
    (void)resp;
    assert(0);
}

void api_print_job_commit_upload(const api_print_upload_t *upload, http_response_t *resp)
{
    (void)upload;
    (void)resp;
    assert(0);
}

void api_print_job_release_upload(const api_print_upload_t *upload)
{
    (void)upload;
    assert(deneb_background_action_running("lock"));
}

static void expect_unavailable(int fd)
{
    char buf[1024] = {0};
    assert(read(fd, buf, sizeof(buf) - 1) > 0 && strstr(buf, "503 Service Unavailable"));
    assert(!close(fd));
    assert(!deneb_background_action_running("lock"));
}

static void start(int pair[2])
{
    const char request[] = "POST /api/v1/print_job HTTP/1.1\r\n"
        "Content-Type: multipart/form-data; boundary=fixture\r\n"
        "Content-Length: 32\r\n\r\npartial";
    assert(!socketpair(AF_UNIX, SOCK_STREAM, 0, pair));
    assert(wait_for_http(pair[0]));
    assert(write(pair[1], request, 7) == 7);
    handle_client(pair[0]);
    assert(find_http(pair[0]) && !find_upload(pair[0]));
    assert(write(pair[1], request + 7, sizeof(request) - 8) == sizeof(request) - 8);
    handle_client(pair[0]);
    assert(!find_http(pair[0]));
}

int main(void)
{
    char tmp[] = "./upload-XXXXXX";
    int pair[2];
    assert(mkdtemp(tmp) && !chdir(tmp));
    start(pair);
    assert(!find_upload(pair[0]));
    expect_unavailable(pair[1]);

    storage = DENEB_SD_READY;
    start(pair);
    assert(find_upload(pair[0]) && deneb_background_action_running("lock"));
    close_client(pair[0]);
    assert(!close(pair[1]) && !deneb_background_action_running("lock"));

    start(pair);
    preparation.upload = find_upload(pair[0]);
    assert(preparation.upload && deneb_background_action_running("lock"));
    preparation.prepared = 1;
    storage = DENEB_SD_CHANGED;
    assert(!collect_print_upload(false));
    expect_unavailable(pair[1]);
    assert(!unlink("lock") && !chdir("..") && !rmdir(tmp));
    return 0;
}
