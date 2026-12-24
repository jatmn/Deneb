/* SPDX-License-Identifier: MPL-2.0 */
#include "sd_card.h"
#include <fcntl.h>
#include <unistd.h>

/* Host job/CLI fixtures use a temporary local file and have no MMC hardware.
 * The production release path still owns and closes these descriptors.
 * test_sd_card.c exercises admission against the real card manager. */
bool storage_enroll; /* the latest request could accept a first card */
int __wrap_deneb_sd_acquire_action(deneb_sd_lease_t *lease, bool enroll)
{
    storage_enroll = enroll;
    lease->volume = open(".", O_DIRECTORY | O_RDONLY | O_CLOEXEC);
    if (lease->volume < 0)
        return -1;
    lease->lock = fcntl(lease->volume, F_DUPFD_CLOEXEC, 0);
    if (lease->lock < 0) {
        deneb_sd_release(lease);
        return -1;
    }
    return 0;
}
