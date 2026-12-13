/* SPDX-License-Identifier: MPL-2.0 */
#include "material_browser.h"
#include "print_preview.h"
#include <assert.h>
#include <sys/stat.h>

static const char id[] = "11111111-0000-0000-0000-000000000001";

static void add_material(const char *color)
{
    FILE *file = fopen("fixture.xml", "w");
    assert(file);
    fprintf(file, "<GUID>%s</GUID><version>1</version><name><brand>Sample</brand>"
                  "<material>PLA</material><color>%s</color></name>", id, color);
    assert(!fclose(file));
    char guid[64];
    int version;
    assert(!deneb_material_catalog_store_file("fixture.xml", "profiles", guid, sizeof(guid), &version));
    assert(!strcmp(guid, id) && version == 1);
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
    assert(!symlink("archive.ufp", "sample.gcode"));
    assert(!preview_current("sample.gcode", &preview));
    close(fd);
    assert(!unlink("sample.gcode") && !unlink("archive.ufp"));
    add_material("Blue");
    material_browser_t b;
    browser_load(&b);
    assert(b.count == deneb_print_profile_material_choice_count() + 1);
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
    assert(!deneb_print_profile_format_set_material_command(id, command, sizeof(command)));
    assert(strstr(command, "deneb.system.material_guid"));
    assert(deneb_print_profile_format_set_material_command("bad'guid", command, sizeof(command)) < 0);
    assert(!deneb_print_profile_format_set_nozzle_command("0.4", command, sizeof(command)));
    assert(strstr(command, "deneb.system.nozzle_size"));
    char *response;
    size_t size;
    assert(!deneb_material_catalog_build_response("[{}]", "profiles", &response, &size));
    assert(strstr(response, id) && !strstr(response, "Blue"));
    free(response);
    add_material("Red");
    assert(!browser_current(&b.entries[last]));
    add_material("malformed\"value");
    browser_load(&b);
    assert(b.count == deneb_print_profile_material_choice_count());
    char record[100];
    snprintf(record, sizeof(record), "profiles/%s.json", id);
    assert(!unlink(record));
    assert(!symlink("../fixture.xml", record));
    deneb_material_record_t item;
    assert(deneb_material_catalog_lookup(id, &item));
    assert(!unlink(record) && !rmdir("profiles") && !unlink("fixture.xml"));
    assert(!chdir("/") && !rmdir(directory));
    return 0;
}
