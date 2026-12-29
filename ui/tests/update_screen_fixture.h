/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_UPDATE_SCREEN_FIXTURE_H
#define DENEB_TEST_UPDATE_SCREEN_FIXTURE_H

#include "../../common/tests/fixture_host.h"
#include "binary_fixture.h"
#include "maintenance_fixture.h"

/* An interrupted scan is a valid result on the maintenance page. The
 * installer needs a count before it can offer the files on the stick. */
enum scan_requirement { ALLOW_INTERRUPTED, REQUIRE_COUNT };

static void scan_and_wait(lv_obj_t *scan, int limit, enum scan_requirement expected)
{
    send_click(scan);
    STEP_WHILE(limit, atomic_load(&result) == SCANNING, usleep(1000));
    int found = atomic_load(&result);
    FAIL_FIXTURE_IF(expected == REQUIRE_COUNT ? found < 0 : found == SCANNING,
                    "scan returned %d with a limit of %d polls, expected %s\n",
                    found, limit, expected == REQUIRE_COUNT ? "a file count" : "scan to end");
    screen_update.refresh();
}

static lv_obj_t *visible(void)
{
    lv_obj_t *screen = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_update_layout(screen);
    return screen;
}

/* These screens and test_install_file.c use stand-ins for usign.
 * tools/check-image-update-selftest.sh verifies signatures with OpenSSL
 * and compares with real usign when DENEB_USIGN names its executable. */
static const char trusted_key[] = "untrusted comment: test key\n"
                                  "RWQxMjM0NTY3OGtra2tra2tra2tra2tra2tra2tra2tra2tra2tra2tr\n";

static void usign_exits(int status)
{
    script("usign", fixture_text(64, "cat > /dev/null\nexit %d\n", status));
}

static void legacy_package(const char *name)
{
    char tar[2048] = "update.sh";
    memcpy(tar + 100, "0000644", 7);
    memcpy(tar + 124, "00000000004", 11);
    tar[156] = '0';
    memcpy(tar + 257, "ustar\00000", 8);
    tar_checksum((unsigned char *)tar, 0);
    memcpy(tar + 512, "true", 4);
    write_fixture(name, tar, sizeof(tar));
}

#endif
