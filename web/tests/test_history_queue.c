/* SPDX-License-Identifier: MPL-2.0 */
#include "history_queue.h"
#include "sd_card.h"

#include "../../common/tests/fixture_host.h"

#ifdef TEST_HISTORY_STATUS
#include "../src/backend_zmq.c"
#endif

static bool present;
static deneb_sd_lease_t *held;
static int approved_volume = -1;
static FILE *receipt;
static const char *expected_uuid = "A";
static int writes, result, last_pin, pins;
static pthread_mutex_t card_gate = PTHREAD_MUTEX_INITIALIZER;
static atomic_bool appending;

#define WAIT_HISTORY(done) \
    POLL_UNTIL(2000, done, nanosleep(&(struct timespec){ .tv_nsec = 1000000 }, NULL), \
               fprintf(stderr, "line %d waiting for %s\n", __LINE__, #done))

static void wait_writer(void)
{
    WAIT_HISTORY(!history_queue_flushing());
}

/* Replacing the receipt leaves old pins open on the previous inode. */
static void replace_receipt(void)
{
    EXPECT_WHEN(receipt, !fclose(receipt));
    receipt = fixture_scratch();
}

CHECKED_RESPONSE(int, deneb_sd_pin_approval, (void), receipt,
    COUNT_EVENT(pins, last_pin = checked_fd(dup(fileno(receipt)))), last_pin)
bool deneb_sd_approval_current(int pin)
{
    struct stat pinned, current;
    assert(held && !fstat(pin, &pinned) && !fstat(fileno(receipt), &current));
    if (pinned.st_dev == current.st_dev && pinned.st_ino == current.st_ino) {
        DRIVE_VALUE(approved_volume, held->volume, return true);
    }
    /* Allow shutdown to race a failed approval check deterministically. */
    EXPECT_RESULT(pthread_mutex_lock(&card_gate), 0, !pthread_mutex_unlock(&card_gate));
    return false;
}
int deneb_sd_acquire_ready(deneb_sd_lease_t *lease)
{
    assert(!held && lease);
    RETURN_ERROR_IF(!present, -1);
    held = lease;
    DRIVE_VALUE(lease->volume, checked_fd(open(".", O_RDONLY | O_DIRECTORY)), return 0);
}
STUB_CALLBACK(deneb_sd_release, (deneb_sd_lease_t *lease), held == lease && lease && !close(lease->volume),
    INPUT_STEP(held, NULL, approved_volume = -1))
int deneb_print_history_append_leased(const deneb_sd_lease_t *lease,
                                      const deneb_print_history_entry_t *entry)
{
    assert(held == lease && approved_volume >= 0 && lease->volume == approved_volume);
    CHECK_THEN(fcntl(approved_volume, F_GETFD) >= 0, atomic_store(&appending, true));
    EXPECT_RESULT(pthread_mutex_lock(&card_gate), 0, !pthread_mutex_unlock(&card_gate));
    atomic_store(&appending, false);
    assert(!strcmp(entry->name, "fixture") && !strcmp(entry->state, "completed"));
    EXPECT_STRING(entry->uuid, expected_uuid, entry->started_at == 10 && entry->finished_at == 15);
    COUNT_EVENT(writes, return result);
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
        EXPECT_AFTER(log_status_transition(&printing), !pins);
        EXPECT_AFTER(log_status_transition(&idle), !pins && !writes && !history_queue_pending());
        assert(history_queue_approval_dropped() == 1);
        EXPECT_AFTER(backend_zmq_deinit(), !history_queue_approval_dropped());
    }
    /* Only a subsequently observed start can pin the current approval. */
    EXPECT_AFTER(log_status_transition(&idle), !pins);
    EXPECT_AFTER(log_status_transition(&printing), pins == 1);
    EXPECT_AFTER(backend_zmq_deinit(), fcntl(last_pin, F_GETFD) < 0);
    present = false;
}
#endif

static int queue_job(deneb_print_history_entry_t *job)
{
    history_queue_begin();
    int pin = last_pin;
    history_queue_finish(job);
    return pin;
}

static void stalled_writer(deneb_print_history_entry_t *job)
{
    /* A synchronous append, a second writer, or waiting on the writer
     * during shutdown would deadlock this test or trip the lease checks. */
    CHECK_THEN(!pthread_mutex_lock(&card_gate), result = DENEB_HISTORY_UNCERTAIN);
    int before = writes;
    int pin = queue_job(job);
    EXPECT_AFTER(WAIT_HISTORY(atomic_load(&appending)), history_queue_flushing() && history_queue_pending() == 1);
    for (int i = 0; i < 16; ++i) {
        history_queue_retry(200 + i * 5);
        queue_job(job);
    }
    EXPECT_FLAG(history_queue_pending() == 16 && history_queue_overflow_dropped() == 1, true, fcntl(pin, F_GETFD) >= 0);
    EXPECT_AFTER(history_queue_close(), !history_queue_pending() && history_queue_flushing());
    assert(fcntl(last_pin, F_GETFD) < 0 && fcntl(pin, F_GETFD) >= 0);
    /* A restarted subscriber cannot displace a stalled writer. */
    queue_job(job);
    EXPECT_AFTER(history_queue_retry(400), history_queue_pending() == 1);
    assert(!pthread_mutex_unlock(&card_gate));
    EXPECT_AFTER(wait_writer(), writes == before + 1 && !held && fcntl(pin, F_GETFD) < 0);
    EXPECT_TRANSITION(!history_queue_unconfirmed(), result = 0, history_queue_pending() == 1);
    history_queue_retry(405);
    EXPECT_AFTER(wait_writer(), writes == before + 2 && !held && !history_queue_pending());
    history_queue_close();
}

static void replacement_retry(deneb_print_history_entry_t job)
{
    int before = writes;
    present = false;
    int original = queue_job(&job);
    EXPECT_AFTER(wait_writer(), !history_queue_approval_dropped());
    replace_receipt();
    history_queue_begin();
    int replacement = last_pin;
    EXPECT_INPUT(job.uuid, "B", history_queue_finish(&job), history_queue_pending() == 2 && original != replacement);
    assert(fcntl(original, F_GETFD) >= 0 && fcntl(replacement, F_GETFD) >= 0);

    /* Retry with both pins live. Only the replacement's job can be saved. */
    present = true;
    expected_uuid = "B";
    history_queue_retry(500);
    EXPECT_AFTER(wait_writer(), writes == before && history_queue_pending() == 1);
    assert(history_queue_approval_dropped() == 1 && !history_queue_overflow_dropped());
    CHECK_THEN(fcntl(original, F_GETFD) < 0 && fcntl(replacement, F_GETFD) >= 0, history_queue_retry(505));
    EXPECT_AFTER(wait_writer(), writes == before + 1 && !history_queue_pending());
    assert(history_queue_approval_dropped() == 1 && !history_queue_unconfirmed());
    EXPECT_TRANSITION(fcntl(replacement, F_GETFD) < 0, history_queue_close(), !history_queue_approval_dropped());

    AFTER_OK(pthread_mutex_lock(&card_gate), history_queue_begin());
    replace_receipt();
    history_queue_finish(&job);
    EXPECT_AFTER(history_queue_close(), history_queue_flushing());
    assert(!pthread_mutex_unlock(&card_gate));
    EXPECT_AFTER(wait_writer(), writes == before + 1 && !history_queue_approval_dropped());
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
    queue_job(&job);
    EXPECT_AFTER(wait_writer(), !writes && history_queue_pending() == 1);
    name[0] = 'X';
    unsigned revision = history_queue_retry(10);
    wait_writer();
    DRIVE_VALUE(present, true, EXPECT_INPUT(result, -1, history_queue_retry(11), !writes));
    history_queue_retry(15);
    EXPECT_AFTER(wait_writer(), writes == 1 && !held && history_queue_pending() == 1);
    EXPECT_AFTER(result = 0, history_queue_retry(20) == revision);
    EXPECT_AFTER(wait_writer(), history_queue_retry(25) == revision + 1);
    EXPECT_AFTER(wait_writer(), writes == 2 && fcntl(last_pin, F_GETFD) < 0 && !history_queue_pending());
    assert(!history_queue_unconfirmed());
    name[0] = 'f';
    DRIVE_VALUE(result, DENEB_HISTORY_UNCERTAIN, queue_job(&job));
    EXPECT_AFTER(wait_writer(), history_queue_retry(30) == revision + 2);
    EXPECT_AFTER(wait_writer(), writes == 3 && !held);
    CHECK_THEN(history_queue_unconfirmed() && !history_queue_pending(), history_queue_begin());
    replace_receipt();
    history_queue_finish(&job);
    EXPECT_AFTER(wait_writer(), writes == 3 && fcntl(last_pin, F_GETFD) < 0);
    CHECK_THEN(history_queue_unconfirmed() && history_queue_approval_dropped() == 1, history_queue_finish(&job)); /* No receipt pinned at job start. */
    CHECK_THEN(history_queue_approval_dropped() == 2 && !history_queue_pending(), present = false);
    queue_job(&job);
    history_queue_close();
    EXPECT_AFTER(wait_writer(), !history_queue_pending() && !history_queue_unconfirmed());
    EXPECT_RESULT(history_queue_approval_dropped(), 0, fcntl(last_pin, F_GETFD) < 0);
    /* No storage available. Each overflow must release one pin, and the
     * warning outlives the remaining records when the card returns. */
    int oldest[2];
    for (int i = 0; i < 18; ++i) {
        int pin = queue_job(&job);
        SAMPLE_WHEN(i < 2, oldest[i], pin);
        wait_writer();
        EXPECT_WHEN(i >= 16, fcntl(oldest[i - 16], F_GETFD) < 0);
        assert(history_queue_overflow_dropped() == (i < 16 ? 0u : (unsigned)i - 15));
    }
    CHECK_THEN(history_queue_pending() == 16 && writes == 3, present = true);
    result = 0;
    for (int i = 0; i < 16; ++i) {
        history_queue_retry(40 + i * 5);
        wait_writer();
    }
    assert(!history_queue_pending() && writes == 19);
    EXPECT_RESULT(history_queue_overflow_dropped(), 2, !history_queue_approval_dropped());
    EXPECT_AFTER(history_queue_close(), !history_queue_overflow_dropped());
    stalled_writer(&job);
    EXPECT_AFTER(replacement_retry(job), !fclose(receipt));
    return 0;
}
