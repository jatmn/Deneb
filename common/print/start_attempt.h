/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_COMMON_START_ATTEMPT_H
#define DENEB_COMMON_START_ATTEMPT_H

#include <stdint.h>

/* Private to one queue dispatch. A zero high word means ordinary JOB. */
typedef struct {
    uint64_t high, low;
} deneb_start_attempt_t;

#endif
