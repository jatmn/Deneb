/* SPDX-License-Identifier: MPL-2.0 */
/* Private to sd_card.c. Only the host fixture supplies an executor. No
 * block writer, mount command, or formatter is provided by this file. */
#ifndef DENEB_SD_CARD_FORMAT_H
#define DENEB_SD_CARD_FORMAT_H

typedef enum {
    SD_CHECK_ZERO,
    SD_DETACH,
    SD_PARTITION,
    SD_LOG_FS,
    SD_DATA_FS,
    SD_MOUNT_BOTH
} format_step_t;

/* The backend must pin the same media throughout, reject a changed disk
 * sequence, and refuse busy or foreign mounts before changing the layout. */
typedef bool (*format_step_fn)(void *ctx, format_step_t step, uint64_t diskseq,
                               const deneb_sd_layout_t *layout);

typedef struct {
    uint64_t diskseq;
    field_t cid, saved;
    deneb_sd_info_t info;
    deneb_sd_layout_t layout;
} format_card_t;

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

static bool partition_matches(const char *path, uint64_t start, uint64_t sectors,
                              const char *mountpoint)
{
    int dir = open(path, SD_READ | O_DIRECTORY);
    if (dir < 0)
        return false;
    field_t text;
    uint64_t n;
    dev_t dev;
    bool ok = !field(dir, "start", text) && decimal(text, &n) && n == start &&
              !field(dir, "size", text) && decimal(text, &n) && n == sectors &&
              !field(dir, "ro", text) && !strcmp(text, "0") &&
              read_dev(dir, &dev) && writable_directory(mountpoint, dev, false);
    close(dir);
    return ok;
}

static bool accept_layout(const format_card_t *card)
{
    const deneb_sd_layout_t *layout = &card->layout;
    if (card->info.partitions != 2 || card->info.data_partition != 2 ||
        !partition_matches(SD_SYS "/mmcblk0p1", layout->log_start, layout->log_sectors,
                           SD_DATA "/deneb-logs") ||
        !partition_matches(SD_SYS "/mmcblk0p2", layout->data_start, layout->data_sectors,
                           SD_DATA) || access(SD_SPOOL, F_OK))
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
    format_card_t card, now;
    bool ok = format_snapshot(&card);
    if (ok && automatic)
        ok = !card.info.partitions && (!card.saved[0] || !strcmp(card.saved, card.cid)) &&
             run(ctx, SD_CHECK_ZERO, card.diskseq, &card.layout);
    else if (ok)
        ok = same_card(&card, &proposed) && card.info.partitions == proposed.info.partitions;
    const format_step_t steps[] = {SD_DETACH, SD_PARTITION, SD_LOG_FS, SD_DATA_FS,
                                   SD_MOUNT_BOTH};
    for (size_t i = 0; ok && i < sizeof(steps) / sizeof(steps[0]); ++i) {
        ok = format_snapshot(&now) && same_card(&card, &now) &&
             (steps[i] > SD_PARTITION || now.info.partitions == card.info.partitions) &&
             run(ctx, steps[i], card.diskseq, &card.layout);
    }
    ok = ok && format_snapshot(&now) && same_card(&card, &now) && accept_layout(&now);
    close(lock);
    return ok;
}
#endif
