/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_UPDATE_SCREEN_FIXTURE_H
#define DENEB_TEST_UPDATE_SCREEN_FIXTURE_H

#include "binary_fixture.h"
#include "maintenance_fixture.h"

FIXTURE_PROBE(bool warning_color(lv_obj_t *label, uint32_t color),
    FIXTURE_REPLY(label, lv_color_eq(lv_obj_get_style_text_color(label, 0), lv_color_hex(color))))

/* An interrupted scan is a valid result on the maintenance page. The
 * installer needs a count before it can offer the files on the stick. */
enum scan_requirement { ALLOW_INTERRUPTED, REQUIRE_COUNT };

FIXTURE_SEQUENCE(void scan_and_wait(lv_obj_t *scan, int limit, enum scan_requirement expected),
    scan && limit > 0 && screen_update.refresh,
    send_click(scan),
    STEP_WHILE(limit, atomic_load(&result) == SCANNING, usleep(1000));
    int found = atomic_load(&result);
    FAIL_FIXTURE_IF(expected == REQUIRE_COUNT ? found < 0 : found == SCANNING,
                    "scan returned %d with a limit of %d polls, expected %s\n",
                    found, limit, expected == REQUIRE_COUNT ? "a file count" : "scan to end");
    screen_update.refresh())

FIXTURE_ACTION(void usign_exits(int status), status >= 0 && status <= 255,
    script("usign", fixture_text(64, "cat > /dev/null\nexit %d\n", status)))

FIXTURE_SEQUENCE(void legacy_package(const char *name), name,
    unsigned char tar[2048] = {0},
    tar_fields(tar, "update.sh", '0', 4, false);
    tar_checksum(tar, 0);
    memcpy(tar + 512, "true", 4);
    write_fixture(name, tar, sizeof(tar)))

#endif
