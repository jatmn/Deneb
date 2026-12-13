/* SPDX-License-Identifier: MPL-2.0 */
#include "upload_receipt.h"
#include <assert.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(void)
{
    char path[] = "/tmp/deneb-receipt-XXXXXX";
    assert(mkdtemp(path));
    int dir = open(path, O_DIRECTORY | O_RDONLY);
    assert(dir >= 0);
    char key[UPLOAD_KEY_LEN + 1], other[UPLOAD_KEY_LEN + 1];
    upload_receipt_t claim = {.fd = -1}, duplicate = {.fd = -1};
    assert(upload_reserve(dir, key) == 0);
    assert(upload_key_valid(key));
    memcpy(other, key, sizeof(other));
    other[0] = 'A';
    assert(upload_claim(dir, other, &claim) == 400);
    other[0] = 'g';
    assert(upload_claim(dir, other, &claim) == 400);
    assert(upload_claim(dir, "", &claim) == 400);
    assert(upload_claim(dir, key, &claim) == 0);
    assert(upload_claim(dir, key, &duplicate) == 503);
    assert(upload_reserve(dir, other) < 0);
    assert(upload_finish(&claim, UPLOAD_REGISTERED) == 0);
    assert(upload_claim(dir, key, &duplicate) == 201);
    assert(duplicate.fd == -1);
    assert(upload_reserve(dir, other) == 0 && strcmp(key, other));
    assert(upload_claim(dir, other, &claim) == 0);
    close(claim.fd); /* process exited before publishing an outcome */
    assert(upload_claim(dir, other, &duplicate) == 409);
    for (int i = 2; i <= UPLOAD_RECEIPTS; ++i)
        assert(upload_reserve(dir, other) == 0);
    assert(upload_claim(dir, key, &duplicate) == 409);
    assert(upload_claim(dir, other, &claim) == 0);
    assert(upload_finish(&claim, UPLOAD_RETRYABLE) == 0);
    assert(upload_claim(dir, other, &duplicate) == 0);
    assert(upload_finish(&duplicate, UPLOAD_UNCONFIRMED) == 0);
    assert(upload_claim(dir, other, &claim) == 409);
    assert(unlinkat(dir, ".deneb-web-receipts", 0) == 0);
    assert(symlinkat("missing", dir, ".deneb-web-receipts") == 0);
    assert(upload_reserve(dir, key) < 0);
    assert(unlinkat(dir, ".deneb-web-receipts", 0) == 0);
    close(dir);
    assert(rmdir(path) == 0);
    return 0;
}
