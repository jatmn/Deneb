/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_UPLOAD_RECEIPT_H
#define DENEB_UPLOAD_RECEIPT_H
#include <stdbool.h>
#include <stddef.h>

enum { UPLOAD_KEY_LEN = 32, UPLOAD_RECEIPTS = 64 };
/* Disk values. Only a definite refusal may reopen the reservation. */
typedef enum {
    UPLOAD_RETRYABLE = 0,
    UPLOAD_UNCONFIRMED = 1,
    UPLOAD_ALREADY_QUEUED = 200,
    UPLOAD_REGISTERED = 201
} upload_result_t;

typedef struct {
    int fd;
    unsigned slot;
} upload_receipt_t;

bool upload_key_valid(const char *key);
/* A key is issued by this printer. Unknown and evicted keys cannot start jobs. */
int upload_reserve(int volume, char key[UPLOAD_KEY_LEN + 1]);
/* Zero grants this worker the only claim. Other results are HTTP statuses. */
int upload_claim(int volume, const char *key, upload_receipt_t *claim);
int upload_finish(upload_receipt_t *claim, upload_result_t result);
#endif
