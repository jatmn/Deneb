/* SPDX-License-Identifier: MPL-2.0 */
#include "admin_settings.h"
#ifdef TEST_PANEL_FINGERPRINT
#include "tls_fingerprint.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
#include <string.h>

#ifdef TEST_PANEL_FINGERPRINT
static volatile sig_atomic_t cancelled;

static void cancel_copy(int signal_number)
{
    (void)signal_number;
    cancelled = 1;
}

/* A save inherits the queue lock the API took before its idle check, so
 * a saved print cannot start during the copy. Nothing else gets a lock. */
static bool queue_reserved(bool save)
{
    if (!save) return fcntl(3, F_GETFD) < 0;
    struct stat held, named;
    int fd = open("tmp/deneb-cluster-print-job.json.lock", O_RDWR | O_CLOEXEC);
    bool ok = fd >= 0 && !fstat(3, &held) && !fstat(fd, &named) &&
              held.st_dev == named.st_dev && held.st_ino == named.st_ino &&
              flock(fd, LOCK_EX | LOCK_NB) && errno == EWOULDBLOCK;
    if (fd >= 0) close(fd);
    return ok;
}

/* Fake USB owner for the installed HTTPS fixture. Only test files in
 * its isolated working directory are ever opened. */
static int usb_reply(char **argv)
{
    if (!getenv("PATH") || !strstr(getenv("PATH"), "/usr/bin")) return 1;
    if (!queue_reserved(!strcmp(argv[1], "--web-usb-save"))) return 1;
    FILE *record = fopen("usb-calls", "a");
    if (!record || fprintf(record, "%s\n%s\n", argv[1], argv[2]) < 0 || fclose(record))
        return 1;
    if (!unlink("usb-timeout")) {
        signal(SIGTERM, unlink("usb-ignore") ? cancel_copy : SIG_IGN);
        sleep(10);
        if (cancelled) unlink("usb-partial");
    }
    FILE *reply = fopen("usb-reply", "rb");
    if (!reply) return 2;
    int code = fgetc(reply);
    char body[4096];
    size_t len = fread(body, 1, sizeof(body), reply);
    fclose(reply);
    return fwrite(body, 1, len, stdout) == len ? code : 1;
}
#endif

/* Exercise the touchscreen switch against the running loopback proxy. */
int main(int argc, char **argv)
{
#ifdef TEST_PANEL_FINGERPRINT
    if (argc == 3 && (!strcmp(argv[1], "--web-usb-list") || !strcmp(argv[1], "--web-usb-save") ||
                      !strcmp(argv[1], "--web-usb-updates") || !strcmp(argv[1], "--web-usb-versions")))
        return usb_reply(argv);
#endif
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
