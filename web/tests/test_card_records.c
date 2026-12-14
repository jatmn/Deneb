/* SPDX-License-Identifier: MPL-2.0 */
#include "material_catalog.h"
#include "print_history.h"
#include "sd_card.h"

#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Deliberately put the lease and the unmounted fallback on different paths. */
static bool ready, removed, swap_directory;
static int readers;
int deneb_sd_acquire_ready(deneb_sd_lease_t *lease)
{
    if (!ready)
        return -1;
    lease->volume = open("card", O_RDONLY | O_DIRECTORY);
    assert(lease->volume >= 0);
    ++readers;
    return 0;
}

void deneb_sd_release(deneb_sd_lease_t *lease)
{
    if (lease->volume >= 0) {
        assert(!close(lease->volume));
        lease->volume = -1;
        --readers;
    }
}

bool deneb_sd_lease_current(const deneb_sd_lease_t *lease)
{
    assert(lease->volume >= 0 && readers == 1);
    if (swap_directory) {
        assert(!rename("card/" DENEB_MATERIAL_CATALOG_NAME, "old"));
        assert(!mkdir("card/" DENEB_MATERIAL_CATALOG_NAME, 0700));
        swap_directory = false;
    }
    return !removed;
}

#define GUID "11111111-0000-0000-0000-000000000001"
#define RECORD "card/" DENEB_MATERIAL_CATALOG_NAME "/" GUID ".json"
#define HISTORY "card/" DENEB_HISTORY_NAME

static int save_profile(int version)
{
    FILE *file = fopen("upload", "w");
    assert(file);
    fprintf(file, "<GUID>" GUID "</GUID><version>%d</version>", version);
    assert(!fclose(file));
    char guid[64];
    int saved = 0;
    int rc = deneb_material_catalog_store_uploaded_file("upload", guid, sizeof(guid), &saved);
    assert(access("upload", F_OK) && !readers);
    assert(rc || (saved == version && !strcmp(guid, GUID)));
    return rc;
}

int main(void)
{
    char tmp[] = "/tmp/deneb-records-XXXXXX", out[1024];
    assert(mkdtemp(tmp) && !chdir(tmp));
    assert(!mkdir("card", 0700) && !mkdir("flash", 0700));
    deneb_print_history_entry_t entry = {.name = "first.gcode", .state = "finished"};
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, &entry));
    assert(save_profile(1));
    deneb_print_history_read_default_array_or_empty(out, sizeof(out));
    assert(!strcmp(out, "[]") && !readers);
    ready = true;
    assert(deneb_print_history_append_entry("other", &entry));
    assert(!deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, &entry));
    assert(!save_profile(1));
    entry.name = "next.gcode";
    removed = true;
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, &entry));
    assert(access(HISTORY ".tmp", F_OK) && save_profile(2));
    deneb_print_history_read_default_array_or_empty(out, sizeof(out));
    assert(!strcmp(out, "[]") && !readers);
    removed = false;
    deneb_print_history_read_default_array_or_empty(out, sizeof(out));
    assert(strstr(out, "first.gcode") && !strstr(out, "next.gcode"));
    FILE *file = fopen(RECORD, "r");
    assert(file && fgets(out, sizeof(out), file) && strstr(out, "\"version\":1"));
    assert(!fclose(file));
    assert(!deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, &entry));
    assert(!save_profile(2));
    swap_directory = true;
    assert(save_profile(3) && !swap_directory);
    assert(!rmdir("card/" DENEB_MATERIAL_CATALOG_NAME));
    assert(!rename("old", "card/" DENEB_MATERIAL_CATALOG_NAME));
    file = fopen(RECORD, "w");
    assert(file && fputs("foreign", file) >= 0 && !fclose(file));
    assert(save_profile(3));
    file = fopen(RECORD, "r");
    assert(file && fgets(out, sizeof(out), file) && !strcmp(out, "foreign") && !fclose(file));
    assert(!unlink(RECORD) && !rmdir("card/" DENEB_MATERIAL_CATALOG_NAME));
    assert(!symlink("../flash", "card/" DENEB_MATERIAL_CATALOG_NAME));
    assert(save_profile(3));
    assert(!unlink("card/" DENEB_MATERIAL_CATALOG_NAME));
    file = fopen(HISTORY, "w");
    assert(file && fputs("unrelated", file) >= 0 && !fclose(file));
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, &entry));
    file = fopen(HISTORY, "r");
    assert(file && fgets(out, sizeof(out), file) && !strcmp(out, "unrelated") && !fclose(file));
    assert(!unlink(HISTORY) && !mkfifo(HISTORY, 0600));
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, &entry));
    assert(!unlink(HISTORY) && !symlink("../flash/target", HISTORY));
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, &entry));
    assert(!unlink(HISTORY) && !readers);
    assert(!rmdir("card") && !rmdir("flash") && !chdir("/") && !rmdir(tmp));
    return 0;
}
