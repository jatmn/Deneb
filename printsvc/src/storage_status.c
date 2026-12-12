/* SPDX-License-Identifier: MPL-2.0 */
#include "sd_card.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    static const char *const states[] = {
        [DENEB_SD_UNKNOWN] = "unknown",
        [DENEB_SD_MISSING] = "missing",
        [DENEB_SD_TOO_SMALL] = "too-small",
        [DENEB_SD_CHANGED] = "changed",
        [DENEB_SD_READ_ONLY] = "read-only",
        [DENEB_SD_NO_VOLUME] = "no-writable-volume",
        [DENEB_SD_EMPTY] = "empty",
        [DENEB_SD_FIRST_USE] = "first-use",
        [DENEB_SD_READY] = "ready"
    };
    if (argc > 2 || (argc == 2 && strcmp(argv[1], "--check-empty"))) {
        fputs("usage: deneb-storage-status [--check-empty]\n", stderr);
        return 2;
    }
    deneb_sd_info_t info;
    deneb_sd_state_t state = deneb_sd_inspect(&info, argc == 2);
    printf("storage=%s partitions=%u data_partition=%u\n",
           states[state], info.partitions, info.data_partition);
    deneb_sd_layout_t layout;
    if (deneb_sd_preview(state, &info, &layout))
        printf("preview_only=1 sector_bytes=512 log_start=%" PRIu64 " log_sectors=%" PRIu64
               " data_start=%" PRIu64 " data_sectors=%" PRIu64 "\n",
               layout.log_start, layout.log_sectors, layout.data_start, layout.data_sectors);
    return state == DENEB_SD_READY ? 0 : 1;
}
