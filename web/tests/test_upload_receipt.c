/* SPDX-License-Identifier: MPL-2.0 */
#include "upload_receipt.h"
#include "../../common/tests/fixture_host.h"

int main(void)
{
    char *path = fixture_dir("/tmp/deneb-receipt");
    int dir = checked_fd(open(path, O_DIRECTORY | O_RDONLY));
    char key[UPLOAD_KEY_LEN + 1], other[UPLOAD_KEY_LEN + 1];
    upload_receipt_t claim = {.fd = -1}, duplicate = {.fd = -1};
    EXPECT_RESULT(upload_reserve(dir, key), 0, upload_key_valid(key));
    memcpy(other, key, sizeof(other));
    EXPECT_AFTER(other[0] = 'A', upload_claim(dir, other, &claim) == 400);
    EXPECT_AFTER(other[0] = 'g', upload_claim(dir, other, &claim) == 400);
    assert(upload_claim(dir, "", &claim) == 400);
    EXPECT_RESULT(upload_claim(dir, key, &claim), 0, upload_claim(dir, key, &duplicate) == 503);
    assert(upload_reserve(dir, other) < 0);
    EXPECT_RESULT(upload_finish(&claim, UPLOAD_REGISTERED), 0, upload_claim(dir, key, &duplicate) == 201);
    assert(duplicate.fd == -1);
    EXPECT_FLAG(upload_reserve(dir, other) == 0 && strcmp(key, other), true, upload_claim(dir, other, &claim) == 0);
    close(claim.fd); /* process exited before publishing an outcome */
    assert(upload_claim(dir, other, &duplicate) == 409);
    for (int i = 2; i <= UPLOAD_RECEIPTS; ++i)
        assert(upload_reserve(dir, other) == 0);
    assert(upload_claim(dir, key, &duplicate) == 409);
    assert(upload_claim(dir, other, &claim) == 0);
    EXPECT_RESULT(upload_finish(&claim, UPLOAD_RETRYABLE), 0, upload_claim(dir, other, &duplicate) == 0);
    EXPECT_RESULT(upload_finish(&duplicate, UPLOAD_UNCONFIRMED), 0, upload_claim(dir, other, &claim) == 409);
    assert(unlinkat(dir, ".deneb-web-receipts", 0) == 0);
    EXPECT_RESULT(symlinkat("missing", dir, ".deneb-web-receipts"), 0, upload_reserve(dir, key) < 0);
    assert(unlinkat(dir, ".deneb-web-receipts", 0) == 0);
    close(dir);
    return CHECKED_VALUE(rmdir(path) == 0, 0);
}
