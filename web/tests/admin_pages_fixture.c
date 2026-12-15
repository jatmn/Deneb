/* SPDX-License-Identifier: MPL-2.0 */
#include "admin_settings.h"
#ifdef TEST_PANEL_FINGERPRINT
#include "tls_fingerprint.h"
#include <stdio.h>
#endif
#include <string.h>

/* Exercise the touchscreen switch against the running loopback proxy. */
int main(int argc, char **argv)
{
    if (argc != 2) return 2;
#ifdef TEST_PANEL_FINGERPRINT
    if (!strcmp(argv[1], "fingerprint")) {
        uint8_t digest[32];
        char text[TLS_FINGERPRINT_TEXT_SIZE];
        /* Mirror the installed path under the fixture working directory. */
        switch (tls_fingerprint_read("." DENEB_WEB_TLS_DIR, DENEB_WEB_TLS_FILE, digest)) {
        case TLS_FINGERPRINT_ABSENT:
            puts("absent");
            return 0;
        case TLS_FINGERPRINT_OK:
            tls_fingerprint_format(digest, text);
            puts(text);
            return 0;
        default:
            return 1;
        }
    }
#endif
    bool enabled = !strcmp(argv[1], "on");
    return deneb_web_pages_enabled() != !enabled ||
           !deneb_web_pages_set(enabled) || deneb_web_pages_enabled() != enabled;
}
