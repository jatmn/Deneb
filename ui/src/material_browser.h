/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_MATERIAL_BROWSER_H
#define DENEB_MATERIAL_BROWSER_H

#include "material_catalog.h"
#include "print_profile.h"
#include "print_state_rules.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/wait.h>
#include <unistd.h>

/* Keep bounded screen-local storage even on a card with many profiles. */
typedef struct {
    deneb_material_record_t entries[64];
    unsigned count;
    unsigned depth;
    unsigned filter[2];
    bool limited;
} material_browser_t;

static int compare_material(const void *a, const void *b)
{
    const deneb_material_record_t *x = a, *y = b;
    int n = strcmp(x->brand, y->brand);
    if (!n) n = strcmp(x->type, y->type);
    if (!n) n = strcmp(x->color, y->color);
    return n ? n : strcmp(x->guid, y->guid);
}

static void browser_load(material_browser_t *b)
{
    memset(b, 0, sizeof(*b));
    for (size_t i = 0; i < deneb_print_profile_material_choice_count() && b->count < 64; i++) {
        const deneb_print_profile_material_choice_t *choice = deneb_print_profile_material_choice(i);
        deneb_material_record_t *entry = &b->entries[b->count++];
        snprintf(entry->guid, sizeof(entry->guid), "%s", choice->guid);
        snprintf(entry->brand, sizeof(entry->brand), "%s", DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_BRAND);
        snprintf(entry->type, sizeof(entry->type), "%s", choice->type);
        snprintf(entry->color, sizeof(entry->color), "%s", choice->color);
    }
    int fd = open(DENEB_MATERIAL_CATALOG_DIR, O_DIRECTORY | O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) return;
    DIR *dir = fdopendir(fd);
    if (!dir) {
        close(fd);
        return;
    }
    struct dirent *ent;
    unsigned scanned = 0;
    while ((ent = readdir(dir))) {
        if (++scanned > 512) { b->limited = true; break; }
        deneb_material_record_t item;
        if (ent->d_name[0] == '.' || deneb_material_catalog_read(fd, ent->d_name, &item) ||
            !deneb_print_is_cluster_guid(item.guid) ||
            deneb_print_profile_material_label_from_guid(item.guid))
            continue;
        unsigned i = 0;
        while (i < b->count && strcasecmp(item.guid, b->entries[i].guid))
            ++i;
        if (i < b->count) {
            if (deneb_material_catalog_prefer(&item, &b->entries[i]))
                b->entries[i] = item;
        } else if (b->count < 64) {
            b->entries[b->count++] = item;
        } else {
            b->limited = true;
        }
    }
    closedir(dir);
    /* A winning identity-only version must hide any older labels. */
    unsigned visible = 0;
    for (unsigned i = 0; i < b->count; i++)
        if (b->entries[i].brand[0])
            b->entries[visible++] = b->entries[i];
    b->count = visible;
    qsort(b->entries, b->count, sizeof(*b->entries), compare_material);
}

static const char *browser_row(const material_browser_t *b, unsigned i)
{
    if (i >= b->count)
        return NULL;
    const deneb_material_record_t *entry = b->entries + i;
    bool same_brand = i && !strcmp(entry->brand, b->entries[i-1].brand);
    if (b->depth == 0)
        return same_brand ? NULL : entry->brand;
    if (strcmp(entry->brand, b->entries[b->filter[0]].brand))
        return NULL;
    if (b->depth == 1)
        return same_brand && !strcmp(entry->type, b->entries[i-1].type) ? NULL : entry->type;
    return strcmp(entry->type, b->entries[b->filter[1]].type) ? NULL : entry->color;
}

static bool browser_current(const deneb_material_record_t *entry)
{
    deneb_material_record_t now;
    if (deneb_print_profile_material_label_from_guid(entry->guid))
        return true;
    return !deneb_material_catalog_lookup(entry->guid, &now) &&
           now.version == entry->version && !compare_material(&now, entry);
}

#ifndef DENEB_MATERIAL_UCI
#define DENEB_MATERIAL_UCI "/sbin/uci"
#endif

/* Pass the validated assignment as one argument, without a shell or PATH lookup. */
static int browser_uci(char *operation, char *argument)
{
    char *const args[] = {DENEB_MATERIAL_UCI, "-q", operation, argument, NULL};
    char *const env[] = {"PATH=/usr/sbin:/usr/bin:/sbin:/bin", NULL};
    pid_t child;
    if (posix_spawn(&child, DENEB_MATERIAL_UCI, NULL, NULL, args, env))
        return -1;
    int status;
    while (waitpid(child, &status, 0) < 0)
        if (errno != EINTR)
            return -1;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
}

static int browser_save(const deneb_material_record_t *entry)
{
    char assignment[sizeof(DENEB_PROFILE_MATERIAL_KEY "=") + 36];
    if (deneb_print_profile_material_assignment(entry->guid, assignment, sizeof(assignment)) ||
        !browser_current(entry) || browser_uci("set", assignment))
        return -1;
    if (!browser_uci("commit", DENEB_PROFILE_CONFIG))
        return 0;
    browser_uci("revert", DENEB_PROFILE_MATERIAL_KEY);
    return -1;
}
#endif
