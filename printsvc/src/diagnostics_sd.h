/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINTSVC_DIAGNOSTICS_SD_H
#define DENEB_PRINTSVC_DIAGNOSTICS_SD_H

#include <stddef.h>

#define DENEB_DIAG_PREVIOUS_SUFFIX ".deneb-previous"

typedef struct {
    char text[2048];
    size_t length;
} deneb_diag_event_t;

#ifdef DENEB_PRINTSVC_SD_LOG
#include <stdbool.h>
#include <sys/stat.h>

#define DENEB_SD_LOG_NAME "deneb-printsvc.log"
#define DENEB_SD_LOG_HEADER "# Deneb printsvc microSD diagnostics v1\n"

/* The service thread only queues records. The writer owns the lease,
 * directory and rotation state until it has closed the event's files. */
int deneb_sd_log_start(void);
bool deneb_sd_log_running(void);
bool deneb_sd_log_enqueue(const deneb_diag_event_t *event);
void deneb_sd_log_stop(void);

bool deneb_sd_log_file_valid(int dir, int fd, const struct stat *st, bool created);
/* A positive result means the record may already be visible. Never
 * automatically retry a probe when sync or verification failed. */
#define DENEB_SD_LOG_UNCONFIRMED 1
/* An older staged record was published. The new event was never written. */
#define DENEB_SD_LOG_RECOVERY_UNCONFIRMED 2
int deneb_diagnostics_write_sd_record(int dir, const deneb_diag_event_t *event, bool verify_write);
#ifdef DENEB_STORAGE_SESSION
int deneb_sd_log_probe(void);
#endif
#endif
#endif
