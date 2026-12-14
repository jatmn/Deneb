/* SPDX-License-Identifier: MPL-2.0 */
#include "diagnostics_sd.h"
#include "sd_card.h"

#include <stdio.h>
#include <string.h>

/* Explicit RAM-console operation only. No automatic enrollment of a
 * replacement, raw-device writer or formatting backend is linked. */
int main(int argc, char **argv)
{
    if (argc != 2 || strcmp(argv[1], "--use-existing")) {
        fputs("usage: deneb-storage-session --use-existing\n", stderr);
        return 2;
    }
    bool prepared = deneb_sd_prepare() == DENEB_SD_READY;
    bool logged = prepared && !deneb_sd_log_probe();
    deneb_sd_info_t info = {0};
    bool ready = deneb_sd_inspect(&info, false) == DENEB_SD_READY;
    printf("storage=%s partitions=%u data_partition=%u log_probe=%s\n",
           ready ? "ready" : "unavailable", info.partitions, info.data_partition,
           !prepared ? "skipped" : (logged ? "ok" : "failed"));
    return ready && logged ? 0 : 1;
}
