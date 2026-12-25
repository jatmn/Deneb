/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_MANUAL_OPERATION_H
#define DENEB_MANUAL_OPERATION_H
#include <stdint.h>

#define DENEB_MANUAL_TIMEOUT_MS 600000U

/* Decimal wire tokens avoid precision loss in JSON number consumers. */
static inline uint64_t deneb_manual_id_parse(const char *text)
{
    uint64_t value = 0;
    if (!text || !*text)
        return 0;
    for (; *text; ++text) {
        if (*text < '0' || *text > '9')
            return 0;
        unsigned digit = (unsigned)(*text - '0');
        if (value > (UINT64_MAX - digit) / 10)
            return 0;
        value = value * 10 + digit;
    }
    return value;
}

/* Token identifies the accepted operation; its terminal state is retained until
 * another operation is accepted. COMPLETE requires the final M400 ACK, and after a move
 * of the head or the plate also a position report that shows it. */
typedef enum {
    DENEB_MANUAL_NONE = 0,
    DENEB_MANUAL_RUNNING,
    DENEB_MANUAL_COMPLETE,
    DENEB_MANUAL_CANCELLED,
    DENEB_MANUAL_CANCELLING,
    DENEB_MANUAL_ERROR
} deneb_manual_state_t;

/* What a running material operation is doing. NONE is anything short, such as
 * the lines between the two, or the end of a load. */
typedef enum {
    DENEB_MATERIAL_PHASE_NONE = 0,
    DENEB_MATERIAL_PHASE_PARK, /* the head homes and moves to the front */
    DENEB_MATERIAL_PHASE_FEED  /* a load or unload moves the filament */
} deneb_material_phase_t;

#endif
