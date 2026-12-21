/* SPDX-License-Identifier: MPL-2.0 */
/* Private to sd_card.c. The same confirmations and execution stages
 * govern the host fixture and the opt-in Linux executor. */
#ifndef DENEB_SD_CARD_FORMAT_H
#define DENEB_SD_CARD_FORMAT_H

typedef enum {
    SD_CHECK_ZERO,
    SD_DETACH,
    SD_PARTITION,
    SD_LOG_FS,
    SD_DATA_FS,
    SD_FINISH_IO,
    SD_MOUNT_BOTH
} format_step_t;

/* The backend must pin the media through final device I/O, reject a changed disk
 * sequence, and refuse busy or foreign mounts before changing the layout. */
typedef bool (*format_step_fn)(void *ctx, format_step_t step, uint64_t diskseq,
                               const deneb_sd_layout_t *layout);

typedef struct {
    uint64_t diskseq;
    field_t cid, saved;
    deneb_sd_info_t info;
    deneb_sd_layout_t layout;
} format_card_t;

struct format_context {
    int published, lock, channel;
    pid_t guard;
    dev_t device;
    bool failed;
    const format_card_t *first;
};

#if defined(SD_FIRST_SETUP) || defined(DENEB_SD_EXT4)
static bool stop_format_io(struct format_context *ctx);

/* Allow 4 MiB/s plus startup for a full first-use scan on a slower bus. */
static int scan_timeout(uint64_t sectors)
{
    uint64_t seconds = sectors / 8192 + 30;
    return seconds > 7200 ? 7200000 : (int)seconds * 1000;
}
#endif

static format_card_t proposed;
static uint64_t format_token;

static bool read_sequence(uint64_t *seq)
{
    field_t text;
    return !field(AT_FDCWD, SD_SYS "/diskseq", text) && decimal(text, seq) && *seq;
}

static bool format_snapshot(format_card_t *card)
{
    uint64_t end;
    if (!read_sequence(&card->diskseq) ||
        !format_candidate(&card->info, card->cid, &card->layout))
        return false;
    int result = receipt_field(card->saved);
    if (result == 1)
        card->saved[0] = 0;
    else if (result || !valid_cid(card->saved))
        return false;
    return read_sequence(&end) && end == card->diskseq;
}

/* Single-use confirmation for the exact card shown in the warning. */
static uint64_t offer_format(deneb_sd_layout_t *layout)
{
    static uint64_t generation;
    *layout = (deneb_sd_layout_t){0};
    format_token = 0;
    int lock = deneb_background_action_exclusive(SD_LOCK);
    if (lock < 0)
        return 0;
    if (format_snapshot(&proposed)) {
        if (!++generation)
            ++generation;
        format_token = generation;
        *layout = proposed.layout;
    }
    close(lock);
    return format_token;
}

static bool same_card(const format_card_t *a, const format_card_t *b)
{
    return a->diskseq == b->diskseq && a->info.sectors == b->info.sectors &&
           !strcmp(a->cid, b->cid) && !strcmp(a->saved, b->saved);
}

static bool accept_layout(const format_card_t *card)
{
    int volume = open(SD_DATA, SD_READ | O_DIRECTORY);
    if (volume < 0)
        return false;
    int logs = openat(volume, "deneb-logs", SD_READ | O_DIRECTORY);
    bool valid = logs >= 0 && matches_layout(&card->info, &card->layout, volume, logs);
    if (logs >= 0)
        close(logs);
    close(volume);
    if (!valid || access(SD_SPOOL, F_OK))
        return false;
    if (!card->saved[0] || !strcmp(card->saved, card->cid))
        return accept_first(card->cid) == DENEB_SD_READY;
    int fd = open(SD_DATA, SD_READ | O_DIRECTORY);
    if (fd < 0)
        return false;
    bool ok = publish_receipt(card->cid, card->saved, fd) == DENEB_SD_READY;
    close(fd);
    return ok;
}

/* The caller holds the exclusive maintenance lock throughout. */
static bool execute_locked(const format_card_t *first, format_step_fn run, void *ctx)
{
    format_card_t card, now;
    bool ok = format_snapshot(&card);
    if (ok && first)
        ok = !card.info.partitions && !card.saved[0] && same_card(&card, first) &&
             run(ctx, SD_CHECK_ZERO, card.diskseq, &card.layout);
    else if (ok)
        ok = same_card(&card, &proposed) && card.info.partitions == proposed.info.partitions;
    const format_step_t steps[] = {SD_DETACH, SD_PARTITION, SD_LOG_FS, SD_DATA_FS,
                                   SD_FINISH_IO, SD_MOUNT_BOTH};
    for (size_t i = 0; ok && i < sizeof(steps) / sizeof(steps[0]); ++i) {
        ok = format_snapshot(&now) && same_card(&card, &now) &&
             (steps[i] > SD_PARTITION || now.info.partitions == card.info.partitions) &&
             run(ctx, steps[i], card.diskseq, &card.layout);
    }
    return ok && format_snapshot(&now) && same_card(&card, &now) && accept_layout(&now);
}

#ifdef DENEB_SD_FORMAT_FIXTURE
/* Automatic setup requires a full zero scan on an unpartitioned card.
 * A replacement always needs confirmation, even when it looks blank. */
static bool execute_layout(uint64_t token, bool automatic, format_step_fn run, void *ctx)
{
    if (!run || (automatic ? token != 0 : (!token || token != format_token)))
        return false;
    format_token = 0;
    int lock = deneb_background_action_exclusive(SD_LOCK);
    if (lock < 0)
        return false;
    format_card_t first;
    bool ok = (!automatic || format_snapshot(&first)) &&
              execute_locked(automatic ? &first : NULL, run, ctx);
    close(lock);
    return ok;
}
#endif

/* The caller's own descriptor holds the exclusive lock on this exact file.
 * A shared probe fails only while some descriptor holds it exclusively,
 * and flock on the caller's descriptor then succeeds only if it is that one. */
static bool holds_lock(int lock)
{
    struct stat held, path;
    if (lock < 0 || fstat(lock, &held) || stat(SD_LOCK, &path) ||
        held.st_dev != path.st_dev || held.st_ino != path.st_ino)
        return false;
    int probe = deneb_background_action_share(SD_LOCK);
    if (probe >= 0) {
        close(probe);
        return false;
    }
    return errno == EWOULDBLOCK && !flock(lock, LOCK_EX | LOCK_NB);
}

#if defined(SD_FIRST_SETUP) || defined(DENEB_SD_EXT4)
/* A missing or unreadable settings directory is not proof that the
 * receipt is absent. Never unmount anything to make room for first use. */
static bool first_target(const struct format_context *ctx)
{
    format_card_t now;
    if (!holds_lock(ctx->lock) || !format_snapshot(&now) || !same_card(ctx->first, &now) ||
        now.saved[0] || now.info.partitions || !deneb_sd_format_supported())
        return false;
    int settings = settings_dir();
    if (settings < 0)
        return false;
    struct stat st;
    bool ok = !faccessat(settings, ".", W_OK, 0) &&
              fstatat(settings, "card.cid", &st, AT_SYMLINK_NOFOLLOW) && errno == ENOENT;
    close(settings);
    int volume = open(SD_DATA, SD_READ | O_DIRECTORY);
    if (volume < 0)
        return false;
    ok = ok && empty_target(volume);
    close(volume);
    return ok;
}
#endif

/* The confirmed reformat of the touchscreen and the Web UI. */
static bool execute_confirmed(uint64_t token, int lock, format_step_fn run, void *ctx)
{
    if (!run || !token || token != format_token)
        return false;
    format_token = 0;
    return holds_lock(lock) && execute_locked(NULL, run, ctx);
}
#endif
