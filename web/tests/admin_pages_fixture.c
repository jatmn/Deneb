/* SPDX-License-Identifier: MPL-2.0 */
#include "admin_settings.h"
#include <string.h>

/* Exercise the touchscreen switch against the running loopback proxy. */
int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    bool enabled = !strcmp(argv[1], "on");
    return deneb_web_pages_enabled() != !enabled ||
           !deneb_web_pages_set(enabled) || deneb_web_pages_enabled() != enabled;
}
