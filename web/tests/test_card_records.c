/* SPDX-License-Identifier: MPL-2.0 */
#include "material_catalog.h"
#include "api_cluster.h"
#include "print_history.h"
#include "print_profile.h"
#include "sd_card.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define HISTORY "card/" DENEB_HISTORY_NAME
#define CORRUPT HISTORY ".corrupt-"
#define STAGE "card/." DENEB_HISTORY_NAME "."
static bool stat_error, fail_stage_lookup, saw_lookup_error, fail_at_creation;
static int failed_stage = -1;
int __real_fstatat(int dir, const char *path, struct stat *st, int flags);
int __wrap_fstatat(int dir, const char *path, struct stat *st, int flags)
{
    /* Optionally fail the name lookup too, but only once the slot exists. */
    if (fail_stage_lookup && (fail_at_creation || failed_stage >= 0) &&
        !strcmp(path, "." DENEB_HISTORY_NAME ".0000000000000000.tmp") &&
        !__real_fstatat(dir, path, st, flags)) {
        saw_lookup_error = true;
        errno = EIO;
        return -1;
    }
    if ((dir >= 0 && dir == failed_stage && !*path) ||
        (stat_error && !strcmp(path, "." DENEB_HISTORY_NAME ".0000000000000000.tmp"))) {
        errno = EIO;
        return -1;
    }
    return __real_fstatat(dir, path, st, flags);
}

static enum { NORMAL, SWAP_FILE, ADD_FILE, SWAP_STAGE, BLOCK_BACKUP,
              OTHER_WRITER, LOSE_AFTER_RENAME } change;
static char changed_path[128];
static bool fail_stage_stat;
static const char *scratch_replacement;

static void write_file(const char *path, const char *text)
{
    FILE *file = fopen(path, "wx");
    assert(file && fputs(text, file) >= 0 && !fclose(file));
}

static void check_file(const char *path, const char *text)
{
    char buf[256];
    FILE *file = fopen(path, "r");
    size_t len = strlen(text);
    assert(file && len <= sizeof(buf) && fread(buf, 1, len, file) == len);
    assert(!memcmp(buf, text, len));
    assert(fgetc(file) == EOF && !ferror(file) && !fclose(file));
}

static void find_one(const char *pattern)
{
    glob_t found;
    assert(!glob(pattern, GLOB_NOSORT, NULL, &found) && found.gl_pathc == 1);
    int n = snprintf(changed_path, sizeof(changed_path), "%s", found.gl_pathv[0]);
    assert(n > 0 && (size_t)n < sizeof(changed_path));
    globfree(&found);
}

int __real_fstat(int fd, struct stat *st);
int __wrap_fstat(int fd, struct stat *st)
{
    if (fail_at_creation && fail_stage_stat && fd >= 0 &&
        (fcntl(fd, F_GETFL) & O_ACCMODE) == O_WRONLY)
        failed_stage = fd;
    if (fd == failed_stage && fd >= 0) {
        if (fail_stage_stat && scratch_replacement) {
            find_one(STAGE "*.tmp");
            assert(!unlink(changed_path));
            write_file(changed_path, scratch_replacement);
        }
        fail_stage_stat = false;
        errno = EIO;
        return -1;
    }
    return __real_fstat(fd, st);
}

/* Deliberately put the lease and the unmounted fallback on different paths. */
static bool ready, removed, swap_directory;
static int lease_error;
static int readers, acquisitions;
int deneb_sd_acquire_ready(deneb_sd_lease_t *lease)
{
    ++acquisitions;
    if (lease_error)
        return lease_error;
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
    struct stat pinned, current;
    if (fstat(lease->volume, &pinned) || stat("card", &current) ||
        pinned.st_dev != current.st_dev || pinned.st_ino != current.st_ino)
        return false;
    int action = change;
    change = NORMAL;
    if (action == OTHER_WRITER) {
        /* This point is after the parent's read, before its publication. */
        pid_t child = fork();
        assert(child >= 0);
        if (!child) {
            assert(!close(lease->volume));
            readers = 0;
            deneb_print_history_entry_t other = {.name = "other.gcode"};
            _exit(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, &other) < 0 ? 0 : 1);
        }
        int status;
        assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    } else if (action == SWAP_FILE || action == ADD_FILE) {
        if (action == SWAP_FILE)
            assert(!rename(HISTORY, "saved"));
        write_file(HISTORY, "[]");
    } else if (action == SWAP_STAGE || action == BLOCK_BACKUP) {
        find_one(STAGE "*.tmp");
        if (action == SWAP_STAGE) {
            assert(!unlink(changed_path));
        } else {
            unsigned long long suffix;
            assert(sscanf(changed_path, STAGE "%16llx.tmp", &suffix) == 1);
            snprintf(changed_path, sizeof(changed_path), CORRUPT "%016llx", suffix);
        }
        write_file(changed_path, "occupied");
    } else if (action == LOSE_AFTER_RENAME) {
        removed = true;
        return true;
    }
    if (swap_directory) {
        assert(!rename("card/" DENEB_MATERIAL_CATALOG_NAME, "old"));
        assert(!mkdir("card/" DENEB_MATERIAL_CATALOG_NAME, 0700));
        swap_directory = false;
    }
    return !removed;
}

#define GUID "a1111111-0000-0000-0000-000000000001"
#define ALIAS_GUID "A1111111-0000-0000-0000-000000000001"
#define RECORD "card/" DENEB_MATERIAL_CATALOG_NAME "/" GUID ".json"

static void leased_history_tests(const deneb_print_history_entry_t *entry)
{
    deneb_sd_lease_t lease = DENEB_SD_LEASE_INIT;
    assert(!deneb_sd_acquire_ready(&lease));
    int acquired = acquisitions;
    int pin = lease.volume;
    int rival = open("card", O_RDONLY | O_DIRECTORY);
    assert(rival >= 0 && !flock(rival, LOCK_EX | LOCK_NB));
    assert(deneb_print_history_append_leased(&lease, entry) < 0);
    assert(access(HISTORY, F_OK) && errno == ENOENT);
    assert(!flock(rival, LOCK_UN));

    /* A replacement after approval must not receive this job. */
    assert(!rename("card", "original") && !mkdir("card", 0700));
    assert(deneb_print_history_append_leased(&lease, entry) < 0);
    assert(access(HISTORY, F_OK) && errno == ENOENT);
    assert(access("original/" DENEB_HISTORY_NAME, F_OK) && errno == ENOENT);
    assert(!rmdir("card") && !rename("original", "card"));

    /* Only the original lease is available. Its lock lasts until release. */
    assert(!deneb_print_history_append_leased(&lease, entry));
    assert(acquisitions == acquired);
    assert(lease.volume == pin && readers == 1 && fcntl(pin, F_GETFD) >= 0);
    assert(flock(rival, LOCK_EX | LOCK_NB) < 0 && errno == EWOULDBLOCK);
    deneb_sd_release(&lease);
    assert(!readers && !flock(rival, LOCK_EX | LOCK_NB) && !close(rival));
    assert(!unlink(HISTORY));
}

static void scratch_failure_tests(const deneb_print_history_entry_t *entry)
{
    const char *const replacements[] = { NULL, "", "unrelated" };
    for (int creation = 0; creation < 2; ++creation) {
        fail_at_creation = creation;
        for (size_t i = 0; i < sizeof(replacements) / sizeof(replacements[0]); ++i) {
            scratch_replacement = replacements[i];
            fail_stage_stat = true;
            saw_lookup_error = false;
            assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, entry) < 0);
            failed_stage = -1;
            assert(saw_lookup_error == fail_stage_lookup);
            assert(!fail_stage_stat && access(HISTORY, F_OK) && errno == ENOENT);
            if (scratch_replacement) {
                check_file(changed_path, scratch_replacement);
                assert(!unlink(changed_path));
            }
            assert(access(STAGE "0000000000000000.tmp", F_OK) && errno == ENOENT);
        }
    }
    scratch_replacement = NULL;
}

static void history_tests(const deneb_print_history_entry_t *entry)
{
    char out[1024];
    assert(!unlink(HISTORY));
    assert(deneb_print_history_read_default_array_or_empty(NULL, 3) == DENEB_HISTORY_INVALID_BUFFER);
    for (size_t n = 0; n < sizeof("[]"); ++n) {
        memset(out, 'x', sizeof(out));
        assert(deneb_print_history_read_default_array_or_empty(out, n) == DENEB_HISTORY_INVALID_BUFFER);
        assert(out[n] == 'x' && (!n || !out[0]));
    }
    assert(!deneb_print_history_read_default_array_or_empty(out, sizeof("[]")));
    assert(!strcmp(out, "[]") && out[sizeof("[]")] == 'x');
    /* The process stopped after quarantining the old file. Neither
     * that file nor the unpublished replacement may be consumed. */
    assert(!deneb_print_history_read_default_array_or_empty(out, sizeof(out)));
    write_file(CORRUPT "000000000000003f", "old history");
    write_file(STAGE "000000000000003f.tmp", "partial");
    assert(deneb_print_history_read_default_array_or_empty(out, sizeof(out)) == DENEB_HISTORY_BLOCKED);
    assert(!strcmp(out, "[]"));
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, entry) < 0);
    assert(access(HISTORY, F_OK) && errno == ENOENT);
    assert(deneb_print_history_read_default_array_or_empty(out, sizeof(out)) == DENEB_HISTORY_BLOCKED);
    check_file(CORRUPT "000000000000003f", "old history");
    check_file(STAGE "000000000000003f.tmp", "partial");
    assert(!unlink(CORRUPT "000000000000003f"));
    assert(!deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, entry));
    assert(!deneb_print_history_read_default_array_or_empty(out, sizeof(out)));
    assert(strstr(out, entry->name));
    check_file(STAGE "000000000000003f.tmp", "partial");
    assert(!unlink(STAGE "000000000000003f.tmp") && !unlink(HISTORY));
    scratch_failure_tests(entry);
    fail_stage_lookup = true;
    scratch_failure_tests(entry);
    fail_stage_lookup = false;
    change = ADD_FILE;
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, entry) < 0);
    check_file(HISTORY, "[]");
    change = SWAP_FILE;
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, entry) < 0);
    check_file("saved", "[]");
    check_file(HISTORY, "[]");
    assert(!unlink("saved"));
    change = SWAP_STAGE;
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, entry) < 0);
    check_file(changed_path, "occupied");
    check_file(HISTORY, "[]");
    /* A stale scratch name left by another attempt must not block us. */
    change = OTHER_WRITER;
    assert(!deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, entry));
    check_file(changed_path, "occupied");
    assert(!unlink(changed_path) && !unlink(HISTORY));

    write_file(HISTORY, "unrelated");
    change = BLOCK_BACKUP;
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, entry) < 0);
    check_file(changed_path, "occupied");
    check_file(HISTORY, "unrelated");
    assert(!unlink(changed_path));
    assert(!deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, entry));
    find_one(CORRUPT "*");
    check_file(changed_path, "unrelated");
    assert(!unlink(changed_path));
    deneb_print_history_read_default_array_or_empty(out, sizeof(out));
    assert(strstr(out, entry->name));

    assert(!truncate(HISTORY, DENEB_PRINT_HISTORY_MAX_BYTES + 1));
    deneb_print_history_read_default_array_or_empty(out, sizeof(out));
    assert(!strcmp(out, "[]"));
    /* Exchange the oversized source just before the quarantine check. */
    change = SWAP_FILE;
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, entry) < 0);
    assert(change == NORMAL && !readers);
    check_file(HISTORY, "[]");
    assert(!unlink(HISTORY) && !rename("saved", HISTORY));
    assert(!deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, entry));
    find_one(CORRUPT "*");
    struct stat st;
    assert(!stat(changed_path, &st) && st.st_size == DENEB_PRINT_HISTORY_MAX_BYTES + 1);
    assert(!unlink(changed_path) && !unlink(HISTORY));

    change = LOSE_AFTER_RENAME;
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, entry) == DENEB_HISTORY_UNCERTAIN);
    removed = false;
    deneb_print_history_read_default_array_or_empty(out, sizeof(out));
    assert(strstr(out, entry->name));
    assert(!link(HISTORY, "alias"));
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, entry) < 0);
    assert(!unlink("alias") && !readers);
    stat_error = true;
    assert(deneb_print_history_read_default_array_or_empty(out, sizeof(out)) == DENEB_HISTORY_UNAVAILABLE);
    assert(strstr(out, entry->name));
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, entry) < 0);
    stat_error = false;
    /* Simulate repeated interrupted writes without assuming ownership of
     * any file the operator already has on the card. */
    for (unsigned i = 0; i < 64; ++i) {
        snprintf(changed_path, sizeof(changed_path), STAGE "%016x.tmp", i);
        write_file(changed_path, "occupied");
    }
    assert(deneb_print_history_read_default_array_or_empty(out, sizeof(out)));
    assert(strstr(out, entry->name));
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, entry) < 0);
    removed = true;
    assert(deneb_print_history_read_default_array_or_empty(out, sizeof(out)) == DENEB_HISTORY_UNAVAILABLE);
    removed = false;
    for (unsigned i = 0; i < 64; ++i) {
        snprintf(changed_path, sizeof(changed_path), STAGE "%016x.tmp", i);
        check_file(changed_path, "occupied");
        assert(!unlink(changed_path));
    }
    assert(!deneb_print_history_read_default_array_or_empty(out, sizeof(out)));
    assert(!deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, entry));
    for (unsigned i = 0; i < 64; ++i) {
        snprintf(changed_path, sizeof(changed_path), CORRUPT "%016x", i);
        write_file(changed_path, "occupied");
    }
    assert(!deneb_print_history_read_default_array_or_empty(out, sizeof(out)));
    assert(!unlink(HISTORY));
    write_file(HISTORY, "malformed");
    int both = DENEB_HISTORY_BLOCKED | DENEB_HISTORY_UNAVAILABLE;
    assert(deneb_print_history_read_default_array_or_empty(out, sizeof(out)) == both);
    assert(!truncate(HISTORY, DENEB_PRINT_HISTORY_MAX_BYTES + 1));
    assert(deneb_print_history_read_default_array_or_empty(out, sizeof(out)) == both);
    for (unsigned i = 0; i < 64; ++i) {
        snprintf(changed_path, sizeof(changed_path), CORRUPT "%016x", i);
        assert(!unlink(changed_path));
    }
    assert(deneb_print_history_read_default_array_or_empty(out, sizeof(out)) == DENEB_HISTORY_UNAVAILABLE);
}

static int fail_sync;
int __real_fsync(int fd);
int __wrap_fsync(int fd)
{
    if (fail_sync && !--fail_sync) {
        errno = EIO;
        return -1;
    }
    int rc = __real_fsync(fd);
    if (!rc && fail_stage_stat && !fail_at_creation)
        failed_stage = fd;
    return rc;
}

static int save_profile(int version)
{
    FILE *file = fopen("upload", "wx");
    assert(file);
    fprintf(file, "<GUID>" GUID "</GUID><version>%d</version>", version);
    assert(!fclose(file));
    char guid[64];
    int saved = 0;
    int rc = deneb_material_catalog_store_uploaded_file("upload", guid, sizeof(guid), &saved);
    assert(access("upload", F_OK) && errno == ENOENT && !readers);
    assert(rc < 0 || (saved == version && !strcmp(guid, GUID)));
    return rc;
}

/* Cura leaves out what the printer names here, so it has to be exactly what
 * the touchscreen can select. */
static void check_builtin_list(const char *body)
{
    char record[128];
    size_t length = 1;
    assert(*body == '[');
    for (size_t i = 0; i < DENEB_PRINT_PROFILE_BUILTIN_COUNT; ++i) {
        const deneb_print_profile_material_choice_t *choice = deneb_print_profile_material_choice(i);
        int n = snprintf(record, sizeof(record), "%s{\"guid\":\"%s\",\"version\":%d}",
                         i ? "," : "", choice->guid, choice->version);
        assert(!strncmp(body + length, record, n));
        length += n;
    }
    assert(!strcmp(body + length, "]"));
}

static void catalog_response_tests(void)
{
    const http_request_t req = { .method = "GET" };
    const int results[] = { DENEB_SD_LEASE_READ_ONLY, DENEB_SD_LEASE_UNAVAILABLE, 0 };
    for (size_t i = 0; i < sizeof(results) / sizeof(results[0]); ++i) {
        lease_error = results[i];
        http_response_t resp;
        api_http_response_init(&resp);
        api_cluster_materials_get(&req, &resp);
        char headers[1024];
        assert(!readers && api_http_serialize_headers(&resp, headers, sizeof(headers)) > 0);
        assert(resp.body && resp.body_len == strlen(resp.body));
        if (lease_error == DENEB_SD_LEASE_READ_ONLY) {
            assert(resp.status_code == 200);
            check_builtin_list(resp.body);
            assert(strstr(headers, "\r\nX-Deneb-Material-Catalog: stock-only\r\n"));
        } else {
            assert(!strstr(headers, "X-Deneb-Material-Catalog:"));
            if (lease_error)
                assert(resp.status_code == 503 && !strstr(resp.body, GUID));
            else
                assert(resp.status_code == 200 && strstr(resp.body, GUID));
        }
        free(resp.body);
    }
}

static void profile_label_tests(void)
{
    const char *bad[][3] = {
        {"Bad\",\"version\":99,\"brand\":\"", "PLA", "Blue"},
        {"Sample", "P\\LA", "Blue"},
        {"Sample", "PLA", "B\nlue"}
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i) {
        FILE *file = fopen("upload", "wx");
        assert(file);
        fprintf(file, "<GUID>" GUID "</GUID><version>2</version>"
                "<brand>%s</brand><material>%s</material><color>%s</color>",
                bad[i][0], bad[i][1], bad[i][2]);
        assert(!fclose(file));
        char guid[64];
        int version;
        assert(!deneb_material_catalog_store_uploaded_file("upload", guid, sizeof(guid), &version));
        assert(access("upload", F_OK) && errno == ENOENT && !readers);
        check_file(RECORD, "{\"guid\":\"" GUID "\",\"version\":2}");
    }
}

static void save_settings(const char *properties, const char *settings, const char *expected)
{
    FILE *file = fopen("upload", "wx");
    assert(file);
    fprintf(file, "<?xml version='1.0'?><fdmmaterial><metadata><name><brand>Sample</brand>"
            "<material>ABS</material><color>Blue</color></name><GUID>" GUID "</GUID>"
            "<version>2</version></metadata><properties>%s</properties>"
            "<settings>%s</settings></fdmmaterial>", properties, settings);
    assert(!fclose(file));
    char guid[64], record[256];
    int version;
    assert(!deneb_material_catalog_store_uploaded_file("upload", guid, sizeof(guid), &version));
    snprintf(record, sizeof(record), "{\"guid\":\"" GUID "\",\"version\":2%s}", expected);
    check_file(RECORD, record);
}

#define TEMP(value) "<setting key=\"print temperature\">" value "</setting>"
#define FOR_PRINTER(settings) "<machine>" \
    "<machine_identifier manufacturer=\"Ultimaker B.V.\" product=\"Ultimaker 2\" />" \
    "<machine_identifier manufacturer=\"Ultimaker B.V.\" product=\"Ultimaker 2+ Connect\"/>" \
    settings "</machine>"
#define NAMES ",\"brand\":\"Sample\",\"type\":\"ABS\",\"color\":\"Blue\""

/* An imported profile keeps its temperature for this printer. */
static void profile_settings_tests(void)
{
    const char *fits = "<density>1.1</density><diameter>2.85</diameter>";
    const char *other = "<machine><machine_identifier product=\"Ultimaker S5\"/>" TEMP("230")
                        "<hotend id=\"0.4 mm\">" TEMP("231") "</hotend></machine>";
    char settings[1024];
    save_settings(fits, "", NAMES);
    save_settings(fits, TEMP(" 240.0 "), NAMES ",\"print_temp\":240");
    save_settings("", TEMP("240"), NAMES ",\"print_temp\":240");
    snprintf(settings, sizeof(settings), TEMP("240") "%s", other);
    save_settings(fits, settings, NAMES ",\"print_temp\":240");
    snprintf(settings, sizeof(settings), TEMP("240") "%s" FOR_PRINTER(TEMP("245")) "%s", other, other);
    save_settings(fits, settings, NAMES ",\"print_temp\":245");
    /* The 0.4 mm nozzle wins, wherever it stands. */
    save_settings(fits, TEMP("240") FOR_PRINTER("<hotend id=\"0.25 mm\">" TEMP("238") "</hotend>"
        "<hotend id='0.4 mm'><setting key=\"hardware compatible\">yes</setting>" TEMP("250")
        "</hotend><hotend id=\"0.8 mm\">" TEMP("255") "</hotend>" TEMP("245")),
        NAMES ",\"print_temp\":250");
    save_settings(fits, TEMP("240") FOR_PRINTER("<hotend id=\"0.4 mm\"/>" TEMP("245")),
                  NAMES ",\"print_temp\":245");
    /* Comments and other settings do not count. */
    save_settings(fits, "<!-- the user's <machine> --" ">" TEMP("240") "<!-- " TEMP("99") " --" ">"
        "<setting key=\"build plate temperature\">80</setting>"
        "<setting key=\"processing temperature graph\"><point flow=\"2\" temperature=\"200\"/></setting>",
        NAMES ",\"print_temp\":240");
    /* XML allows whitespace around the equals sign, and both kinds of quotes. */
    const char *spaced[] = {
        "key = \"print temperature\"", "key ='print temperature' ", "key\t=\r\n\t\"print temperature\"",
        "xkey=\"other\"\nkey= 'print temperature'", "note=\"key='other'\" key=\"print temperature\" more = \"'\"",
    };
    for (size_t i = 0; i < sizeof(spaced) / sizeof(spaced[0]); ++i) {
        snprintf(settings, sizeof(settings), "<setting\n %s>240</setting>", spaced[i]);
        save_settings(fits, settings, NAMES ",\"print_temp\":240");
    }
    save_settings(fits, TEMP("240") "<machine><machine_identifier\tmanufacturer = 'Ultimaker B.V.' product\n=\n"
        "'Ultimaker 2+ Connect' />" TEMP("245") "<hotend id\t= \"0.4 mm\" >" TEMP("250") "</hotend></machine>",
        NAMES ",\"print_temp\":250");
    /* Not the attribute, or not the value */
    const char *near[] = {
        "xkey=\"print temperature\"", "xkey = \"print temperature\"", "key2=\"print temperature\"",
        "ke=\"print temperature\"", "note=' key=\"print temperature\"'", "note=\" key = 'print temperature' \"",
        "key=\"print temperature 2\"", "key=\"print temp\"", "key=\"the print temperature\"",
        "key \"print temperature\"", "key==\"print temperature\"", "key=print temperature", "key=", "key", "=",
    };
    for (size_t i = 0; i < sizeof(near) / sizeof(near[0]); ++i) {
        snprintf(settings, sizeof(settings), TEMP("240") "<setting %s>99</setting>", near[i]);
        save_settings(fits, settings, NAMES ",\"print_temp\":240");
    }
    save_settings(fits, TEMP("240") "<machine><machine_identifier note=\" product='Ultimaker 2+ Connect'\" "
        "product=\"Ultimaker S5\"/>" TEMP("230") "</machine>", NAMES ",\"print_temp\":240");
    const char *bad[] = {TEMP("hot"), TEMP(""), TEMP("-5"), TEMP("0"), TEMP("1000"), TEMP("nan"),
                         TEMP("1111111111111111240"), "<setting key=\"print temperature\"/>240"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i)
        save_settings(fits, bad[i], NAMES);

    /* The same names exist for 1.75 mm. Known to Cura, but not offered. */
    save_settings("<diameter>1.75</diameter>", TEMP("240"), "");
    save_settings("<diameter>3.0</diameter>", TEMP("240"), NAMES ",\"print_temp\":240");
    deneb_material_record_t saved;
    assert(!deneb_material_catalog_lookup(GUID, &saved) && saved.print_temp_c == 240);
    assert(deneb_print_profile_material_print_temp(GUID) == 240);
    assert(!unlink(RECORD));
    write_file(RECORD, "{\"guid\":\"" GUID "\",\"version\":2" NAMES ",\"print_temp\":2400}");
    assert(deneb_material_catalog_lookup(GUID, &saved));
}

static void profile_quota_tests(void)
{
    char path[128], guid[64];
    int version;
    assert(!unlink(RECORD));
    for (unsigned i = 0; i < DENEB_MATERIAL_CARD_LIMIT - 1; ++i) {
        snprintf(path, sizeof(path), "card/" DENEB_MATERIAL_CATALOG_NAME "/%032x.json", i);
        write_file(path, "{}");
    }
    const char *scratch = "card/" DENEB_MATERIAL_CATALOG_NAME "/.import-1234-63";
    const char *others[] = {".import-1234-63.json", ".import-1234-64", ".import-abc-1"};
    write_file(scratch, "partial");
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); ++i) {
        snprintf(path, sizeof(path), "card/" DENEB_MATERIAL_CATALOG_NAME "/%s", others[i]);
        write_file(path, "reserved");
        assert(save_profile(1) < 0); /* A similar prefix alone does not exempt a file. */
        assert(!unlink(path));
    }
    assert(!save_profile(1)); /* Last free entry, even with an interrupted import. */
    check_file(scratch, "partial");
    assert(!unlink(scratch));
    write_file("upload", "<GUID>bbbbbbbb-0000-0000-0000-000000000001</GUID><version>1</version>");
    assert(deneb_material_catalog_store_uploaded_file("upload", guid, sizeof(guid), &version) < 0);
    assert(access("upload", F_OK) && errno == ENOENT && !readers);
    assert(!save_profile(2)); /* Existing entries still accept updates. */
    assert(save_profile(1) < 0);
    for (unsigned i = 0; i < DENEB_MATERIAL_CARD_LIMIT - 1; ++i) {
        snprintf(path, sizeof(path), "card/" DENEB_MATERIAL_CATALOG_NAME "/%032x.json", i);
        assert(!unlink(path));
    }
}

static void profile_publication_tests(void)
{
    fail_sync = 1; /* temporary file */
    assert(save_profile(3) < 0 && !fail_sync);
    check_file(RECORD, "{\"guid\":\"" GUID "\",\"version\":2}");
    fail_sync = 2; /* catalog directory */
    assert(save_profile(3) == DENEB_MATERIAL_UNCONFIRMED && !fail_sync);
    check_file(RECORD, "{\"guid\":\"" GUID "\",\"version\":3}");
    fail_sync = 3; /* card root */
    assert(save_profile(4) == DENEB_MATERIAL_UNCONFIRMED && !fail_sync);
    check_file(RECORD, "{\"guid\":\"" GUID "\",\"version\":4}");
    change = LOSE_AFTER_RENAME;
    assert(save_profile(5) == DENEB_MATERIAL_UNCONFIRMED && removed);
    removed = false;
    check_file(RECORD, "{\"guid\":\"" GUID "\",\"version\":5}");

    assert(!mkdir("usb", 0700) && !mkdir("usb/sub", 0700));
    /* Identical candidates make this independent of directory order.
     * The first save is confirmed, the next is uncertain and the last is skipped. */
    const char *xml = "<GUID>" GUID "</GUID><version>6</version>";
    write_file("usb/sub/a.xml", xml);
    write_file("usb/sub/b.xml", xml);
    write_file("usb/sub/c.xml", xml);
    int count = 0;
    ready = false;
    assert(deneb_material_catalog_import_tree("usb", DENEB_MATERIAL_CATALOG_DIR, 1, &count) < 0);
    assert(!count && !readers);
    ready = true;
    fail_sync = 4; /* second temporary file fails before rename */
    assert(deneb_material_catalog_import_tree("usb", DENEB_MATERIAL_CATALOG_DIR, 1, &count) < 0);
    assert(count == 2 && !readers && !fail_sync);
    count = 0;
    fail_sync = 5;
    assert(deneb_material_catalog_import_tree("usb", DENEB_MATERIAL_CATALOG_DIR, 1,
                                              &count) == DENEB_MATERIAL_UNCONFIRMED);
    assert(count == 1 && !readers && !fail_sync);
    check_file(RECORD, "{\"guid\":\"" GUID "\",\"version\":6}");
    assert(!unlink("usb/sub/a.xml") && !unlink("usb/sub/b.xml") && !unlink("usb/sub/c.xml"));
    assert(!rmdir("usb/sub") && !rmdir("usb"));
}

static void profile_version_tests(void)
{
    const char *alias = "card/" DENEB_MATERIAL_CATALOG_NAME "/" ALIAS_GUID ".json";
    int dir = open("card/" DENEB_MATERIAL_CATALOG_NAME, O_RDONLY | O_DIRECTORY);
    assert(dir >= 0 && !flock(dir, LOCK_EX | LOCK_NB));
    assert(save_profile(2) < 0 && !close(dir));
    assert(!save_profile(2));
    assert(!save_profile(2)); /* equal-version retry */
    assert(save_profile(1) < 0);
    write_file(alias, "{\"guid\":\"" ALIAS_GUID "\",\"version\":7}");
    assert(save_profile(3) < 0);
    assert(!save_profile(8));
    check_file(alias, "{\"guid\":\"" ALIAS_GUID "\",\"version\":8}");
    assert(!unlink(alias));
    deneb_material_record_t saved;
    assert(!deneb_material_catalog_lookup(GUID, &saved) && saved.version == 2);

    /* With only the other spelling present, equal and newer uploads must
     * refresh its labels without creating a second physical record. */
    assert(!unlink(RECORD));
    write_file(alias, "{\"guid\":\"" ALIAS_GUID "\",\"version\":1,"
                      "\"brand\":\"First\",\"type\":\"PLA\",\"color\":\"Blue\"}");
    assert(!save_profile(1) && access(RECORD, F_OK) && errno == ENOENT);
    assert(!deneb_material_catalog_lookup(GUID, &saved));
    assert(!strcmp(saved.guid, ALIAS_GUID) && saved.version == 1 && !saved.brand[0]);
    assert(!save_profile(2) && access(RECORD, F_OK) && errno == ENOENT);
    assert(save_profile(1) < 0);
    check_file(alias, "{\"guid\":\"" ALIAS_GUID "\",\"version\":2}");
    assert(!unlink(alias) && !save_profile(2));
}

int main(void)
{
    char tmp[] = "/tmp/deneb-records-XXXXXX", out[1024];
    assert(mkdtemp(tmp) && !chdir(tmp));
    assert(!mkdir("card", 0700) && !mkdir("flash", 0700));
    deneb_print_history_entry_t entry = {.name = "first.gcode", .state = "finished",
        .started_at = 1, .finished_at = 61};
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, &entry));
    assert(save_profile(1));
    deneb_print_history_read_default_array_or_empty(out, sizeof(out));
    assert(!strcmp(out, "[]") && !readers);
    ready = true;
    assert(deneb_print_history_append_entry("other", &entry));
    leased_history_tests(&entry);
    assert(!deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, &entry));
    assert(!save_profile(1));
    catalog_response_tests();
    entry.name = "next.gcode";
    removed = true;
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, &entry));
    assert(access(HISTORY ".tmp", F_OK) && save_profile(2));
    deneb_print_history_read_default_array_or_empty(out, sizeof(out));
    assert(!strcmp(out, "[]") && !readers);
    removed = false;
    deneb_print_history_read_default_array_or_empty(out, sizeof(out));
    assert(strstr(out, "first.gcode") && !strstr(out, "next.gcode"));
    assert(strstr(out, "\"started_at\":\"1970-01-01T00:00:01Z\""));
    assert(strstr(out, "\"finished_at\":\"1970-01-01T00:01:01Z\""));
    FILE *file = fopen(RECORD, "r");
    assert(file && fgets(out, sizeof(out), file) && strstr(out, "\"version\":1"));
    assert(!fclose(file));
    assert(!deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, &entry));
    profile_version_tests();
    profile_quota_tests();
    profile_label_tests();
    profile_settings_tests();
    assert(!unlink(RECORD) && !save_profile(2));
    profile_publication_tests();
    swap_directory = true;
    assert(save_profile(7) < 0 && !swap_directory);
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
    history_tests(&entry);
    assert(!unlink(HISTORY) && !mkfifo(HISTORY, 0600));
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, &entry));
    assert(!unlink(HISTORY) && !symlink("../flash/target", HISTORY));
    assert(deneb_print_history_append_entry(DENEB_PRINT_HISTORY_PATH, &entry));
    assert(!unlink(HISTORY) && !readers);
    assert(!rmdir("card") && !rmdir("flash") && !chdir("/") && !rmdir(tmp));
    return 0;
}
