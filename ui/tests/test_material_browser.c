/* SPDX-License-Identifier: MPL-2.0 */
#include "material_browser.h"
#include "print_preview.h"
#include "sd_card.h"
#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <sys/file.h>
#include <sys/stat.h>

static const char id[] = "11111111-0000-0000-0000-000000000001";
static bool card_ready, card_current, change_on_close, maintenance, read_only;
static unsigned leases, lose_at; /* the check that finds the card gone */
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
    if (lose_at && !--lose_at) card_current = false;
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

static unsigned find_brand(const material_browser_t *b, const char *brand)
{
    unsigned i = 0;
    while (i < b->count && strcmp(b->entries[i].brand, brand))
        ++i;
    assert(i < b->count);
    return i;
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

static void clear_profiles(void)
{
    DIR *dir = opendir("profiles");
    assert(dir);
    struct dirent *entry;
    while ((entry = readdir(dir)))
        if (entry->d_name[0] != '.')
            assert(!unlinkat(dirfd(dir), entry->d_name, 0));
    assert(!closedir(dir) && !rmdir("profiles"));
}

static void test_material_identity(void)
{
    const char *upper = "AAAAAAAA-0000-0000-0000-000000000001";
    const char *lower = "aaaaaaaa-0000-0000-0000-000000000001";
    const char *builtin = "506C9F0D-E3AA-4BD4-B2D2-23E2425B1AA9";
    const deneb_material_identity_t stock = {DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID, 47};
    assert(!mkdir("profiles", 0700));
    catalog_row(builtin, 99, "Other");
    catalog_row(upper, 4, "Old");
    catalog_row(lower, 7, "Sample");
    catalog_row(id, 5, "Invalid\200");
    char *response;
    size_t size;
    assert(!deneb_material_catalog_build_response(&stock, 1, "profiles", &response, &size));
    /* A newer built-in one from Cura, once and with the version Cura sent */
    assert(!strcmp(response, "[{\"guid\":\"" DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID
        "\",\"version\":99},{\"guid\":\"aaaaaaaa-0000-0000-0000-000000000001\",\"version\":7}]"));
    assert(size == strlen(response));
    free(response);
    material_browser_t b = {0};
    browser_load(&b);
    assert(b.count == deneb_print_profile_material_choice_count() + 1);
    unsigned sample = find_brand(&b, "Sample");
    assert(browser_current(&b.entries[sample]));
    deneb_material_record_t details;
    deneb_print_profile_material_details(upper, &details);
    assert(!strcmp(details.brand, "Sample") && !strcmp(details.type, "PETG"));
    deneb_print_profile_material_details(builtin, &details);
    assert(!strcmp(details.brand, "Generic") && !strcmp(details.type, "PLA"));
    /* The question after a load has to tell two profiles of one type apart. */
    char name[DENEB_PRINT_PROFILE_FULL_NAME];
    assert(!deneb_print_profile_material_full_name(upper, name, sizeof(name)));
    assert(!strcmp(name, "Sample PETG Blue"));
    assert(!deneb_print_profile_material_full_name(builtin, name, sizeof(name)));
    assert(!strcmp(name, "Generic PLA"));
    assert(deneb_print_profile_material_full_name(id, name, sizeof(name)) < 0 && !*name);
    /* Pending jobs name a material by type, never by its internal ID. */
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
    assert(!browser_current(&b.entries[sample]));
    browser_clear(&b);
    assert(!deneb_material_catalog_lookup(lower, &details) && !strcmp(details.brand, "Tie"));
    assert(!deneb_material_catalog_build_response(NULL, 0, "profiles", &response, &size));
    assert(!strncmp(response, "[{\"guid\"", 8) && strstr(response, upper) && !strstr(response, lower));
    free(response);
    catalog_row(lower, 0, NULL);
    catalog_row(upper, 0, NULL);
    catalog_row(builtin, 0, NULL);
    catalog_row(id, 0, NULL);
    assert(!rmdir("profiles"));
}

/* The page that heats asks for this again and again. "Not now" must not look
 * like "not known", or an imported material gets the general value. */
static void test_print_temperature(void)
{
    const char *imported = "aaaaaaaa-0000-0000-0000-000000000001";
    assert(!mkdir("profiles", 0700));
    catalog_row(imported, 1, "Sample");
    assert(!deneb_print_profile_material_print_temp(imported)); /* from before it was kept */
    deneb_material_record_t record = {.brand="Sample", .type="ABS", .color="Red", .version=2, .print_temp_c=245};
    snprintf(record.guid, sizeof(record.guid), "%s", imported);
    assert(!deneb_material_catalog_store_record(&record, "profiles"));
    assert(deneb_print_profile_material_print_temp(imported) == 245);
    assert(deneb_print_profile_material_print_temp("3EE70A86-77D8-4B87-8005-E4A1BC57D2CE") == 210);
    /* Set Material compares both kinds to keep the hotter one recorded. */
    material_browser_t b = {0};
    browser_load(&b);
    assert(browser_print_temp(&b, "AAAAAAAA-0000-0000-0000-000000000001") == 245);
    assert(browser_print_temp(&b, "3EE70A86-77D8-4B87-8005-E4A1BC57D2CE") == 210);
    assert(browser_print_temp(&b, id) == INT_MAX && !leases);
    browser_clear(&b);
    int writer = open("profiles", O_DIRECTORY | O_RDONLY);
    assert(writer >= 0 && !flock(writer, LOCK_EX | LOCK_NB));
    assert(deneb_print_profile_material_print_temp(imported) == -1 && !close(writer));
    change_on_close = true;
    assert(deneb_print_profile_material_print_temp(imported) == -1);
    change_on_close = false;
    card_current = true;
    catalog_row(imported, 0, NULL);
    assert(!deneb_print_profile_material_print_temp(imported) && !leases);
    card_ready = false;
    assert(deneb_print_profile_material_print_temp(imported) <= 0 && !leases);
    card_ready = true;
    assert(!rmdir("profiles"));
}

/* Cura can send a newer version of a built-in material, and USB can bring any.
 * Change Material and Set Material have to use the same temperature then. */
static const char black[] = "3ee70a86-77d8-4b87-8005-e4a1bc57d2ce";
static void expect_builtin_temp(int expected)
{
    material_browser_t b = {0};
    browser_load(&b);
    int change = deneb_print_profile_material_print_temp(black), set = browser_print_temp(&b, black);
    if (change != expected || set != expected)
        fprintf(stderr, "%d and %d, expected %d\n", change, set, expected);
    assert(change == expected && set == expected && !leases);
    /* Its names stay, and it stays one material. */
    assert(b.count == deneb_print_profile_material_choice_count());
    for (unsigned i = 0; i < b.count; ++i) {
        const deneb_print_profile_material_choice_t *choice =
            deneb_print_profile_builtin_from_guid(b.entries[i].guid);
        assert(!strcmp(b.entries[i].brand, choice->brand) && !strcmp(b.entries[i].color, choice->color));
        assert(!strcmp(choice->guid, black) || b.entries[i].print_temp_c == choice->print_temp_c);
    }
    browser_clear(&b);
}

static void save_builtin(const char *guid, int version, int temperature)
{
    deneb_material_record_t record = {.brand="Other", .type="ABS", .color="Red", .version=version,
                                      .print_temp_c=temperature};
    snprintf(record.guid, sizeof(record.guid), "%s", guid);
    assert(!deneb_material_catalog_store_record(&record, "profiles"));
}

static void test_newer_builtin(void)
{
    const deneb_print_profile_material_choice_t *choice = deneb_print_profile_builtin_from_guid(black);
    char upper[37], path[64];
    for (size_t i = 0; i < sizeof(upper); ++i)
        upper[i] = (char)toupper((unsigned char)black[i]);
    snprintf(path, sizeof(path), "profiles/%s.json", black);
    assert(choice->print_temp_c == 210);
    expect_builtin_temp(210); /* no profiles at all */

    /* As Cura uploads it and as USB imports it, also for 1.75 mm filament */
    for (int usb = 0; usb < 2; ++usb) {
        for (int thin = 0; thin < 2; ++thin) {
            FILE *file = fopen("fixture.xml", "w+");
            assert(file && fprintf(file, "<fdmmaterial><GUID>%s</GUID><version>%d</version><brand>Other</brand>"
                "<material>PLA</material><color>Black</color><diameter>%s</diameter>"
                "<setting key=\"print temperature\">225</setting></fdmmaterial>",
                usb ? upper : black, choice->version + 1, thin ? "1.75" : "2.85") > 0);
            assert(!fflush(file) && !fseek(file, 0, SEEK_SET));
            deneb_material_record_t record;
            char guid[64];
            int version;
            if (!usb)
                assert(!deneb_material_catalog_store_file("fixture.xml", "profiles", guid, sizeof(guid), &version));
            else if (thin)
                assert(deneb_material_catalog_parse_record_fd(fileno(file), &record));
            else
                assert(!deneb_material_catalog_parse_record_fd(fileno(file), &record) &&
                       !deneb_material_catalog_store_record(&record, "profiles"));
            assert(!fclose(file));
            expect_builtin_temp(thin ? 210 : 225);
            if (!usb || !thin)
                clear_profiles();
        }
    }
    assert(!mkdir("profiles", 0700));

    static const struct { int newer, temperature, expected; } cases[] = {
        {-1, 225, 210}, {0, 225, 210}, {1, 0, 210}, {1, 195, 195}, {9, 230, 230},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        save_builtin(black, choice->version + cases[i].newer, cases[i].temperature);
        expect_builtin_temp(cases[i].expected);
        assert(!unlink(path));
    }

    /* Two spellings of one GUID: the newest record counts, whatever it knows. */
    catalog_row(upper, choice->version + 2, "Other");
    FILE *file = fopen(path, "w");
    assert(file && fprintf(file, "{\"guid\":\"%s\",\"version\":%d,\"brand\":\"Other\",\"type\":\"PLA\","
                           "\"color\":\"Black\",\"print_temp\":225}", black, choice->version + 1) > 0 && !fclose(file));
    expect_builtin_temp(210);
    catalog_row(upper, choice->version + 1, "Other"); /* a tie goes to the same one on both pages */
    expect_builtin_temp(210);
    catalog_row(upper, choice->version, "Other");
    expect_builtin_temp(225);
    catalog_row(upper, 0, NULL);
    expect_builtin_temp(225);

    /* A card that cannot be read now, without another try later */
    int writer = open("profiles", O_DIRECTORY | O_RDONLY);
    assert(writer >= 0 && !flock(writer, LOCK_EX | LOCK_NB));
    assert(deneb_print_profile_material_print_temp(black) == 210 && !leases && !close(writer));
    bool *states[] = {&maintenance, &read_only, &card_ready};
    for (size_t i = 0; i < sizeof(states) / sizeof(states[0]); ++i) {
        *states[i] = !*states[i];
        expect_builtin_temp(210);
        *states[i] = !*states[i];
    }
    fail_next_read = true;
    assert(deneb_print_profile_material_print_temp(black) == 210 && !fail_next_read && !leases);
    for (unsigned check = 1; check <= 3; ++check) {
        lose_at = check;
        assert(deneb_print_profile_material_print_temp(black) == 210 && !card_current && !leases);
        card_current = true;
    }
    file = fopen(path, "w");
    assert(file && fputs("{\"guid\"", file) >= 0 && !fclose(file));
    expect_builtin_temp(210);
    clear_profiles();
    assert(!unlink("fixture.xml"));
}

static const char *const generic_types[] = {
    "ABS", "CPE", "CPE+", "Nylon", "PC", "PETG", "PLA", "PP", "Tough PLA", "TPU 95A",
};

static void expect_builtin_order(const material_browser_t *b)
{
    assert(b->count == deneb_print_profile_material_choice_count());
    for (unsigned i = 0; i < b->count; ++i) {
        const deneb_material_record_t *entry = &b->entries[i];
        const deneb_print_profile_material_choice_t *choice = deneb_print_profile_builtin_from_guid(entry->guid);
        assert(!i || compare_material(entry - 1, entry) < 0);
        assert(choice && !strcmp(entry->brand, choice->brand) && !strcmp(entry->type, choice->type) &&
               !strcmp(entry->color, choice->color));
    }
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
        assert(b.entries == b.builtins);
        expect_builtin_order(&b);
    }
    catalog_peak = 0;
    browser_load(&b);
    assert(!b.low_memory && !b.limited && !b.unavailable && !leases);
    assert(b.count == deneb_print_profile_material_choice_count() + DENEB_MATERIAL_CARD_LIMIT);
    assert(catalog_peak == b.count * sizeof(*b.entries));
    printf("Full material catalog: %zu bytes requested, %zu bytes static browser\n",
           catalog_peak, sizeof(b));
    material_page_t brands = browser_page(&b);
    assert(brands.pages == 1 && brands.count == 3);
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
    assert(!deneb_material_catalog_build_response(NULL, 0, "profiles", &response, &size));
    snprintf(expected, sizeof(expected), "[{\"guid\":\"%s\",\"version\":1}]", guid + 1);
    assert(size == strlen(expected) && !strcmp(response, expected));
    free(response);
    catalog_row(guid, 0, NULL);
    catalog_row(guid + 1, 0, NULL);
    assert(!rmdir("profiles"));
}

static void use_path(bool here)
{
    char directory[512];
    assert(getcwd(directory, sizeof(directory)) && !setenv("PATH", here ? directory : "/dev/null", 1));
}

static void hold(const char *name, const char *guid)
{
    FILE *file = fopen(name, "w");
    assert(file && fputs(guid, file) >= 0 && !fclose(file));
}

static void test_material_save(const material_browser_t *b, const deneb_material_record_t *entry)
{
    deneb_material_guid_t selected = DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID;
    FILE *file = fopen("uci", "wx");
    assert(file);
    fputs("#!/bin/sh\nset -eu\n"
          "if [ \"$2\" = show ]; then\n"
          "    if [ -e stall-show ]; then exec /bin/sleep 20; fi\n"
          "    test ! -e unreadable; echo \"$3=system\"\n"
          "    if [ -e long-show ]; then head -c 100000 /dev/zero || :; fi\n"
          "    exit 0\n"
          "fi\n"
          "[ \"$#\" = 5 ] && [ \"$1\" = -q ] && [ -d \"$3\" ] || exit 2\n"
          "printf '%s %s %s\\n' \"$2\" \"$4\" \"$5\" >> uci.log\n"
          "case \"$2:$4\" in\n"
          "  -P:set)\n"
          "    case \"$5\" in *.material_guid=*) test ! -e \"$3/deneb\" ;; esac\n"
          "    echo \"$3\" > last_dir\n"
          "    echo \"$5\" >> \"$3/deneb\"\n"
          "    if [ -e stall-set ]; then exec /bin/sleep 20; fi ;;\n"
          "  -p:commit) test -s \"$3/deneb\"\n"
          "    if [ -f lose-card ]; then : > card-lost; fi\n"
          "    if [ -e stall-commit ]; then exec /bin/sleep 20; fi ;;\n"
          "  *) exit 2 ;;\n"
          "esac\n"
          "test ! -f \"fail-$4\"\n", file);
    assert(!fclose(file) && !chmod("uci", 0700));
    use_path(true);
    assert(!strcmp(browser_save_error_key(MATERIAL_UNAVAILABLE), "storage.unavailable"));
    assert(!strcmp(browser_save_error_key(MATERIAL_STALE), "material.changed"));
    assert(!strcmp(browser_save_error_key(-1), "settings.save_failed"));
    assert(!strcmp(browser_save_error_key(DENEB_SAVE_UNCONFIRMED), "settings.save_unconfirmed"));
    card_ready = false;
    assert(browser_save(b, entry, selected, false) == MATERIAL_UNAVAILABLE && !leases);
    card_ready = maintenance = true;
    assert(browser_save(b, entry, selected, false) == MATERIAL_UNAVAILABLE && !leases);
    maintenance = false;
    fail_after_profile = true;
    assert(browser_save(b, entry, selected, false) == MATERIAL_UNAVAILABLE && !leases && !fail_next_read);
    int writer = open("profiles", O_DIRECTORY | O_RDONLY);
    assert(writer >= 0 && !flock(writer, LOCK_EX | LOCK_NB));
    assert(browser_save(b, entry, selected, false) == MATERIAL_UNAVAILABLE && !leases && !close(writer));
    change_on_close = true;
    assert(browser_save(b, entry, selected, false) == MATERIAL_UNAVAILABLE && !leases);
    assert(access("uci.log", F_OK) < 0 && errno == ENOENT);
    change_on_close = false;
    card_current = true;
    assert(!strcmp(selected, DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID));
    /* What the nozzle holds is not known without the settings. */
    hold("unreadable", "");
    assert(browser_save(b, entry, selected, false) == -1 && !leases && !unlink("unreadable"));
    hold("stall-show", "");
    alarm(5);
    assert(browser_save(b, entry, selected, false) == -1 && !leases && !unlink("stall-show"));
    /* More than a pipe holds must not count as a complete answer. */
    hold("long-show", "");
    assert(browser_save(b, entry, selected, false) == -1 && !leases && !unlink("long-show"));
    alarm(0);
    /* The page still shows another selection than the stored one. */
    snprintf(selected, sizeof(selected), "%s", deneb_print_profile_material_choice(3)->guid);
    assert(browser_save(b, entry, selected, false) == MATERIAL_STALE && !leases);
    assert(access("uci.log", F_OK) < 0 && errno == ENOENT);
    snprintf(selected, sizeof(selected), "%s", DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID);
    file = fopen("lose-card", "wx");
    assert(file && !fclose(file));
    assert(browser_save(b, entry, selected, false) == MATERIAL_SAVED_CARD_LOST && !leases);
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
        int result = browser_save(b, entry, selected, false);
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
        /* The old selection stays known as the material in the nozzle. */
        snprintf(expected, sizeof(expected), "-P set deneb.system.material_guid=%s\n%s", id,
                 (!failures[i] || strstr(failures[i], "-commit")) ?
                     "-P set deneb.system.nozzle_material_guid="
                     DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID "\n-p commit deneb\n" : "");
        assert(!strcmp(actual, expected));
        assert(!unlink("uci.log"));
        if (failures[i])
            assert(!unlink(failures[i]));
    }
    deneb_material_record_t invalid = *entry;
    invalid.guid[0] = '\'';
    char assignment[128];
    assert(deneb_print_profile_material_assignment(invalid.guid, assignment, sizeof(assignment)) < 0);
    assert(browser_save(b, &invalid, selected, false) == -1);
    catalog_row(id, 0, NULL);
    assert(browser_save(b, entry, selected, false) == MATERIAL_STALE && !leases);
    add_material("Red");
    assert(browser_save(b, entry, selected, false) == MATERIAL_STALE && !leases);
    assert(access("uci.log", F_OK) < 0 && errno == ENOENT);
    assert(!unlink("uci"));
    use_path(false);
}

/* Browser fixtures: GUID n carries the given names, or identity only. */
static void label_row(unsigned n, const char *brand, const char *type, const char *color)
{
    char path[100];
    snprintf(path, sizeof(path), "profiles/%08x-0000-0000-0000-00000000000b.json", n);
    FILE *file = fopen(path, "w");
    assert(file);
    if (brand)
        fprintf(file, "{\"guid\":\"%08x-0000-0000-0000-00000000000b\",\"version\":1,\"brand\":\"%s\","
                      "\"type\":\"%s\",\"color\":\"%s\"}", n, brand, type, color);
    else
        fprintf(file, "{\"guid\":\"%08x-0000-0000-0000-00000000000b\",\"version\":1}", n);
    assert(!fclose(file));
}

/* Every row at the current level, across all pages. A row is never blank,
 * a page never exceeds its bound and rows keep the catalog order. */
enum { MAX_ROWS = 64 };
static unsigned list_rows(material_browser_t *b, const char **text, unsigned *index)
{
    unsigned n = 0;
    material_page_t page;
    b->page[b->depth] = 0;
    do {
        page = browser_page(b);
        assert(page.count <= MATERIAL_PAGE_SIZE);
        assert(page.count == MATERIAL_PAGE_SIZE || b->page[b->depth] + 1 >= page.pages);
        for (unsigned i = 0; i < page.count; ++i) {
            const char *row = browser_row(b, page.rows[i]);
            assert(n < MAX_ROWS && row && *row && (!n || page.rows[i] > index[n - 1]));
            index[n] = page.rows[i];
            text[n++] = row;
        }
    } while (++b->page[b->depth] < page.pages);
    b->page[b->depth] = 0;
    return n;
}

static void expect_rows(material_browser_t *b, const char *const *expected, unsigned count)
{
    const char *text[MAX_ROWS];
    unsigned index[MAX_ROWS];
    unsigned n = list_rows(b, text, index);
    if (n != count)
        fprintf(stderr, "level %u: %u rows, expected %u\n", b->depth, n, count);
    assert(n == count);
    for (unsigned i = 0; i < n; ++i) {
        if (strcmp(text[i], expected[i]))
            fprintf(stderr, "level %u row %u: %s, expected %s\n", b->depth, i, text[i], expected[i]);
        assert(!strcmp(text[i], expected[i]));
    }
}

/* Open a brand or type row; return the index of a color row. */
static unsigned open_row(material_browser_t *b, const char *name, unsigned occurrence)
{
    const char *text[MAX_ROWS];
    unsigned index[MAX_ROWS];
    unsigned n = list_rows(b, text, index);
    for (unsigned i = 0; i < n; ++i) {
        if (strcmp(text[i], name) || occurrence--)
            continue;
        if (b->depth == 2)
            return index[i];
        b->filter[b->depth++] = index[i];
        b->page[b->depth] = 0;
        return index[i];
    }
    assert(!"row not found");
    return 0;
}

static void up_to_brands(material_browser_t *b)
{
    b->depth = 0;
    memset(b->page, 0, sizeof(b->page));
}

/* Brands, then types, then colors, each alphabetical without regard to
 * case. Different spellings stay separate rows; identical names stay
 * together, ordered by GUID. The choice is saved through Set Material. */
static void test_grouping_and_order(void)
{
    assert(!mkdir("profiles", 0700));
    label_row(0, "zeta", "PLA", "Red");
    label_row(1, "Acme", "petg", "blue");
    label_row(2, "Acme", "PETG", "Blue");
    label_row(3, "acme", "PLA", "Black");
    label_row(4, "Acme", "ABS", "white");
    label_row(5, "Acme", "ABS", "Black");
    label_row(6, "Beta", "PLA", "Green");
    label_row(7, "Acme", "PETG", "Blue");
    label_row(8, "Acme", "ABS", "black");
    material_browser_t b = {0};
    browser_load(&b);
    assert(!b.unavailable && !b.limited && !b.low_memory && !leases);
    assert(b.count == deneb_print_profile_material_choice_count() + 9);
    for (unsigned i = 1; i < b.count; ++i)
        assert(compare_material(&b.entries[i - 1], &b.entries[i]) < 0);
    static const char *const brands[] = {"Acme", "acme", "Beta", "Generic", "Ultimaker", "zeta"};
    expect_rows(&b, brands, 6);
    /* UltiMaker's own materials, each color a row of its own */
    open_row(&b, "Ultimaker", 0);
    static const char *const maker_types[] = {
        "ABS", "CPE", "CPE+", "Nylon", "PC", "PETG", "PLA", "PP", "Tough PLA", "TPU 95A"};
    expect_rows(&b, maker_types, 10);
    open_row(&b, "PLA", 0);
    static const char *const maker_colors[] = {
        "Black", "Blue", "Generic", "Green", "Magenta", "Orange", "Pearl-White", "Red",
        "Silver Metallic", "Transparent", "White", "Yellow"};
    expect_rows(&b, maker_colors, 12);
    unsigned black = open_row(&b, "Black", 0);
    assert(!strcmp(b.entries[black].guid, "3ee70a86-77d8-4b87-8005-e4a1bc57d2ce"));
    up_to_brands(&b);
    open_row(&b, "Generic", 0);
    expect_rows(&b, generic_types, sizeof(generic_types) / sizeof(*generic_types));
    open_row(&b, "Tough PLA", 0);
    static const char *const generic_color[] = {"Generic"};
    expect_rows(&b, generic_color, 1);
    up_to_brands(&b);
    open_row(&b, "Acme", 0);
    static const char *const acme_types[] = {"ABS", "PETG", "petg"};
    expect_rows(&b, acme_types, 3);
    open_row(&b, "ABS", 0);
    static const char *const abs_colors[] = {"Black", "black", "white"};
    expect_rows(&b, abs_colors, 3);
    up_to_brands(&b);
    open_row(&b, "Acme", 0);
    open_row(&b, "PETG", 0);
    static const char *const petg_colors[] = {"Blue", "Blue"};
    expect_rows(&b, petg_colors, 2);
    unsigned first = open_row(&b, "Blue", 0), second = open_row(&b, "Blue", 1);
    assert(!strcmp(b.entries[first].guid, "00000002-0000-0000-0000-00000000000b"));
    assert(!strcmp(b.entries[second].guid, "00000007-0000-0000-0000-00000000000b"));
    up_to_brands(&b);
    open_row(&b, "acme", 0);
    static const char *const lower_types[] = {"PLA"};
    expect_rows(&b, lower_types, 1);

    /* Save the second identical Blue through the existing selection path. */
    FILE *file = fopen("uci", "wx");
    assert(file);
    fputs("#!/bin/sh\nset -eu\n"
          "if [ \"$2\" = show ]; then\n"
          "  echo \"$3=system\"\n"
          "  echo \"$3.material_guid='$(/bin/cat selected)'\"\n"
          "  [ ! -s held ] || echo \"$3.nozzle_material_guid='$(/bin/cat held)'\"\n"
          "  exit\nfi\n"
          "printf '%s %s %s\\n' \"$2\" \"$4\" \"$5\" >> uci.log\n"
          "case \"$2:$4\" in\n"
          "  -P:set) echo \"$5\" >> \"$3/deneb\" ;;\n"
          "  -p:commit) test -s \"$3/deneb\" ;;\n"
          "  *) exit 2 ;;\n"
          "esac\n", file);
    assert(!fclose(file) && !chmod("uci", 0700));
    deneb_material_guid_t selected = DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID;
    use_path(true);
    hold("selected", selected);
    assert(!browser_save(&b, &b.entries[second], selected, false) && !leases);
    assert(!strcmp(selected, b.entries[second].guid));
    hold("selected", selected);
    file = fopen("uci.log", "r");
    char actual[256] = {0};
    assert(file && fread(actual, 1, sizeof(actual) - 1, file) && !fclose(file));
    assert(!strcmp(actual, "-P set deneb.system.material_guid=00000007-0000-0000-0000-00000000000b\n"
                           "-P set deneb.system.nozzle_material_guid="
                           DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID "\n"
                           "-p commit deneb\n"));
    assert(!unlink("uci.log"));
    /* Nothing was loaded since, so each of the two can be in the nozzle. The
     * second one is imported. Its temperature is not known, so it stays. */
    hold("held", DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID);
    /* A built-in needs no card and is saved the same way. */
    up_to_brands(&b);
    open_row(&b, "Generic", 0);
    open_row(&b, "ABS", 0);
    unsigned builtin = open_row(&b, "Generic", 0);
    assert(!browser_save(&b, &b.entries[builtin], selected, false) && !leases);
    assert(!strcmp(selected, deneb_print_profile_material_choice(3)->guid));
    file = fopen("uci.log", "r");
    memset(actual, 0, sizeof(actual));
    assert(file && fread(actual, 1, sizeof(actual) - 1, file) && !fclose(file));
    char record[96];
    snprintf(record, sizeof(record), "-P set deneb.system.nozzle_material_guid=%s\n",
             b.entries[second].guid);
    assert(strstr(actual, record));
    /* Whatever is selected after that, it stays recorded. */
    hold("held", b.entries[second].guid);
    for (int i = 0; i < 2; ++i) {
        const deneb_material_record_t *next = &b.entries[i ? first : builtin];
        snprintf(selected, sizeof(selected), "%s", deneb_print_profile_material_choice(i ? 3 : 0)->guid);
        hold("selected", selected);
        assert(!unlink("uci.log") && !browser_save(&b, next, selected, false) && !leases);
        file = fopen("uci.log", "r");
        memset(actual, 0, sizeof(actual));
        assert(file && fread(actual, 1, sizeof(actual) - 1, file) && !fclose(file));
        assert(strstr(actual, next->guid) && !strstr(actual, "nozzle_material_guid"));
    }
    /* The built-in one is hotter than the one recorded. */
    snprintf(selected, sizeof(selected), "%s", b.entries[builtin].guid);
    hold("selected", selected);
    hold("held", DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID);
    assert(!unlink("uci.log") && !browser_save(&b, &b.entries[second], selected, false) && !leases);
    file = fopen("uci.log", "r");
    memset(actual, 0, sizeof(actual));
    assert(file && fread(actual, 1, sizeof(actual) - 1, file) && !fclose(file));
    char hotter[96];
    snprintf(hotter, sizeof(hotter), "-P set deneb.system.nozzle_material_guid=%s\n",
             b.entries[builtin].guid);
    assert(strstr(actual, hotter));
    /* The person says that this one is in the nozzle. Nothing older may stay
     * recorded. */
    hold("selected", selected);
    assert(!unlink("uci.log") && !browser_save(&b, &b.entries[second], selected, true) && !leases);
    file = fopen("uci.log", "r");
    memset(actual, 0, sizeof(actual));
    assert(file && fread(actual, 1, sizeof(actual) - 1, file) && !fclose(file));
    assert(!strcmp(actual, "-P set deneb.system.material_guid=00000007-0000-0000-0000-00000000000b\n"
                           "-P set deneb.system.nozzle_material_guid=\n"
                           "-p commit deneb\n"));
    assert(!unlink("uci.log") && !truncate("held", 0));
    hold("selected", selected);
    assert(!browser_save(&b, &b.entries[builtin], selected, true) && !leases);
    file = fopen("uci.log", "r");
    memset(actual, 0, sizeof(actual));
    assert(file && fread(actual, 1, sizeof(actual) - 1, file) && !fclose(file));
    assert(strstr(actual, "deneb.system.material_guid=") && !strstr(actual, "nozzle_material_guid"));
    use_path(false);
    assert(!unlink("held") && !unlink("selected"));
    assert(!unlink("uci.log") && !unlink("uci"));
    browser_clear(&b);
    clear_profiles();
}

/* A profile without a brand, type or color name is stored by identity
 * only. It never makes a blank row or splits a group, and a newer
 * identity-only version hides the older named one. */
static void test_incomplete_names(void)
{
    assert(!mkdir("profiles", 0700));
    label_row(0, "Acme", "PLA", "Red");
    static const char *const fixtures[] = {
        "<brand>Acme</brand><material>PLA</material>",
        "<brand></brand><material>PLA</material><color>Blue</color>",
        "<brand>Acme</brand><material>PLA</material><color>   </color>",
        "<brand>Acme</brand><material></material><color>Blue</color>",
    };
    for (unsigned i = 0; i < sizeof(fixtures) / sizeof(*fixtures); ++i) {
        FILE *file = fopen("fixture.xml", "w");
        assert(file);
        fprintf(file, "<GUID>%08x-0000-0000-0000-00000000000c</GUID><version>1</version>"
                      "<name>%s</name>", i, fixtures[i]);
        assert(!fclose(file));
        char guid[64], path[100], data[128] = {0}, expected[128];
        int version;
        assert(!deneb_material_catalog_store_file("fixture.xml", "profiles", guid, sizeof(guid), &version));
        snprintf(path, sizeof(path), "profiles/%s.json", guid);
        file = fopen(path, "r");
        assert(file && fread(data, 1, sizeof(data) - 1, file) && !fclose(file));
        snprintf(expected, sizeof(expected), "{\"guid\":\"%s\",\"version\":1}", guid);
        assert(!strcmp(data, expected) && !leases);
        /* The installed USB import parses in a child and stores the record. */
        file = fopen("fixture.xml", "w");
        assert(file);
        fprintf(file, "<GUID>%08x-0000-0000-0000-00000000000d</GUID><version>1</version>"
                      "<name>%s</name>", i, fixtures[i]);
        assert(!fclose(file));
        int fd = open("fixture.xml", O_RDONLY);
        deneb_material_record_t record;
        assert(fd >= 0 && !deneb_material_catalog_parse_record_fd(fd, &record) && !close(fd));
        assert(!record.brand[0] && !record.type[0] && !record.color[0]);
        assert(!deneb_material_catalog_store_record(&record, "profiles") && !leases);
        snprintf(path, sizeof(path), "profiles/%s.json", record.guid);
        memset(data, 0, sizeof(data));
        file = fopen(path, "r");
        assert(file && fread(data, 1, sizeof(data) - 1, file) && !fclose(file));
        snprintf(expected, sizeof(expected), "{\"guid\":\"%s\",\"version\":1}", record.guid);
        assert(!strcmp(data, expected));
    }
    assert(!unlink("fixture.xml"));
    /* The same GUID in another case: version 2 has no names. */
    label_row(0xaa, "Acme", "PLA", "Blue");
    FILE *file = fopen("profiles/000000AA-0000-0000-0000-00000000000B.json", "w");
    assert(file);
    fputs("{\"guid\":\"000000AA-0000-0000-0000-00000000000B\",\"version\":2}", file);
    assert(!fclose(file));
    material_browser_t b = {0};
    browser_load(&b);
    assert(!b.unavailable && !b.limited && !leases);
    assert(b.count == deneb_print_profile_material_choice_count() + 1);
    static const char *const brands[] = {"Acme", "Generic", "Ultimaker"};
    expect_rows(&b, brands, 3);
    open_row(&b, "Acme", 0);
    static const char *const types[] = {"PLA"};
    expect_rows(&b, types, 1);
    open_row(&b, "PLA", 0);
    static const char *const colors[] = {"Red"};
    expect_rows(&b, colors, 1);
    browser_clear(&b);
    clear_profiles();
}

/* Many brands page at every level, and the card limit stays bounded. */
static void test_many_profiles(void)
{
    assert(!mkdir("profiles", 0700));
    char brand[16], color[16];
    for (unsigned i = 0; i < 40 * 3; ++i) {
        snprintf(brand, sizeof(brand), "Brand%02u", 39 - i / 3);
        snprintf(color, sizeof(color), "Color%u", i % 3);
        label_row(i, brand, i % 3 == 2 ? "PLA" : "ABS", color);
    }
    material_browser_t b = {0};
    browser_load(&b);
    assert(!b.limited && b.count == deneb_print_profile_material_choice_count() + 120);
    material_page_t page = browser_page(&b);
    assert(page.pages == 3 && page.count == MATERIAL_PAGE_SIZE);
    b.page[0] = 2;
    page = browser_page(&b);
    assert(page.count == 42 - 2 * MATERIAL_PAGE_SIZE);
    assert(!strcmp(browser_row(&b, page.rows[page.count - 1]), "Ultimaker"));
    const char *text[MAX_ROWS];
    unsigned index[MAX_ROWS];
    assert(list_rows(&b, text, index) == 42);
    for (unsigned i = 0; i < 40; ++i) {
        snprintf(brand, sizeof(brand), "Brand%02u", i);
        assert(!strcmp(text[i], brand));
    }
    open_row(&b, "Brand07", 0);
    static const char *const types[] = {"ABS", "PLA"};
    expect_rows(&b, types, 2);
    open_row(&b, "ABS", 0);
    static const char *const colors[] = {"Color0", "Color1"};
    expect_rows(&b, colors, 2);
    browser_clear(&b);

    /* More than the card limit: the browser marks the list incomplete. */
    for (unsigned i = 120; i < DENEB_MATERIAL_CARD_LIMIT + 8; ++i)
        label_row(i, "Bulk", "PLA", "Gray");
    catalog_peak = 0;
    browser_load(&b);
    assert(b.limited && !b.low_memory && !b.unavailable && !leases);
    assert(b.count == deneb_print_profile_material_choice_count() + DENEB_MATERIAL_CARD_LIMIT);
    assert(catalog_peak == b.count * sizeof(*b.entries));
    assert(list_rows(&b, text, index) <= 43);
    browser_clear(&b);
    clear_profiles();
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
    const deneb_material_identity_t known = {"known", 1};
    char *stock = NULL;
    size_t length;
    card_ready = false;
    browser_load(&b);
    assert(!b.unavailable && !leases);
    expect_builtin_order(&b);
    assert(deneb_material_catalog_lookup(id, &rejected));
    assert(!deneb_material_catalog_build_response(NULL, 0, "profiles", &stock, &length));
    assert(!strcmp(stock, "[]") && !leases);
    free(stock);
    stock = NULL;
    card_ready = maintenance = true;
    browser_load(&b);
    assert(b.unavailable && !leases && b.count == deneb_print_profile_material_choice_count());
    assert(deneb_material_catalog_build_response(NULL, 0, "profiles", &stock, &length) < 0);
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
    assert(deneb_material_catalog_build_response(NULL, 0, "profiles", &stock, &length) < 0);
    assert(!stock && !leases);
    change_on_close = false;
    card_current = true;
    fail_after_profile = true;
    browser_load(&b);
    assert(b.unavailable && !fail_after_profile && !fail_next_read && !leases && !b.limited);
    expect_builtin_order(&b);
    fail_after_profile = true;
    assert(deneb_material_catalog_build_response(&known, 1, "profiles", &stock, &length) < 0);
    assert(!stock && !fail_after_profile && !fail_next_read && !leases);
    browser_load(&b);
    assert(!b.unavailable && b.count == deneb_print_profile_material_choice_count() + 1);
    unsigned last = find_brand(&b, "Sample");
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
    assert(!deneb_material_catalog_build_response(&known, 1, "profiles", &response, &size));
    assert(strstr(response, id) && !strstr(response, "Blue"));
    free(response);
    test_material_save(&b, &b.entries[last]);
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
    test_print_temperature();
    test_newer_builtin();
    test_full_catalog();
    test_catalog_guid_limit();
    test_grouping_and_order();
    test_incomplete_names();
    test_many_profiles();
    assert(!chdir("/") && !rmdir(directory));
    return 0;
}
