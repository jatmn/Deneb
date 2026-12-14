/* SPDX-License-Identifier: MPL-2.0 */
#include "material_browser.h"
#include "print_preview.h"
#include "sd_card.h"
#include <assert.h>
#include <errno.h>
#include <sys/file.h>
#include <sys/stat.h>

static const char id[] = "11111111-0000-0000-0000-000000000001";
static bool card_ready, card_current, change_on_close, maintenance, read_only;
static unsigned leases;
static size_t catalog_peak, fail_size;

void *__real_realloc(void *, size_t);
void *__wrap_realloc(void *old, size_t bytes)
{
    if (bytes == fail_size && fail_size) {
        fail_size = 0;
        return NULL;
    }
    if (bytes > catalog_peak)
        catalog_peak = bytes;
    return __real_realloc(old, bytes);
}

/* Inject an enumeration error only after a complete imported row. */
static bool fail_after_profile, fail_next_read;
struct dirent *__real_readdir(DIR *dir);
struct dirent *__wrap_readdir(DIR *dir)
{
    if (fail_next_read) {
        fail_next_read = false;
        errno = EIO;
        return NULL;
    }
    struct dirent *entry = __real_readdir(dir);
    if (fail_after_profile && entry && strstr(entry->d_name, id)) {
        fail_after_profile = false;
        fail_next_read = true;
    }
    return entry;
}

int deneb_sd_acquire_ready(deneb_sd_lease_t *lease)
{
    if (maintenance)
        return DENEB_SD_LEASE_UNAVAILABLE;
    if (read_only)
        return DENEB_SD_LEASE_READ_ONLY;
    if (!card_ready)
        return DENEB_SD_LEASE_ABSENT;
    lease->volume = open(".", O_RDONLY | O_DIRECTORY);
    assert(lease->volume >= 0);
    ++leases;
    return 0;
}

bool deneb_sd_lease_current(const deneb_sd_lease_t *lease)
{
    assert(leases && lease->volume >= 0);
    bool ok = card_current && access("card-lost", F_OK) != 0;
    if (change_on_close) card_current = false;
    return ok;
}

void deneb_sd_release(deneb_sd_lease_t *lease)
{
    assert(leases && !close(lease->volume));
    --leases;
    lease->volume = -1;
}

static bool browser_current(const deneb_material_record_t *entry)
{
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    bool stale;
    DIR *dir = browser_pin(entry, &lease, &stale);
    return dir && deneb_material_catalog_finish(dir, &lease);
}

static void add_material(const char *color)
{
    FILE *file = fopen("fixture.xml", "w");
    assert(file);
    fprintf(file, "<GUID>%s</GUID><version>1</version><name><brand>Sample</brand>"
                  "<material>PLA</material><color>%s</color></name>", id, color);
    assert(!fclose(file));
    char guid[64];
    int version;
    if (!card_ready) {
        assert(deneb_material_catalog_store_file("fixture.xml", "profiles", guid, sizeof(guid), &version) < 0);
        assert(!leases && access("profiles", F_OK) < 0 && errno == ENOENT);
        card_ready = true;
        /* A card change before publication leaves neither record nor staging file. */
        assert(deneb_material_catalog_store_file("fixture.xml", "profiles", guid, sizeof(guid), &version) < 0);
        assert(!leases && !rmdir("profiles"));
        card_current = true;
    }
    assert(!deneb_material_catalog_store_file("fixture.xml", "profiles", guid, sizeof(guid), &version));
    assert(!leases && !strcmp(guid, id) && version == 1);
}

static void catalog_row(const char *guid, int version, const char *brand)
{
    char path[100];
    snprintf(path, sizeof(path), "profiles/%s.json", guid);
    if (!brand) {
        assert(!unlink(path));
        return;
    }
    FILE *file = fopen(path, "w");
    assert(file);
    fprintf(file, "{\"guid\":\"%s\",\"version\":%d,\"brand\":\"%s\","
                  "\"type\":\"PETG\",\"color\":\"Blue\"}", guid, version, brand);
    assert(!fclose(file));
}

static void test_material_identity(void)
{
    const char *upper = "AAAAAAAA-0000-0000-0000-000000000001";
    const char *lower = "aaaaaaaa-0000-0000-0000-000000000001";
    const char *builtin = "506C9F0D-E3AA-4BD4-B2D2-23E2425B1AA9";
    const char stock[] = "[{\"guid\":\"" DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID "\",\"version\":47}]";
    assert(!mkdir("profiles", 0700));
    catalog_row(builtin, 99, "Other");
    catalog_row(upper, 4, "Old");
    catalog_row(lower, 7, "Sample");
    catalog_row(id, 5, "Invalid\200");
    char *response;
    size_t size;
    assert(!deneb_material_catalog_build_response(stock, "profiles", &response, &size));
    assert(!strcmp(response, "[{\"guid\":\"" DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID
        "\",\"version\":47},{\"guid\":\"aaaaaaaa-0000-0000-0000-000000000001\",\"version\":7}]"));
    assert(size == strlen(response));
    free(response);
    material_browser_t b = {0};
    browser_load(&b);
    assert(b.count == deneb_print_profile_material_choice_count() + 1);
    assert(!strcmp(b.entries[b.count-1].brand, "Sample") && browser_current(&b.entries[b.count-1]));
    deneb_material_record_t details;
    deneb_print_profile_material_details(upper, &details);
    assert(!strcmp(details.brand, "Sample") && !strcmp(details.type, "PETG"));
    deneb_print_profile_material_details(builtin, &details);
    assert(!strcmp(details.brand, "Generic") && !strcmp(details.type, "PLA"));
    /* Pending jobs name a material by type, never by its internal ID. */
    char name[64];
    deneb_print_profile_material_name_from_guid(upper, name, sizeof(name));
    assert(!strcmp(name, "PETG") && !leases);
    deneb_print_profile_material_name_from_guid(builtin, name, sizeof(name));
    assert(!strcmp(name, "PLA"));
    deneb_print_profile_material_name_from_guid(id, name, sizeof(name));
    assert(!strcmp(name, "Unknown") && !leases);
    change_on_close = true;
    deneb_print_profile_material_name_from_guid(upper, name, sizeof(name));
    assert(!strcmp(name, "Unknown") && !leases && !card_current);
    change_on_close = false;
    card_current = true;
    catalog_row(upper, 7, "Tie");
    assert(!browser_current(&b.entries[b.count-1]));
    browser_clear(&b);
    assert(!deneb_material_catalog_lookup(lower, &details) && !strcmp(details.brand, "Tie"));
    assert(!deneb_material_catalog_build_response("[]", "profiles", &response, &size));
    assert(!strncmp(response, "[{\"guid\"", 8) && strstr(response, upper) && !strstr(response, lower));
    free(response);
    catalog_row(lower, 0, NULL);
    catalog_row(upper, 0, NULL);
    catalog_row(builtin, 0, NULL);
    catalog_row(id, 0, NULL);
    assert(!rmdir("profiles"));
}

static void test_full_catalog(void)
{
    assert(!mkdir("profiles", 0700));
    char guid[64];
    for (unsigned i = 0; i < DENEB_MATERIAL_CARD_LIMIT; ++i) {
        snprintf(guid, sizeof(guid), "%08x-0000-0000-0000-000000000001", i);
        catalog_row(guid, 1, "Sample");
    }
    material_browser_t b = {0};
    /* Refuse the first allocation and a later growth after 32 imports. */
    for (unsigned n = 32; n <= 64; n += 32) {
        fail_size = (DENEB_PRINT_PROFILE_BUILTIN_COUNT + n) * sizeof(*b.entries);
        browser_load(&b);
        assert(!fail_size && b.low_memory && !b.limited && !b.unavailable && !leases);
        assert(b.entries == b.builtins && b.count == deneb_print_profile_material_choice_count());
        for (unsigned i = 0; i < b.count; ++i)
            assert(!strcmp(b.entries[i].guid, deneb_print_profile_material_choice(i)->guid));
    }
    catalog_peak = 0;
    browser_load(&b);
    assert(!b.low_memory && !b.limited && !b.unavailable && !leases);
    assert(b.count == deneb_print_profile_material_choice_count() + DENEB_MATERIAL_CARD_LIMIT);
    assert(catalog_peak == b.count * sizeof(*b.entries));
    printf("Full material catalog: %zu bytes requested, %zu bytes static browser\n",
           catalog_peak, sizeof(b));
    material_page_t brands = browser_page(&b);
    assert(brands.pages == 1 && brands.count == 2);
    b.filter[b.depth++] = brands.rows[1];
    material_page_t types = browser_page(&b);
    assert(types.pages == 1 && types.count == 1);
    b.filter[b.depth++] = types.rows[0];
    unsigned seen = 0;
    for (;;) {
        material_page_t colors = browser_page(&b);
        assert(colors.count && colors.count <= MATERIAL_PAGE_SIZE);
        for (unsigned i = 0; i < colors.count; ++i) {
            const deneb_material_record_t *record = &b.entries[colors.rows[i]];
            snprintf(guid, sizeof(guid), "%08x-0000-0000-0000-000000000001", seen++);
            assert(!strcmp(record->guid, guid));
            catalog_row(guid, 0, NULL);
        }
        if (++b.page[b.depth] == colors.pages)
            break;
    }
    assert(seen == DENEB_MATERIAL_CARD_LIMIT);
    browser_clear(&b);
    assert(!rmdir("profiles"));
}

static void test_catalog_guid_limit(void)
{
    char guid[65];
    memset(guid, 'a', 64);
    guid[64] = '\0';
    assert(!mkdir("profiles", 0700));
    catalog_row(guid, 2, "Too long");
    catalog_row(guid + 1, 1, "Fits");
    char *response, expected[100];
    size_t size;
    assert(!deneb_material_catalog_build_response("[]", "profiles", &response, &size));
    snprintf(expected, sizeof(expected), "[{\"guid\":\"%s\",\"version\":1}]", guid + 1);
    assert(size == strlen(expected) && !strcmp(response, expected));
    free(response);
    catalog_row(guid, 0, NULL);
    catalog_row(guid + 1, 0, NULL);
    assert(!rmdir("profiles"));
}

static void test_material_save(const deneb_material_record_t *entry)
{
    deneb_material_guid_t selected = DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID;
    FILE *file = fopen("uci", "wx");
    assert(file);
    fputs("#!/bin/sh\nset -eu\n"
          "[ \"$#\" = 5 ] && [ \"$1\" = -q ] && [ -d \"$3\" ] || exit 2\n"
          "printf '%s %s %s\\n' \"$2\" \"$4\" \"$5\" >> uci.log\n"
          "case \"$2:$4\" in\n"
          "  -P:set)\n"
          "    test ! -e \"$3/deneb\"\n"
          "    echo \"$3\" > last_dir\n"
          "    echo \"$5\" > \"$3/deneb\"\n"
          "    if [ -e stall-set ]; then exec /bin/sleep 20; fi ;;\n"
          "  -p:commit) test -s \"$3/deneb\"\n"
          "    if [ -f lose-card ]; then : > card-lost; fi\n"
          "    if [ -e stall-commit ]; then exec /bin/sleep 20; fi ;;\n"
          "  *) exit 2 ;;\n"
          "esac\n"
          "test ! -f \"fail-$4\"\n", file);
    assert(!fclose(file) && !chmod("uci", 0700));
    assert(!strcmp(browser_save_error_key(MATERIAL_UNAVAILABLE), "storage.unavailable"));
    assert(!strcmp(browser_save_error_key(MATERIAL_STALE), "material.changed"));
    assert(!strcmp(browser_save_error_key(-1), "settings.save_failed"));
    assert(!strcmp(browser_save_error_key(DENEB_SAVE_UNCONFIRMED), "settings.save_unconfirmed"));
    card_ready = false;
    assert(browser_save(entry, selected) == MATERIAL_UNAVAILABLE && !leases);
    card_ready = maintenance = true;
    assert(browser_save(entry, selected) == MATERIAL_UNAVAILABLE && !leases);
    maintenance = false;
    fail_after_profile = true;
    assert(browser_save(entry, selected) == MATERIAL_UNAVAILABLE && !leases && !fail_next_read);
    int writer = open("profiles", O_DIRECTORY | O_RDONLY);
    assert(writer >= 0 && !flock(writer, LOCK_EX | LOCK_NB));
    assert(browser_save(entry, selected) == MATERIAL_UNAVAILABLE && !leases && !close(writer));
    change_on_close = true;
    assert(browser_save(entry, selected) == MATERIAL_UNAVAILABLE && !leases);
    assert(access("uci.log", F_OK) < 0 && errno == ENOENT);
    change_on_close = false;
    card_current = true;
    assert(!strcmp(selected, DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID));
    file = fopen("lose-card", "wx");
    assert(file && !fclose(file));
    assert(browser_save(entry, selected) == MATERIAL_SAVED_CARD_LOST && !leases);
    assert(!strcmp(selected, entry->guid));
    assert(!unlink("lose-card") && !unlink("card-lost") && !unlink("last_dir") && !unlink("uci.log"));
    const char *failures[] = {"fail-set", "stall-set", "fail-commit", "stall-commit", NULL};
    snprintf(selected, sizeof(selected), "%s", DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID);
    for (size_t i = 0; i < sizeof(failures) / sizeof(*failures); ++i) {
        if (failures[i]) {
            file = fopen(failures[i], "wx");
            assert(file && !fclose(file));
        }
        alarm(5);
        int result = browser_save(entry, selected);
        if (failures[i]) {
            assert(result == (!strcmp(failures[i], "stall-commit") ? DENEB_SAVE_UNCONFIRMED : -1));
            assert(!strcmp(selected, DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID));
        } else {
            assert(!result && !strcmp(selected, entry->guid));
        }
        assert(!leases);
        alarm(0);
        file = fopen("last_dir", "r");
        char delta[128];
        assert(file && fgets(delta, sizeof(delta), file) && !fclose(file));
        delta[strcspn(delta, "\n")] = '\0';
        assert(*delta && access(delta, F_OK) < 0 && errno == ENOENT);
        assert(!unlink("last_dir"));
        file = fopen("uci.log", "r");
        assert(file);
        char actual[256] = {0}, expected[256];
        size_t n = fread(actual, 1, sizeof(actual), file);
        assert(n < sizeof(actual) && feof(file) && !fclose(file));
        snprintf(expected, sizeof(expected), "-P set deneb.system.material_guid=%s\n%s", id,
                 (!failures[i] || strstr(failures[i], "-commit")) ? "-p commit deneb\n" : "");
        assert(!strcmp(actual, expected));
        assert(!unlink("uci.log"));
        if (failures[i])
            assert(!unlink(failures[i]));
    }
    deneb_material_record_t invalid = *entry;
    invalid.guid[0] = '\'';
    char assignment[128];
    assert(deneb_print_profile_material_assignment(invalid.guid, assignment, sizeof(assignment)) < 0);
    assert(browser_save(&invalid, selected) == -1);
    catalog_row(id, 0, NULL);
    assert(browser_save(entry, selected) == MATERIAL_STALE && !leases);
    add_material("Red");
    assert(browser_save(entry, selected) == MATERIAL_STALE && !leases);
    assert(access("uci.log", F_OK) < 0 && errno == ENOENT);
    assert(!unlink("uci"));
}

int main(void)
{
    char directory[] = "/tmp/deneb-material-browser-XXXXXX";
    assert(mkdtemp(directory) && !chdir(directory));
    assert(!setenv("PATH", "/dev/null", 1));
    FILE *job = fopen("sample.gcode", "w");
    assert(job);
    fprintf(job, ";material_guid=%s\n;nozzle_size=0.6\n", id);
    assert(!fclose(job));
    print_preview_t preview;
    char proc[48];
    int fd = preview_open("sample.gcode", &preview, proc);
    assert(fd >= 0 && preview.mismatch && !strcmp(preview.required.material_guid, id));
    assert(preview_current("sample.gcode", &preview));
    assert(!rename("sample.gcode", "archive.ufp"));
    assert(!preview_current("archive.ufp", &preview));
    /* A different regular file can keep the path, size and requirements. */
    job = fopen("sample.gcode", "wx");
    assert(job);
    fprintf(job, ";material_guid=%s\n;nozzle_size=0.6\n", id);
    assert(!fclose(job));
    assert(!preview_current("sample.gcode", &preview));
    assert(!unlink("sample.gcode"));
    assert(!symlink("archive.ufp", "sample.gcode"));
    assert(!preview_current("sample.gcode", &preview));
    close(fd);
    assert(!unlink("sample.gcode") && !unlink("archive.ufp"));
    add_material("Blue");
    material_browser_t b = {0};
    deneb_material_record_t rejected;
    char *stock = NULL;
    size_t length;
    card_ready = false;
    browser_load(&b);
    assert(!b.unavailable && !leases && b.count == deneb_print_profile_material_choice_count());
    assert(deneb_material_catalog_lookup(id, &rejected));
    assert(!deneb_material_catalog_build_response("[]", "profiles", &stock, &length));
    assert(!strcmp(stock, "[]") && !leases);
    free(stock);
    stock = NULL;
    card_ready = maintenance = true;
    browser_load(&b);
    assert(b.unavailable && !leases && b.count == deneb_print_profile_material_choice_count());
    assert(deneb_material_catalog_build_response("[]", "profiles", &stock, &length) < 0);
    assert(!stock && !leases);
    maintenance = false;
    read_only = true;
    browser_load(&b);
    assert(b.unavailable && !leases && b.count == deneb_print_profile_material_choice_count());
    read_only = false;
    browser_load(&b);
    assert(!b.unavailable && !leases && b.count == deneb_print_profile_material_choice_count() + 1);
    change_on_close = true;
    browser_load(&b);
    assert(b.unavailable && !leases && b.count == deneb_print_profile_material_choice_count());
    card_current = true;
    assert(deneb_material_catalog_lookup(id, &rejected) && !leases);
    card_current = true;
    assert(deneb_material_catalog_build_response("[]", "profiles", &stock, &length) < 0);
    assert(!stock && !leases);
    change_on_close = false;
    card_current = true;
    fail_after_profile = true;
    browser_load(&b);
    assert(b.unavailable && !fail_after_profile && !fail_next_read && !leases && !b.limited);
    assert(b.count == deneb_print_profile_material_choice_count());
    fail_after_profile = true;
    assert(deneb_material_catalog_build_response("[{}]", "profiles", &stock, &length) < 0);
    assert(!stock && !fail_after_profile && !fail_next_read && !leases);
    browser_load(&b);
    assert(!b.unavailable && b.count == deneb_print_profile_material_choice_count() + 1);
    unsigned last = b.count - 1;
    assert(!strcmp(browser_row(&b, 0), "Generic"));
    assert(!browser_row(&b, 1));
    assert(!strcmp(browser_row(&b, last), "Sample"));
    b.filter[b.depth++] = last;
    assert(!browser_row(&b, 0) && !strcmp(browser_row(&b, last), "PLA"));
    b.filter[b.depth++] = last;
    assert(!browser_row(&b, 0) && !strcmp(browser_row(&b, last), "Blue"));
    assert(browser_current(&b.entries[last]));
    char command[256];
    assert(deneb_print_profile_material_assignment("bad'guid", command, sizeof(command)) < 0);
    assert(!deneb_print_profile_format_set_nozzle_command("0.4", command, sizeof(command)));
    assert(strstr(command, "deneb.system.nozzle_size"));
    char *response;
    size_t size;
    assert(!deneb_material_catalog_build_response("[{}]", "profiles", &response, &size));
    assert(strstr(response, id) && !strstr(response, "Blue"));
    free(response);
    test_material_save(&b.entries[last]);
    assert(!browser_current(&b.entries[last]));
    add_material("malformed\"value");
    browser_load(&b);
    assert(b.count == deneb_print_profile_material_choice_count());
    browser_clear(&b);
    char record[100];
    snprintf(record, sizeof(record), "profiles/%s.json", id);
    assert(!unlink(record));
    assert(!symlink("../fixture.xml", record));
    deneb_material_record_t item;
    assert(deneb_material_catalog_lookup(id, &item));
    assert(!unlink(record) && !rmdir("profiles") && !unlink("fixture.xml"));
    test_material_identity();
    test_full_catalog();
    test_catalog_guid_limit();
    assert(!chdir("/") && !rmdir(directory));
    return 0;
}
