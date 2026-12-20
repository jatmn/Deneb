/* SPDX-License-Identifier: MPL-2.0 */
#include "history_queue.h"
#include "sd_card.h"
#include "status_state.h"

#include <limits.h>
#include <pthread.h>
#include <stdio.h>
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
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static bool writing, abandoned, unconfirmed;
static unsigned count, overflow_dropped, approval_dropped;
static unsigned retired;
static int active = -1;
static time_t next_retry;

/* The API loop owns active and next_retry. A detached
 * writer owns jobs[0] during I/O and only locks to retire the result. */
unsigned history_queue_pending(void)
{
    pthread_mutex_lock(&lock);
    unsigned pending = count - (unsigned)abandoned;
    pthread_mutex_unlock(&lock);
    return pending;
}

bool history_queue_flushing(void)
{
    pthread_mutex_lock(&lock);
    bool busy = writing;
    pthread_mutex_unlock(&lock);
    return busy;
}

unsigned history_queue_overflow_dropped(void)
{
    pthread_mutex_lock(&lock);
    unsigned dropped = overflow_dropped;
    pthread_mutex_unlock(&lock);
    return dropped;
}

bool history_queue_unconfirmed(void)
{
    pthread_mutex_lock(&lock);
    bool warning = unconfirmed;
    pthread_mutex_unlock(&lock);
    return warning;
}

unsigned history_queue_approval_dropped(void)
{
    pthread_mutex_lock(&lock);
    unsigned dropped = approval_dropped;
    pthread_mutex_unlock(&lock);
    return dropped;
}

/* Caller holds lock. Keep losses distinct from queue overflow. */
static void record_approval_loss(void)
{
    if (approval_dropped < UINT_MAX)
        ++approval_dropped;
}

void history_queue_begin(void)
{
    if (active >= 0)
        close(active);
    active = deneb_sd_pin_approval();
}

/* The receipt is a read-only settings descriptor. Never move or close the
 * writer's record before it releases its SD lease. Caller holds lock. */
static void remove_job(unsigned index)
{
    close(jobs[index].approval);
    --count;
    if (index < count)
        memmove(&jobs[index], &jobs[index + 1], (count - index) * sizeof(*jobs));
}

static int publish(const struct completion *job, bool *approval_lost)
{
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    if (deneb_sd_acquire_ready(&lease))
        return -1;
    int result = 0;
    /* Keep maintenance excluded through publication, including the identity
     * check. The history writer itself serializes independent appenders. */
    if (!deneb_sd_approval_current(job->approval)) {
        *approval_lost = true;
    } else {
        deneb_print_history_entry_t entry = job->entry;
        entry.name = job->name;
        entry.uuid = job->uuid;
        entry.source = job->source;
        entry.state = job->state;
        result = deneb_print_history_append_leased(&lease, &entry);
    }
    deneb_sd_release(&lease);
    if (*approval_lost)
        fprintf(stderr, "deneb-api: discarded completion for a replaced card\n");
    else if (result > 0)
        fprintf(stderr, "deneb-api: history published but sync unconfirmed\n");
    return result;
}

static void *flush_one(void *unused)
{
    (void)unused;
    bool approval_lost = false;
    int result = publish(&jobs[0], &approval_lost);
    pthread_mutex_lock(&lock);
    /* Published records can already be visible. Warn without replaying
     * them, and never carry a late result into a new API session. */
    if (result > 0 && !abandoned)
        unconfirmed = true;
    if (approval_lost && !abandoned)
        record_approval_loss();
    if (result >= 0 || abandoned) {
        if (!abandoned) ++retired;
        remove_job(0);
    }
    writing = abandoned = false;
    pthread_mutex_unlock(&lock);
    return NULL;
}

/* Caller holds lock. Leave the job queued for retry on resource failure. */
static void start_writer(void)
{
    pthread_t thread;
    pthread_attr_t attr;
    if (pthread_attr_init(&attr))
        return;
    if (!pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED))
        writing = pthread_create(&thread, &attr, flush_one, NULL) == 0;
    pthread_attr_destroy(&attr);
}

void history_queue_finish(const deneb_print_history_entry_t *entry)
{
    pthread_mutex_lock(&lock);
    if (active < 0) {
        record_approval_loss();
        pthread_mutex_unlock(&lock);
        fprintf(stderr, "deneb-api: no storage approval at job start\n");
        return;
    }
    bool full = count == CAPACITY;
    if (full) {
        if (overflow_dropped < UINT_MAX)
            ++overflow_dropped;
        remove_job(writing ? 1 : 0);
    }
    struct completion *job = &jobs[count];
    job->approval = active;
    active = -1;
    job->entry = *entry;
    snprintf(job->name, sizeof(job->name), "%s", entry->name);
    snprintf(job->uuid, sizeof(job->uuid), "%s", entry->uuid);
    snprintf(job->source, sizeof(job->source), "%s", entry->source);
    snprintf(job->state, sizeof(job->state), "%s", entry->state);
    /* Bind pointers only during publication. Waiting records can move. */
    job->entry.name = job->entry.uuid = job->entry.source = job->entry.state = NULL;
    if (++count == 1)
        start_writer();
    pthread_mutex_unlock(&lock);
    if (full)
        fprintf(stderr, "deneb-api: history buffer full, dropped oldest waiting completion\n");
}

unsigned history_queue_retry(time_t now)
{
    pthread_mutex_lock(&lock);
    if (count && !writing && now >= next_retry) {
        next_retry = now + 5;
        start_writer();
    }
    unsigned revision = retired;
    pthread_mutex_unlock(&lock);
    return revision;
}

void history_queue_close(void)
{
    /* Never join a worker stalled on the card. It closes its own pin on
     * return, even on failure. A new session cannot reuse its slot. */
    pthread_mutex_lock(&lock);
    abandoned = writing;
    while (count > (unsigned)writing)
        remove_job(count - 1);
    overflow_dropped = 0;
    approval_dropped = 0;
    unconfirmed = false;
    pthread_mutex_unlock(&lock);
    if (active >= 0)
        close(active);
    active = -1;
    next_retry = 0;
}
