/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_MANUAL_REQUEST_H
#define DENEB_MANUAL_REQUEST_H

#include <stdint.h>
#include <time.h>

/* Only the local touchscreen and print service share this clock. Keep the
 * high bit reserved so a lost reply cannot identify a generic manual job. */
#define DENEB_MANUAL_REQUEST_BIT (UINT64_C(1) << 63)
static inline uint64_t deneb_manual_request_now(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
        return 0;
    uint64_t ns = (uint64_t)now.tv_sec * UINT64_C(1000000000) + now.tv_nsec;
    return ns < DENEB_MANUAL_REQUEST_BIT ? ns | DENEB_MANUAL_REQUEST_BIT : 0;
}
#endif
