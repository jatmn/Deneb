/* SPDX-License-Identifier: MPL-2.0 */
#include "material_catalog.h"
#include "../../common/tests/fixture_fd.h"
#include "api_cluster.h"
#include "print_history.h"
#include "print_profile.h"
#include "sd_card.h"
#include "../../common/tests/fixture_file.h"

#include <glob.h>

#define READ_HISTORY(array) deneb_print_history_read_default_array_or_empty(TEXT_BUFFER(array))
#define CATALOG "card/" DENEB_MATERIAL_CATALOG_NAME
#define HISTORY "card/" DENEB_HISTORY_NAME
#define CORRUPT HISTORY ".corrupt-"
#define STAGE "card/." DENEB_HISTORY_NAME "."
static bool stat_error, fail_stage_lookup, saw_lookup_error, fail_at_creation;
static int failed_stage = -1;
INTERCEPT_CALL(int, fstatat, (int dir, const char *path, struct stat *st, int flags),
               (dir, path, st, flags),
    /* Optionally fail the name lookup too, but only once the slot exists. */
    if (fail_stage_lookup && (fail_at_creation || failed_stage >= 0) &&
        !strcmp(path, "." DENEB_HISTORY_NAME ".0000000000000000.tmp") &&
        !__real_fstatat(dir, path, st, flags)) {
        DRIVE_VALUE(saw_lookup_error, true, return fail_syscall(EIO));
    }
    FAIL_SYSCALL_WHEN((dir >= 0 && dir == failed_stage && !*path) ||
                      (stat_error && !strcmp(path, "." DENEB_HISTORY_NAME ".0000000000000000.tmp")), EIO))

static enum history_change {
    NORMAL, SWAP_FILE, ADD_FILE, SWAP_STAGE, BLOCK_BACKUP, OTHER_WRITER, LOSE_AFTER_RENAME
} change;
static char changed_path[128];
static bool fail_stage_stat;
static const char *scratch_replacement;

FIXTURE_ACTION(void check_file(const char *path, const char *text), path && text,
    EXPECT_FILE_TEXT(path, 257, text))

FIXTURE_SEQUENCE(void find_one(const char *pattern), pattern && *pattern,
    FIXTURE_OUTPUT(glob_t found, !glob(pattern, GLOB_NOSORT, NULL, &found) && found.gl_pathc == 1),
    fixture_length(changed_path, "%s", found.gl_pathv[0]);
    globfree(&found))

INTERCEPT_CALL(int, fstat, (int fd, struct stat *st), (fd, st),
    if (fail_at_creation && fail_stage_stat && fd >= 0 &&
        (fcntl(fd, F_GETFL) & O_ACCMODE) == O_WRONLY)
        failed_stage = fd;
    if (fd == failed_stage && fd >= 0) {
        if (fail_stage_stat && scratch_replacement) {
            EXPECT_AFTER(find_one(STAGE "*.tmp"), !unlink(changed_path));
            put_text(changed_path, "wx", scratch_replacement);
        }
        DRIVE_VALUE(fail_stage_stat, false, return fail_syscall(EIO));
    })

/* Deliberately put the lease and the unmounted fallback on different paths. */
static bool ready, removed, swap_directory, writer_finished;
static int lease_error;
static int readers, acquisitions;
STUB_VOLUME_LEASE(deneb_sd_acquire_ready,
    COUNT_EVENT(acquisitions, STEP_WHEN(lease_error, return lease_error));
    RETURN_ERROR_IF(!ready, -1),
    checked_fd(open("card", O_RDONLY | O_DIRECTORY)), COUNT_EVENT(readers, return 0))

STUB_CALLBACK(deneb_sd_release, (deneb_sd_lease_t *lease), lease,
    if (lease->volume >= 0) {
        FINISH_HANDLE(lease->volume, readers > 0);
        SAMPLE_PAIR(lease->volume, -1, readers, readers - 1);
    })

bool deneb_sd_lease_current(const deneb_sd_lease_t *lease)
{
    assert(lease->volume >= 0 && readers == 1);
    struct stat pinned;
    if (fstat(lease->volume, &pinned) || !fixture_at(&pinned, "card"))
        return false;
    int action = change;
    change = NORMAL;
    if (action == OTHER_WRITER) {
        /* This point is after the parent's read, before its publication. */
        FIXTURE_CHILD(child) {
            CHECK_THEN(!close(lease->volume), readers = 0);
            deneb_print_history_entry_t other = {.name = "other.gcode"};
            _exit(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, &other) < 0 ? 0 : 1);
        }
        expect_child_exit(child, 0);
        writer_finished = true;
    } else if (action == SWAP_FILE || action == ADD_FILE) {
        EXPECT_WHEN(action == SWAP_FILE, !rename(HISTORY, "saved"));
        put_text(HISTORY, "wx", "[]");
    } else if (action == SWAP_STAGE || action == BLOCK_BACKUP) {
        find_one(STAGE "*.tmp");
        if (action == SWAP_STAGE) {
            assert(!unlink(changed_path));
        } else {
            FIXTURE_OUTPUT(unsigned long long suffix, sscanf(changed_path, STAGE "%16llx.tmp", &suffix) == 1);
            fixture_format(changed_path, CORRUPT "%016llx", suffix);
        }
        put_text(changed_path, "wx", "occupied");
    } else DRIVE_WHEN(action == LOSE_AFTER_RENAME, removed, true, return true);
    if (swap_directory) {
        assert(!rename(CATALOG, "old"));
        CHECK_THEN(!mkdir(CATALOG, 0700), swap_directory = false);
    }
    return !removed;
}

#define GUID "a1111111-0000-0000-0000-000000000001"
#define ALIAS_GUID "A1111111-0000-0000-0000-000000000001"
#define RECORD CATALOG "/" GUID ".json"

static void leased_history_tests(const deneb_print_history_entry_t *entry)
{
    FIXTURE_OUTPUT(deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT, !deneb_sd_acquire_ready(&lease));
    int acquired = acquisitions;
    int pin = lease.volume;
    int rival = hold_exclusive(open("card", O_RDONLY | O_DIRECTORY));
    EXPECT_NEGATIVE(deneb_print_history_append_leased(&lease, entry), fixture_missing(HISTORY));
    assert(!flock(rival, LOCK_UN));

    /* A replacement after approval must not receive this job. */
    assert(!rename("card", "original") && !mkdir("card", 0700));
    EXPECT_NEGATIVE(deneb_print_history_append_leased(&lease, entry), fixture_missing(HISTORY));
    EXPECT_FLAG(fixture_missing("original/" DENEB_HISTORY_NAME), true, !rmdir("card") && !rename("original", "card"));

    /* Only the original lease is available. Its lock lasts until release. */
    EXPECT_RESULT(deneb_print_history_append_leased(&lease, entry), 0, acquisitions == acquired);
    assert(lease.volume == pin && readers == 1 && fcntl(pin, F_GETFD) >= 0);
    assert(flock(rival, LOCK_EX | LOCK_NB) < 0 && errno == EWOULDBLOCK);
    EXPECT_AFTER(deneb_sd_release(&lease), !readers && !flock(rival, LOCK_EX | LOCK_NB) && !close(rival));
    assert(!unlink(HISTORY));
}

/* Reaching the specified interleaving matters even for an expected refusal. */
FIXTURE_MEASUREMENT(int append_history(enum history_change action, const deneb_print_history_entry_t *entry),
    CHECK_THEN(change == NORMAL && !readers, change = action),
    int rc = deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, entry),
    FIXTURE_REPLY(change == NORMAL && !readers, rc))

static void scratch_failure_tests(const deneb_print_history_entry_t *entry)
{
    for (int creation = 0; creation < 2; ++creation) {
        fail_at_creation = creation;
        FOR_EACH_TEXT(replacement, NULL, "", "unrelated") {
            scratch_replacement = replacement;
            SAMPLE_PAIR(fail_stage_stat, true, saw_lookup_error, false);
            CHECK_THEN(append_history(NORMAL, entry) < 0, failed_stage = -1);
            EXPECT_FLAG(saw_lookup_error, fail_stage_lookup, !fail_stage_stat && fixture_missing(HISTORY));
            EXPECT_AFTER_IF(scratch_replacement, check_file(changed_path, scratch_replacement), !unlink(changed_path));
            assert(fixture_missing(STAGE "0000000000000000.tmp"));
        }
    }
    scratch_replacement = NULL;
}

/* Keep the exact competing names for verification and cleanup. */
FIXTURE_ACTION(void occupy(const char *path, const char *text), path && text,
    fixture_write_fd(open(path, O_WRONLY | O_CREAT | O_EXCL, 0666), text, strlen(text)))

#define CLEAR_HISTORY_SLOTS(paths) \
    RUN_TABLE(i, paths, EXPECT_AFTER(check_file(paths[i], "occupied"), !unlink(paths[i])))

static void history_tests(const deneb_print_history_entry_t *entry)
{
    char out[1024];
    assert(!unlink(HISTORY));
    assert(deneb_print_history_read_default_array_or_empty(NULL, 3) == DENEB_HISTORY_INVALID_BUFFER);
    for (size_t n = 0; n < sizeof("[]"); ++n) {
        memset(out, 'x', sizeof(out));
        EXPECT_RESULT(deneb_print_history_read_default_array_or_empty(out, n), DENEB_HISTORY_INVALID_BUFFER,
            out[n] == 'x' && (!n || !out[0]));
    }
    EXPECT_RESULT(deneb_print_history_read_default_array_or_empty(out, sizeof("[]")), 0,
        !strcmp(out, "[]") && out[sizeof("[]")] == 'x');
    /* The process stopped after quarantining the old file. Neither
     * that file nor the unpublished replacement may be consumed. */
    assert(!READ_HISTORY(out));
    put_text(CORRUPT "000000000000003f", "wx", "old history");
    put_text(STAGE "000000000000003f.tmp", "wx", "partial");
    EXPECT_TEXT_RESULT(out, DENEB_HISTORY_BLOCKED, "[]", READ_HISTORY(out));
    EXPECT_NEGATIVE(append_history(NORMAL, entry), fixture_missing(HISTORY));
    CHECK_THEN(READ_HISTORY(out) == DENEB_HISTORY_BLOCKED, check_file(CORRUPT "000000000000003f", "old history"));
    check_file(STAGE "000000000000003f.tmp", "partial");
    EXPECT_RESULT(unlink(CORRUPT "000000000000003f"), 0, !append_history(NORMAL, entry));
    EXPECT_RESULT(READ_HISTORY(out), 0, strstr(out, entry->name));
    check_file(STAGE "000000000000003f.tmp", "partial");
    CHECK_THEN(!unlink(STAGE "000000000000003f.tmp") && !unlink(HISTORY), scratch_failure_tests(entry));
    WITH_OVERRIDE(fail_stage_lookup, true, false, scratch_failure_tests(entry));
    FOR_FIXTURE_ROWS(i, races, (const enum history_change), ADD_FILE, SWAP_FILE, SWAP_STAGE) {
        assert(append_history(races[i], entry) < 0);
        if (races[i] == SWAP_FILE) check_file("saved", "[]");
        if (races[i] == SWAP_STAGE) check_file(changed_path, "occupied");
        check_file(HISTORY, "[]");
        EXPECT_WHEN(races[i] == SWAP_FILE, !unlink("saved"));
    }
    /* A stale scratch name left by another attempt must not block us. */
    assert(!append_history(OTHER_WRITER, entry) && writer_finished);
    EXPECT_AFTER(check_file(changed_path, "occupied"), !unlink(changed_path) && !unlink(HISTORY));

    put_text(HISTORY, "wx", "unrelated");
    CHECK_THEN(append_history(BLOCK_BACKUP, entry) < 0, check_file(changed_path, "occupied"));
    check_file(HISTORY, "unrelated");
    EXPECT_RESULT(unlink(changed_path), 0, !append_history(NORMAL, entry));
    find_one(CORRUPT "*");
    EXPECT_AFTER(check_file(changed_path, "unrelated"), !unlink(changed_path));
    EXPECT_AFTER(READ_HISTORY(out), strstr(out, entry->name));

    EXPECT_TRANSITION(!truncate(HISTORY, DENEB_PRINT_HISTORY_MAX_BYTES + 1), READ_HISTORY(out), !strcmp(out, "[]"));
    /* Exchange the oversized source just before the quarantine check. */
    assert(append_history(SWAP_FILE, entry) < 0);
    EXPECT_AFTER(check_file(HISTORY, "[]"), !unlink(HISTORY) && !rename("saved", HISTORY));
    AFTER_OK(append_history(NORMAL, entry), find_one(CORRUPT "*"));
    EXPECT_PATH_INFO(changed_path, st, st.st_size == DENEB_PRINT_HISTORY_MAX_BYTES + 1);
    assert(!unlink(changed_path) && !unlink(HISTORY));

    assert(append_history(LOSE_AFTER_RENAME, entry) == DENEB_HISTORY_UNCERTAIN);
    EXPECT_INPUT(removed, false, READ_HISTORY(out), strstr(out, entry->name));
    EXPECT_RESULT(link(HISTORY, "alias"), 0, append_history(NORMAL, entry) < 0);
    assert(!unlink("alias") && !readers);
    stat_error = true;
    EXPECT_RESULT(READ_HISTORY(out), DENEB_HISTORY_UNAVAILABLE, strstr(out, entry->name));
    CHECK_THEN(append_history(NORMAL, entry) < 0, stat_error = false);
    /* Simulate repeated interrupted writes without assuming ownership of
     * any file the operator already has on the card. */
    static char slots[64][sizeof changed_path];
    RUN_TABLE(i, slots, occupy(fixture_format(slots[i], STAGE "%016zx.tmp", i), "occupied"));
    EXPECT_FLAG(READ_HISTORY(out), true, strstr(out, entry->name));
    assert(append_history(NORMAL, entry) < 0);
    EXPECT_OVERRIDE(removed, true, false, READ_HISTORY(out) == DENEB_HISTORY_UNAVAILABLE);
    EXPECT_AFTER(CLEAR_HISTORY_SLOTS(slots), !READ_HISTORY(out));
    assert(!append_history(NORMAL, entry));
    EXPECT_AFTER(RUN_TABLE(i, slots, occupy(fixture_format(slots[i], CORRUPT "%016zx", i), "occupied")),
                 !READ_HISTORY(out));
    AFTER_OK(unlink(HISTORY), put_text(HISTORY, "wx", "malformed"));
    FIXTURE_RESULT(int both, DENEB_HISTORY_BLOCKED | DENEB_HISTORY_UNAVAILABLE, READ_HISTORY(out) == both);
    EXPECT_FLAG(truncate(HISTORY, DENEB_PRINT_HISTORY_MAX_BYTES + 1), false, READ_HISTORY(out) == both);
    EXPECT_AFTER(CLEAR_HISTORY_SLOTS(slots), READ_HISTORY(out) == DENEB_HISTORY_UNAVAILABLE);
}

static int fail_sync;
OBSERVE_IO(int, fsync, (int fd), (fd), rc,
    FAIL_SYSCALL_WHEN(fail_sync && !--fail_sync, EIO),
    SAMPLE_WHEN(!rc && fail_stage_stat && !fail_at_creation, failed_stage, fd))

FIXTURE_MEASUREMENT(int store_upload(int version),
    char guid[64];
    int saved = 0,
    FIXTURE_RESULT(int rc, deneb_material_catalog_store_uploaded_file("upload", TEXT_BUFFER(guid), &saved),
        fixture_missing("upload") && !readers),
    FIXTURE_REPLY(rc < 0 || (saved == version && !strcmp(guid, GUID)), rc))

FIXTURE_READING(int save_profile(int version),
    put_format("upload", "wx", "<GUID>" GUID "</GUID><version>%d</version>", version),
    store_upload(version))

/* Cura leaves out what the printer names here, so it has to be exactly what
 * the touchscreen can select. */
FIXTURE_SEQUENCE(void check_builtin_list(const char *body), body && *body == '[',
    size_t length = 1,
    for (size_t i = 0; i < DENEB_PRINT_PROFILE_BUILTIN_COUNT; ++i) {
        const deneb_print_profile_material_choice_t *choice = deneb_print_profile_material_choice(i);
        FIXTURE_MESSAGE(record, 128, n, "%s{\"guid\":\"%s\",\"version\":%d}",
                        i ? "," : "", choice->guid, choice->version);
        CHECK_THEN(!strncmp(body + length, record, n), length += n);
    }
    assert(!strcmp(body + length, "]")))

static void catalog_response_tests(void)
{
    const http_request_t req = { .method = "GET" };
    FOR_FIXTURE_ROWS(i, results, (const int), DENEB_SD_LEASE_READ_ONLY, DENEB_SD_LEASE_UNAVAILABLE, 0 ) {
        lease_error = results[i];
        FIXTURE_INIT(http_response_t, resp, api_http_response_init);
        api_cluster_materials_get(&req, &resp);
        FIXTURE_OUTPUT(char headers[1024], !readers && api_http_serialize_headers(&resp, headers, sizeof(headers)) > 0);
        assert(resp.body && resp.body_len == strlen(resp.body));
        if (lease_error == DENEB_SD_LEASE_READ_ONLY) {
            CHECK_THEN(resp.status_code == 200, check_builtin_list(resp.body));
            assert(strstr(headers, "\r\nX-Deneb-Material-Catalog: stock-only\r\n"));
        } else {
            assert(!strstr(headers, "X-Deneb-Material-Catalog:"));
            EXPECT_BRANCH(lease_error,
                resp.status_code == 503 && !strstr(resp.body, GUID),
                resp.status_code == 200 && strstr(resp.body, GUID));
        }
        free(resp.body);
    }
}

static void profile_label_tests(void)
{
    FOR_FIXTURE_ROWS(i, bad, (const struct { const char *brand, *type, *color; }),
        {"Bad\",\"version\":99,\"brand\":\"", "PLA", "Blue"},
        {"Sample", "P\\LA", "Blue"},
        {"Sample", "PLA", "B\nlue"}) {
        EXPECT_AFTER(put_format("upload", "wx", "<GUID>" GUID "</GUID><version>2</version>"
                                "<brand>%s</brand><material>%s</material><color>%s</color>",
                                bad[i].brand, bad[i].type, bad[i].color), !store_upload(2));
        check_file(RECORD, "{\"guid\":\"" GUID "\",\"version\":2}");
    }
}

#define NAMES ",\"brand\":\"Sample\",\"type\":\"ABS\",\"color\":\"Blue\""
#define LABELS_AT(celsius) NAMES ",\"print_temp\":" #celsius

FIXTURE_SEQUENCE(void save_settings(const char *properties, const char *settings, const char *expected),
    properties && settings && expected,
    EXPECT_AFTER(put_format("upload", "wx", "<?xml version='1.0'?><fdmmaterial><metadata><name><brand>Sample</brand>"
                               "<material>ABS</material><color>Blue</color></name><GUID>" GUID "</GUID>"
                               "<version>2</version></metadata><properties>%s</properties>"
                               "<settings>%s</settings></fdmmaterial>", properties, settings), !store_upload(2)),
    check_file(RECORD, fixture_text(256, "{\"guid\":\"" GUID "\",\"version\":2%s}", expected)))

#define TEMP(value) "<setting key=\"print temperature\">" value "</setting>"
#define FOR_PRINTER(settings) "<machine>" \
    "<machine_identifier manufacturer=\"Ultimaker B.V.\" product=\"Ultimaker 2\" />" \
    "<machine_identifier manufacturer=\"Ultimaker B.V.\" product=\"Ultimaker 2+ Connect\"/>" \
    settings "</machine>"

/* An imported profile keeps its temperature for this printer. */
static void profile_settings_tests(void)
{
    const char *fits = "<density>1.1</density><diameter>2.85</diameter>";
    const char *other = "<machine><machine_identifier product=\"Ultimaker S5\"/>" TEMP("230")
                        "<hotend id=\"0.4 mm\">" TEMP("231") "</hotend></machine>";
    char settings[1024];
    save_settings(fits, "", NAMES);
    save_settings(fits, TEMP(" 240.0 "), LABELS_AT(240));
    save_settings("", TEMP("240"), LABELS_AT(240));
    save_settings(fits, fixture_format(settings, TEMP("240") "%s", other), LABELS_AT(240));
    save_settings(fits, fixture_format(settings, TEMP("240") "%s" FOR_PRINTER(TEMP("245")) "%s", other, other),
                  LABELS_AT(245));
    /* The 0.4 mm nozzle wins, wherever it stands. */
    save_settings(fits, TEMP("240") FOR_PRINTER("<hotend id=\"0.25 mm\">" TEMP("238") "</hotend>"
        "<hotend id='0.4 mm'><setting key=\"hardware compatible\">yes</setting>" TEMP("250")
        "</hotend><hotend id=\"0.8 mm\">" TEMP("255") "</hotend>" TEMP("245")),
        LABELS_AT(250));
    save_settings(fits, TEMP("240") FOR_PRINTER("<hotend id=\"0.4 mm\"/>" TEMP("245")),
                  LABELS_AT(245));
    /* Comments and other settings do not count. */
    save_settings(fits, "<!-- the user's <machine> --" ">" TEMP("240") "<!-- " TEMP("99") " --" ">"
        "<setting key=\"build plate temperature\">80</setting>"
        "<setting key=\"processing temperature graph\"><point flow=\"2\" temperature=\"200\"/></setting>",
        LABELS_AT(240));
    /* XML allows whitespace around the equals sign, and both kinds of quotes. */
    FOR_EACH_TEXT(spaced_input,
        "key = \"print temperature\"", "key ='print temperature' ", "key\t=\r\n\t\"print temperature\"",
        "xkey=\"other\"\nkey= 'print temperature'", "note=\"key='other'\" key=\"print temperature\" more = \"'\""
    ) {
        save_settings(fits, fixture_format(settings, "<setting\n %s>240</setting>", spaced_input), LABELS_AT(240));
    }
    save_settings(fits, TEMP("240") "<machine><machine_identifier\tmanufacturer = 'Ultimaker B.V.' product\n=\n"
        "'Ultimaker 2+ Connect' />" TEMP("245") "<hotend id\t= \"0.4 mm\" >" TEMP("250") "</hotend></machine>",
        LABELS_AT(250));
    /* Not the attribute, or not the value */
    FOR_EACH_TEXT(near_match,
        "xkey=\"print temperature\"", "xkey = \"print temperature\"", "key2=\"print temperature\"",
        "ke=\"print temperature\"", "note=' key=\"print temperature\"'", "note=\" key = 'print temperature' \"",
        "key=\"print temperature 2\"", "key=\"print temp\"", "key=\"the print temperature\"",
        "key \"print temperature\"", "key==\"print temperature\"", "key=print temperature", "key=", "key", "="
    ) {
        save_settings(fits, fixture_format(settings, TEMP("240") "<setting %s>99</setting>", near_match), LABELS_AT(240));
    }
    save_settings(fits, TEMP("240") "<machine><machine_identifier note=\" product='Ultimaker 2+ Connect'\" "
        "product=\"Ultimaker S5\"/>" TEMP("230") "</machine>", LABELS_AT(240));
    FOR_EACH_TEXT(bad_input, TEMP("hot"), TEMP(""), TEMP("-5"), TEMP("0"), TEMP("1000"), TEMP("nan"),
                             TEMP("1111111111111111240"), "<setting key=\"print temperature\"/>240")
        save_settings(fits, bad_input, NAMES);

    /* The same names exist for 1.75 mm. Known to Cura, but not offered. */
    save_settings("<diameter>1.75</diameter>", TEMP("240"), "");
    save_settings("<diameter>3.0</diameter>", TEMP("240"), LABELS_AT(240));
    deneb_material_record_t saved;
    assert(!deneb_material_catalog_lookup(GUID, &saved) && saved.print_temp_c == 240);
    CHECK_AND_UNLINK(RECORD, deneb_print_profile_material_print_temp(GUID) == 240);
    put_text(RECORD, "wx", "{\"guid\":\"" GUID "\",\"version\":2" LABELS_AT(2400) "}");
    assert(deneb_material_catalog_lookup(GUID, &saved));
}

static void profile_quota_tests(void)
{
    char path[128];
    assert(!unlink(RECORD));
    static char slots[DENEB_MATERIAL_CARD_LIMIT - 1][sizeof(CATALOG "/.json") + 32];
    RUN_TABLE(i, slots, occupy(fixture_format(slots[i], CATALOG "/%032zx.json", i), "{}"));
    const char *scratch = CATALOG "/.import-1234-63";
    put_text(scratch, "wx", "partial");
    FOR_EACH_TEXT(other, ".import-1234-63.json", ".import-1234-64", ".import-abc-1") {
        fixture_format(path, CATALOG "/%s", other);
        EXPECT_AFTER(put_text(path, "wx", "reserved"), save_profile(1) < 0); /* A similar prefix alone does not exempt a file. */
        assert(!unlink(path));
    }
    assert(!save_profile(1)); /* Last free entry, even with an interrupted import. */
    EXPECT_AFTER(check_file(scratch, "partial"), !unlink(scratch));
    put_text("upload", "wx", "<GUID>bbbbbbbb-0000-0000-0000-000000000001</GUID><version>1</version>");
    EXPECT_NEGATIVE(store_upload(1), !save_profile(2)); /* Existing entries still accept updates. */
    assert(save_profile(1) < 0);
    EXPECT_TABLE(i, slots, !unlink(slots[i]));
}

static void profile_publication_tests(void)
{
    /* The temporary file sync precedes rename. Catalog and card root syncs follow it. */
    FOR_FIXTURE_ROWS(i, syncs, (const struct { int upload, visible; }), {3, 2}, {3, 3}, {4, 4}) {
        fail_sync = (int)i + 1;
        int rc = save_profile(syncs[i].upload);
        FAIL_FIXTURE_IF((i ? rc != DENEB_MATERIAL_UNCONFIRMED : rc >= 0) || fail_sync,
                        "catalog sync %zu returned %d, remaining %d\n", i + 1, rc, fail_sync);
        check_file(RECORD, fixture_text(128, "{\"guid\":\"" GUID "\",\"version\":%d}", syncs[i].visible));
    }
    EXPECT_AFTER(change = LOSE_AFTER_RENAME, save_profile(5) == DENEB_MATERIAL_UNCONFIRMED && removed);
    removed = false;
    check_file(RECORD, "{\"guid\":\"" GUID "\",\"version\":5}");

    assert(!mkdir("usb", 0700) && !mkdir("usb/sub", 0700));
    /* Identical candidates make this independent of directory order.
     * The first save is confirmed, the next is uncertain and the last is skipped. */
    const char *xml = "<GUID>" GUID "</GUID><version>6</version>";
    const char *paths[] = {"usb/sub/a.xml", "usb/sub/b.xml", "usb/sub/c.xml"};
    RUN_TABLE(i, paths, put_text(paths[i], "wx", xml));
    /* No card, failure before the second rename, then an uncertain second save. */
    FOR_FIXTURE_ROWS(i, attempts, (const struct { int fail_at, imported; bool uncertain; }),
        {0, 0, false}, {4, 2, false}, {5, 1, true}
    ) {
        int count = 0;
        SAMPLE_PAIR(fail_sync, attempts[i].fail_at, ready, fail_sync != 0);
        int rc = deneb_material_catalog_import_tree("usb", DENEB_MATERIAL_CATALOG_DIR, 1, &count);
        assert(attempts[i].uncertain ? rc == DENEB_MATERIAL_UNCONFIRMED : rc < 0);
        assert(count == attempts[i].imported && !readers && !fail_sync);
    }
    check_file(RECORD, "{\"guid\":\"" GUID "\",\"version\":6}");
    EXPECT_TABLE(i, paths, !unlink(paths[i]));
    assert(!rmdir("usb/sub") && !rmdir("usb"));
}

static void profile_version_tests(void)
{
    const char *alias = CATALOG "/" ALIAS_GUID ".json";
    int dir = hold_exclusive(open(CATALOG, O_RDONLY | O_DIRECTORY));
    EXPECT_FLAG(save_profile(2) < 0 && !close(dir), true, !save_profile(2));
    assert(!save_profile(2)); /* equal-version retry */
    assert(save_profile(1) < 0);
    EXPECT_AFTER(put_text(alias, "wx", "{\"guid\":\"" ALIAS_GUID "\",\"version\":7}"), save_profile(3) < 0);
    assert(!save_profile(8));
    EXPECT_AFTER(check_file(alias, "{\"guid\":\"" ALIAS_GUID "\",\"version\":8}"), !unlink(alias));
    FIXTURE_OUTPUT(deneb_material_record_t saved, !deneb_material_catalog_lookup(GUID, &saved) && saved.version == 2);

    /* With only the other spelling present, equal and newer uploads must
     * refresh its labels without creating a second physical record. */
    assert(!unlink(RECORD));
    put_text(alias, "wx", "{\"guid\":\"" ALIAS_GUID "\",\"version\":1,"
                          "\"brand\":\"First\",\"type\":\"PLA\",\"color\":\"Blue\"}");
    EXPECT_FLAG(!save_profile(1) && fixture_missing(RECORD), true, !deneb_material_catalog_lookup(GUID, &saved));
    assert(!strcmp(saved.guid, ALIAS_GUID) && saved.version == 1 && !saved.brand[0]);
    assert(!save_profile(2) && fixture_missing(RECORD));
    CHECK_THEN(save_profile(1) < 0, check_file(alias, "{\"guid\":\"" ALIAS_GUID "\",\"version\":2}"));
    assert(!unlink(alias) && !save_profile(2));
}

int main(void)
{
    char out[1024];
    char *tmp = fixture_workdir("/tmp/deneb-records");
    assert(!mkdir("card", 0700) && !mkdir("flash", 0700));
    deneb_print_history_entry_t entry = {.name = "first.gcode", .state = "finished",
        .started_at = 1, .finished_at = 61};
    assert(append_history(NORMAL, &entry));
    EXPECT_TRANSITION(save_profile(1), READ_HISTORY(out), !strcmp(out, "[]") && !readers);
    EXPECT_AFTER(ready = true, deneb_print_history_append_entry("other", &entry));
    EXPECT_AFTER(leased_history_tests(&entry), !append_history(NORMAL, &entry));
    CHECK_THEN(!save_profile(1), catalog_response_tests());
    entry.name = "next.gcode";
    EXPECT_AFTER(removed = true, append_history(NORMAL, &entry));
    EXPECT_TRANSITION(access(HISTORY ".tmp", F_OK) && save_profile(2), READ_HISTORY(out), !strcmp(out, "[]") && !readers);
    DRIVE_VALUE(removed, false, READ_HISTORY(out));
    assert(strstr(out, "first.gcode") && !strstr(out, "next.gcode"));
    assert(strstr(out, "\"started_at\":\"1970-01-01T00:00:01Z\""));
    assert(strstr(out, "\"finished_at\":\"1970-01-01T00:01:01Z\""));
    check_file(RECORD, "{\"guid\":\"" GUID "\",\"version\":1}");
    assert(!append_history(NORMAL, &entry));
    CHECK_FD_CASES(profile_version_tests, profile_quota_tests, profile_label_tests, profile_settings_tests);
    CHECK_THEN(!unlink(RECORD) && !save_profile(2), profile_publication_tests());
    EXPECT_AFTER(swap_directory = true, save_profile(7) < 0 && !swap_directory);
    EXPECT_RESULT(rmdir(CATALOG), 0, !rename("old", CATALOG));
    EXPECT_AFTER(put(RECORD, "foreign"), save_profile(3));
    EXPECT_AFTER(check_file(RECORD, "foreign"), !unlink(RECORD) && !rmdir(CATALOG));
    EXPECT_RESULT(symlink("../flash", CATALOG), 0, save_profile(3));
    AFTER_OK(unlink(CATALOG), history_tests(&entry));
    EXPECT_GIVEN(!unlink(HISTORY) && !mkfifo(HISTORY, 0600), append_history(NORMAL, &entry));
    assert(!unlink(HISTORY) && !symlink("../flash/target", HISTORY));
    EXPECT_FLAG(append_history(NORMAL, &entry), true, !unlink(HISTORY) && !readers);
    assert(!rmdir("card") && !rmdir("flash"));
    return finish_workdir("/", tmp, NULL);
}
