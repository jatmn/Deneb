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
    int probe = prepared ? deneb_sd_log_probe() : -1;
    deneb_sd_info_t info = {0};
    bool ready = deneb_sd_inspect(&info, false) == DENEB_SD_READY;
    const char *result = !prepared ? "skipped" : probe ? "failed" : "ok";
    if (probe == DENEB_SD_LOG_RECOVERY_UNCONFIRMED) {
        result = "skipped log_recovery=unconfirmed";
        fputs("Earlier record recovery could not be confirmed. No new probe was written.\n", stderr);
    } else if (probe == DENEB_SD_LOG_UNCONFIRMED) {
        result = "unconfirmed";
        fputs("Probe record may already be saved. Check the log before retrying.\n", stderr);
    }
    printf("storage=%s partitions=%u data_partition=%u log_probe=%s\n",
           ready ? "ready" : "unavailable", info.partitions, info.data_partition, result);
    return ready && !probe ? 0 : 1;
}
