/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "../src/screens/screen_print.c"
#include <assert.h>

static bool fail_read, remove_candidate;
struct dirent *__real_readdir(DIR *dir);
struct dirent *__wrap_readdir(DIR *dir)
{
    if (fail_read) {
        fail_read = false;
        errno = EIO;
        return NULL;
    }
    struct dirent *entry = __real_readdir(dir);
    if (entry && remove_candidate && !strcmp(entry->d_name, "gone.gcode")) {
        assert(!unlinkat(dirfd(dir), entry->d_name, 0));
        remove_candidate = false;
    }
    return entry;
}

static void check_file_sources(void)
{
    char tmp[] = "/tmp/deneb-print-list-XXXXXX";
    int cwd = open(".", O_RDONLY | O_DIRECTORY);
    assert(cwd >= 0 && mkdtemp(tmp) && !chdir(tmp));
    assert(!mkdir("local", 0700));
    FILE *file = fopen("local/saved.gcode", "wx");
    assert(file && !fclose(file));
    scan_device_files();
    assert(file_count == 1 && !strcmp(file_entries[0].name, "saved.gcode"));
    assert(!mkdir("usb", 0700));
    scan_device_files();
    assert(file_count == 1);
    fail_read = true;
    assert(!strcmp(scan_device_files(), "update.incomplete") && !file_count && !fail_read);
    for (int count = 0; count <= 1; ++count) {
        if (count)
            assert(!close(open("usb/keep.gcode", O_WRONLY | O_CREAT | O_EXCL, 0600)));
        assert(!close(open("usb/gone.gcode", O_WRONLY | O_CREAT | O_EXCL, 0600)));
        remove_candidate = true;
        const char *notice = scan_device_files();
        assert(notice && !strcmp(notice, "update.incomplete") && !remove_candidate);
        assert(file_count == count);
        if (count)
            assert(!strcmp(file_entries[0].name, "keep.gcode") && !unlink("usb/keep.gcode"));
    }
    char name[48];
    for (int i = 0; i <= MAX_FILES; ++i) {
        snprintf(name, sizeof(name), "usb/job%d.gcode", i);
        file = fopen(name, "wx");
        assert(file && !fclose(file));
        if (i + 1 == MAX_FILES)
            assert(!scan_device_files() && file_count == MAX_FILES);
    }
    assert(!strcmp(scan_device_files(), "print.limit") && file_count == MAX_FILES);
    for (int i = 0; i < file_count; ++i)
        assert(!strncmp(file_entries[i].path, "usb/job", 7));
    for (int i = 0; i <= MAX_FILES; ++i) {
        snprintf(name, sizeof(name), "usb/job%d.gcode", i);
        assert(!unlink(name));
    }
    assert(!rmdir("usb"));
    fail_read = true;
    assert(!strcmp(scan_device_files(), "print.local_incomplete") && !file_count && !fail_read);
    assert(!unlink("local/saved.gcode") && !rmdir("local"));
    assert(!fchdir(cwd) && !close(cwd) && !rmdir(tmp));
    free(file_entries);
    file_entries = NULL;
}

int main(void)
{
    check_file_sources();
    assert(locale_init("en") == 0);
    assert(!storage_prompt(DENEB_SD_READY));
    for (int state = DENEB_SD_UNKNOWN; state < DENEB_SD_READY; ++state) {
        const char *message = storage_prompt(state);
        assert(message && !strstr(message, "storage."));
        if (state == DENEB_SD_MISSING || state == DENEB_SD_TOO_SMALL) {
            assert(strstr(message, "Switch off"));
            assert(strstr(message, "4 GB minimum"));
            assert(strstr(message, "8 GB recommended"));
        }
        if (state == DENEB_SD_EMPTY) {
            assert(strstr(message, "Blank card verified"));
            assert(strstr(message, "cannot prepare"));
            assert(strstr(message, "4 GB minimum"));
            assert(strstr(message, "8 GB recommended"));
        }
        if (state == DENEB_SD_CHANGED)
            assert(strstr(message, "No data erased"));
        if (state == DENEB_SD_READ_ONLY || state == DENEB_SD_NO_VOLUME)
            assert(strstr(message, "another microSD card"));
    }
    return 0;
}
