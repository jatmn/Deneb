/* SPDX-License-Identifier: MPL-2.0 */
#include "history_queue.h"
#include "sd_card.h"

#include <assert.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef TEST_HISTORY_STATUS
#include "../src/backend_zmq.c"

static int cleanups, captures;
deneb_pending_job_key_t deneb_pending_job_file_capture(const char *uuid, const char *path)
{
    assert(!path && !strcmp(uuid, "982cb02c-b934-499a-b670-5af4b5a9ac02"));
    deneb_pending_job_key_t key = {.tracker = ++captures};
    strcpy(key.uuid, uuid);
    return key;
}

int deneb_pending_job_file_clear_key(const deneb_pending_job_key_t *key)
{
    assert(key->tracker == cleanups + 1);
    ++cleanups;
    return 0;
}
#endif

static bool present;
static deneb_sd_lease_t *held;
static int approved_volume = -1;
static FILE *receipt;
static const char *expected_uuid = "A";
static int writes, result, last_pin, pins;
static pthread_mutex_t card_gate = PTHREAD_MUTEX_INITIALIZER;
static atomic_bool appending;

static void wait_writer(void)
{
    for (int i = 0; history_queue_flushing(); ++i) {
        assert(i < 2000);
        nanosleep(&(struct timespec){ .tv_nsec = 1000000 }, NULL);
    }
}

/* Replacing the receipt leaves old pins open on the previous inode. */
static void replace_receipt(void)
{
    if (receipt)
        assert(!fclose(receipt));
    receipt = tmpfile();
    assert(receipt);
}

int deneb_sd_pin_approval(void)
{
    ++pins;
    last_pin = dup(fileno(receipt));
    assert(last_pin >= 0);
    return last_pin;
}
bool deneb_sd_approval_current(int pin)
{
    struct stat pinned, current;
    assert(held && !fstat(pin, &pinned) && !fstat(fileno(receipt), &current));
    if (pinned.st_dev == current.st_dev && pinned.st_ino == current.st_ino) {
        approved_volume = held->volume;
        return true;
    }
    /* Allow shutdown to race a failed approval check deterministically. */
    assert(!pthread_mutex_lock(&card_gate));
    assert(!pthread_mutex_unlock(&card_gate));
    return false;
}
int deneb_sd_acquire_ready(deneb_sd_lease_t *lease)
{
    assert(!held && lease);
    if (!present)
        return -1;
    held = lease;
    lease->volume = open(".", O_RDONLY | O_DIRECTORY);
    assert(lease->volume >= 0);
    return 0;
}
void deneb_sd_release(deneb_sd_lease_t *lease)
{
    assert(held == lease && !close(lease->volume));
    held = NULL;
    approved_volume = -1;
}
int deneb_print_history_append_leased(const deneb_sd_lease_t *lease,
                                      const deneb_print_history_entry_t *entry)
{
    assert(held == lease && approved_volume >= 0 && lease->volume == approved_volume);
    assert(fcntl(approved_volume, F_GETFD) >= 0);
    atomic_store(&appending, true);
    assert(!pthread_mutex_lock(&card_gate));
    assert(!pthread_mutex_unlock(&card_gate));
    atomic_store(&appending, false);
    assert(!strcmp(entry->name, "fixture") && !strcmp(entry->state, "completed"));
    assert(!strcmp(entry->uuid, expected_uuid));
    assert(entry->started_at == 10 && entry->finished_at == 15);
    ++writes;
    return result;
}

#ifdef TEST_HISTORY_STATUS
static void already_printing(void)
{
    printer_state_t printing = {.is_printing = true, .filename = "fixture",
                                .uuid = "982cb02c-b934-499a-b670-5af4b5a9ac02"};
    printer_state_t idle = {0};
    /* An approved replacement could be present when the subscriber starts. */
    present = true;
    for (int i = 0; i < 2; ++i) {
        log_status_transition(&printing);
        log_status_transition(&printing);
        assert(!pins);
        log_status_transition(&idle);
        assert(cleanups == i + 1);
        assert(!pins && !writes && !history_queue_pending());
        assert(history_queue_approval_dropped() == 1);
        backend_zmq_deinit();
        assert(!history_queue_approval_dropped());
    }
    /* Only a subsequently observed start can pin the current approval. */
    log_status_transition(&idle);
    assert(!pins);
    log_status_transition(&printing);
    assert(pins == 1);
    backend_zmq_deinit();
    assert(fcntl(last_pin, F_GETFD) < 0);
    present = false;
}
#endif

static void stalled_writer(deneb_print_history_entry_t *job)
{
    /* A synchronous append, a second writer, or waiting on the writer
     * during shutdown would deadlock this test or trip the lease checks. */
    assert(!pthread_mutex_lock(&card_gate));
    result = DENEB_HISTORY_UNCERTAIN;
    int before = writes;
    history_queue_begin();
    int pin = last_pin;
    history_queue_finish(job);
    for (int i = 0; !atomic_load(&appending); ++i) {
        assert(i < 2000);
        nanosleep(&(struct timespec){ .tv_nsec = 1000000 }, NULL);
    }
    assert(history_queue_flushing() && history_queue_pending() == 1);
    for (int i = 0; i < 16; ++i) {
        history_queue_retry(200 + i * 5);
        history_queue_begin();
        history_queue_finish(job);
    }
    assert(history_queue_pending() == 16 && history_queue_overflow_dropped() == 1);
    assert(fcntl(pin, F_GETFD) >= 0);
    history_queue_close();
    assert(!history_queue_pending() && history_queue_flushing());
    assert(fcntl(last_pin, F_GETFD) < 0 && fcntl(pin, F_GETFD) >= 0);
    /* A restarted subscriber cannot displace a stalled writer. */
    history_queue_begin();
    history_queue_finish(job);
    history_queue_retry(400);
    assert(history_queue_pending() == 1);
    assert(!pthread_mutex_unlock(&card_gate));
    wait_writer();
    assert(writes == before + 1 && !held && fcntl(pin, F_GETFD) < 0);
    assert(!history_queue_unconfirmed());
    result = 0;
    assert(history_queue_pending() == 1);
    history_queue_retry(405);
    wait_writer();
    assert(writes == before + 2 && !held && !history_queue_pending());
    history_queue_close();
}

static void replacement_retry(deneb_print_history_entry_t job)
{
    int before = writes;
    present = false;
    history_queue_begin();
    int original = last_pin;
    history_queue_finish(&job);
    wait_writer();
    assert(!history_queue_approval_dropped());
    replace_receipt();
    history_queue_begin();
    int replacement = last_pin;
    job.uuid = "B";
    history_queue_finish(&job);
    assert(history_queue_pending() == 2 && original != replacement);
    assert(fcntl(original, F_GETFD) >= 0 && fcntl(replacement, F_GETFD) >= 0);

    /* Retry with both pins live. Only the replacement's job can be saved. */
    present = true;
    expected_uuid = "B";
    history_queue_retry(500);
    wait_writer();
    assert(writes == before && history_queue_pending() == 1);
    assert(history_queue_approval_dropped() == 1 && !history_queue_overflow_dropped());
    assert(fcntl(original, F_GETFD) < 0 && fcntl(replacement, F_GETFD) >= 0);
    history_queue_retry(505);
    wait_writer();
    assert(writes == before + 1 && !history_queue_pending());
    assert(history_queue_approval_dropped() == 1 && !history_queue_unconfirmed());
    assert(fcntl(replacement, F_GETFD) < 0);
    history_queue_close();
    assert(!history_queue_approval_dropped());

    assert(!pthread_mutex_lock(&card_gate));
    history_queue_begin();
    replace_receipt();
    history_queue_finish(&job);
    history_queue_close();
    assert(history_queue_flushing());
    assert(!pthread_mutex_unlock(&card_gate));
    wait_writer();
    assert(writes == before + 1 && !history_queue_approval_dropped());
}

int main(void)
{
    replace_receipt();
#ifdef TEST_HISTORY_STATUS
    already_printing();
#endif
    char name[16] = "fixture";
    deneb_print_history_entry_t job = {.name=name, .state="completed", .uuid="A",
        .source="USB", .started_at=10, .finished_at=15};
    history_queue_begin();
    history_queue_finish(&job);
    wait_writer();
    assert(!writes && history_queue_pending() == 1);
    name[0] = 'X';
    history_queue_retry(10);
    wait_writer();
    present = true;
    result = -1;
    history_queue_retry(11);
    assert(!writes);
    history_queue_retry(15);
    wait_writer();
    assert(writes == 1 && !held && history_queue_pending() == 1);
    result = 0;
    history_queue_retry(20);
    wait_writer();
    history_queue_retry(25);
    wait_writer();
    assert(writes == 2 && fcntl(last_pin, F_GETFD) < 0 && !history_queue_pending());
    assert(!history_queue_unconfirmed());
    name[0] = 'f';
    result = DENEB_HISTORY_UNCERTAIN;
    history_queue_begin();
    history_queue_finish(&job);
    wait_writer();
    history_queue_retry(30);
    wait_writer();
    assert(writes == 3 && !held);
    assert(history_queue_unconfirmed() && !history_queue_pending());
    history_queue_begin();
    replace_receipt();
    history_queue_finish(&job);
    wait_writer();
    assert(writes == 3 && fcntl(last_pin, F_GETFD) < 0);
    assert(history_queue_unconfirmed() && history_queue_approval_dropped() == 1);
    history_queue_finish(&job); /* No receipt pinned at job start. */
    assert(history_queue_approval_dropped() == 2 && !history_queue_pending());
    present = false;
    history_queue_begin();
    history_queue_finish(&job);
    history_queue_close();
    wait_writer();
    assert(!history_queue_pending() && !history_queue_unconfirmed());
    assert(!history_queue_approval_dropped());
    assert(fcntl(last_pin, F_GETFD) < 0);
    /* No storage available. Each overflow must release one pin, and the
     * warning outlives the remaining records when the card returns. */
    int oldest[2];
    for (int i = 0; i < 18; ++i) {
        history_queue_begin();
        if (i < 2)
            oldest[i] = last_pin;
        history_queue_finish(&job);
        wait_writer();
        if (i >= 16)
            assert(fcntl(oldest[i - 16], F_GETFD) < 0);
        assert(history_queue_overflow_dropped() == (i < 16 ? 0u : (unsigned)i - 15));
    }
    assert(history_queue_pending() == 16 && writes == 3);
    present = true;
    result = 0;
    for (int i = 0; i < 16; ++i) {
        history_queue_retry(40 + i * 5);
        wait_writer();
    }
    assert(!history_queue_pending() && writes == 19);
    assert(history_queue_overflow_dropped() == 2);
    assert(!history_queue_approval_dropped());
    history_queue_close();
    assert(!history_queue_overflow_dropped());
    stalled_writer(&job);
    replacement_retry(job);
    assert(!fclose(receipt));
    return 0;
}
