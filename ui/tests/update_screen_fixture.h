/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_UPDATE_SCREEN_FIXTURE_H
#define DENEB_TEST_UPDATE_SCREEN_FIXTURE_H

#include "binary_fixture.h"
#include "maintenance_fixture.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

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
    char body[64];
    snprintf(body, sizeof(body), "cat > /dev/null\nexit %d\n", status);
    script("usign", body);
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
