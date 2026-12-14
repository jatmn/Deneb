/* SPDX-License-Identifier: MPL-2.0 */
#include "history_queue.h"
#include "sd_card.h"
#include "status_state.h"

#include <stdio.h>
#include <stdatomic.h>
#include <string.h>
#include <unistd.h>

#define CAPACITY 16
struct completion {
    deneb_print_history_entry_t entry;
    char name[sizeof(((deneb_backend_status_state_t *)0)->filename)];
    char uuid[sizeof(((deneb_backend_status_state_t *)0)->uuid)];
    char source[sizeof(((deneb_backend_status_state_t *)0)->source)];
    char state[32];
    int approval;
};
static struct completion jobs[CAPACITY];
static unsigned first;
static atomic_uint count;
static int active = -1;
static time_t next_retry;

/* The request thread can inspect the count, never the queued entries. */
unsigned history_queue_pending(void)
{
    return atomic_load(&count);
}

void history_queue_begin(void)
{
    if (active >= 0)
        close(active);
    active = deneb_sd_pin_approval();
}

static void pop(void)
{
    close(jobs[first].approval);
    first = (first + 1) % CAPACITY;
    --count;
}

static void flush_one(void)
{
    struct completion *job = &jobs[first];
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    if (deneb_sd_acquire_ready(&lease))
        return;
    /* Keep maintenance excluded through publication, including the identity
     * check. The history writer itself serializes independent appenders. */
    if (!deneb_sd_approval_current(job->approval)) {
        fprintf(stderr, "deneb-api: discarded completion for a replaced card\n");
        pop();
    } else {
        int rc = deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, &job->entry);
        if (rc >= 0) {
            if (rc > 0)
                fprintf(stderr, "deneb-api: history published but sync unconfirmed\n");
            pop();
        }
    }
    deneb_sd_release(&lease);
}

void history_queue_finish(const deneb_print_history_entry_t *entry)
{
    if (active < 0) {
        fprintf(stderr, "deneb-api: no storage approval at job start\n");
        return;
    }
    if (count == CAPACITY) {
        fprintf(stderr, "deneb-api: history buffer full, dropped oldest completion\n");
        pop();
    }
    struct completion *job = &jobs[(first + count) % CAPACITY];
    job->approval = active;
    active = -1;
    job->entry = *entry;
    snprintf(job->name, sizeof(job->name), "%s", entry->name);
    snprintf(job->uuid, sizeof(job->uuid), "%s", entry->uuid);
    snprintf(job->source, sizeof(job->source), "%s", entry->source);
    snprintf(job->state, sizeof(job->state), "%s", entry->state);
    job->entry.name = job->name;
    job->entry.uuid = job->uuid;
    job->entry.source = job->source;
    job->entry.state = job->state;
    if (++count == 1)
        flush_one();
}

void history_queue_retry(time_t now)
{
    if (!count || now < next_retry)
        return;
    next_retry = now + 5;
    flush_one();
}

void history_queue_close(void)
{
    while (count)
        pop();
    if (active >= 0)
        close(active);
    active = -1;
    next_retry = 0;
}
