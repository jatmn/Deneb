/* SPDX-License-Identifier: MPL-2.0 */
#define _POSIX_C_SOURCE 200809L
#include "system_language.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>

#ifndef DENEB_CLUSTER_UCI_CONFIG_DIR
#define DENEB_CLUSTER_UCI_CONFIG_DIR "/etc/config"
#endif
#ifndef DENEB_CLUSTER_UCI_DELTA_DIR
#define DENEB_CLUSTER_UCI_DELTA_DIR "/tmp/.uci"
#endif
#ifndef DENEB_CLUSTER_UCI_OVERRIDE_DIR
#define DENEB_CLUSTER_UCI_OVERRIDE_DIR "/var/run/uci"
#endif

static const deneb_system_language_choice_t language_choices[] = {
    {"en", "language.en"},
    {"nl", "language.nl"},
    {"de", "language.de"},
    {"fr", "language.fr"},
    {"zh-Hans", "language.zh_Hans"},
    {"en-pirate", "language.en_pirate"},
    {"en-1337", "language.en_1337"},
};

size_t deneb_system_language_choice_count(void)
{
    return sizeof(language_choices) / sizeof(language_choices[0]);
}

const deneb_system_language_choice_t *
deneb_system_language_choice(size_t index)
{
    if (index >= deneb_system_language_choice_count())
        return NULL;
    return &language_choices[index];
}

int deneb_system_language_code_is_valid(const char *code)
{
    size_t i;

    if (!code || !*code)
        return 0;

    for (i = 0; i < deneb_system_language_choice_count(); i++) {
        if (strcmp(language_choices[i].code, code) == 0)
            return 1;
    }

    return 0;
}

void deneb_system_language_copy_or_default(const char *value,
                                           char *out,
                                           size_t out_sz)
{
    size_t len;

    if (!out || out_sz == 0)
        return;

    snprintf(out, out_sz, "%s",
             value && *value ? value : DENEB_SYSTEM_LANGUAGE_DEFAULT);
    len = strlen(out);
    while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r' ||
                       out[len - 1] == ' ' || out[len - 1] == '\t')) {
        out[--len] = '\0';
    }

    if (!deneb_system_language_code_is_valid(out))
        snprintf(out, out_sz, "%s", DENEB_SYSTEM_LANGUAGE_DEFAULT);
}

void deneb_system_language_read(char *out, size_t out_sz)
{
    static const char *const uci_paths[] = {
        DENEB_CLUSTER_UCI_CONFIG_DIR "/deneb",
        DENEB_CLUSTER_UCI_DELTA_DIR "/deneb",
        DENEB_CLUSTER_UCI_OVERRIDE_DIR "/deneb",
    };
    typedef struct {
        dev_t dev;
        ino_t ino;
        off_t size;
        struct timespec ctim;
        int error;
        int present;
    } lang_stamp_t;
    static lang_stamp_t cached_stamps[3];
    static struct timespec cached_at;
    static char cached_lang[16];
    static int cache_valid = 0;
    static int has_valid_lang = 0;
    struct timespec now;
    int clock_ok;
    int unchanged = 1;
    int any_present = 0;
    int stat_complete = 1;
    FILE *f;
    char line[64] = "";
    int got_line = 0;
    int extra_output = 0;
    int terminated = 0;
    int read_error = 0;
    int status = -1;
    int ok = 0;

    if (!out || out_sz == 0)
        return;

    for (size_t i = 0; i < sizeof(uci_paths) / sizeof(uci_paths[0]); i++) {
        struct stat st;
        lang_stamp_t observed = {0};
        if (stat(uci_paths[i], &st) == 0) {
            observed.dev = st.st_dev;
            observed.ino = st.st_ino;
            observed.size = st.st_size;
            observed.ctim = st.st_ctim;
            observed.present = 1;
            any_present = 1;
        } else if (errno != ENOENT && errno != ENOTDIR) {
            observed.error = errno;
            stat_complete = 0;
        }
        if (cached_stamps[i].present != observed.present ||
            cached_stamps[i].dev != observed.dev ||
            cached_stamps[i].ino != observed.ino ||
            cached_stamps[i].size != observed.size ||
            cached_stamps[i].error != observed.error ||
            cached_stamps[i].ctim.tv_sec != observed.ctim.tv_sec ||
            cached_stamps[i].ctim.tv_nsec != observed.ctim.tv_nsec) {
            unchanged = 0;
        }
        cached_stamps[i] = observed;
    }

    clock_ok = clock_gettime(CLOCK_MONOTONIC, &now) == 0;
    if (cache_valid && stat_complete && any_present && unchanged && clock_ok) {
        time_t elapsed = now.tv_sec - cached_at.tv_sec;
        if (now.tv_nsec < cached_at.tv_nsec)
            elapsed--;
        if (elapsed >= 0 && elapsed < 5) {
            snprintf(out, out_sz, "%s", cached_lang);
            return;
        }
    }

    f = popen("LC_ALL=C exec uci get deneb.system.language 2>&1", "r");
    if (f) {
        got_line = fgets(line, sizeof(line), f) != NULL;
        terminated = got_line && strchr(line, '\n') != NULL;
        for (int ch; (ch = fgetc(f)) != EOF;) {
            extra_output = 1;
            if (ch == '\n')
                terminated = 1;
        }
        read_error = ferror(f) != 0;
        status = pclose(f);
    }

    if (!read_error && got_line && status != -1 && WIFEXITED(status)) {
        if (WEXITSTATUS(status) == 0 && terminated) {
            ok = 1;
        } else if (WEXITSTATUS(status) == 1 && !extra_output &&
                   strcmp(line, "uci: Entry not found\n") == 0) {
            line[0] = '\0';
            ok = 1;
        }
    }

    if (!ok) {
        cache_valid = 0;
        snprintf(out, out_sz, "%s",
                 has_valid_lang ? cached_lang : DENEB_SYSTEM_LANGUAGE_DEFAULT);
        return;
    }

    deneb_system_language_copy_or_default(line, cached_lang, sizeof(cached_lang));
    has_valid_lang = 1;
    cache_valid = stat_complete && any_present &&
                  clock_gettime(CLOCK_MONOTONIC, &cached_at) == 0;
    snprintf(out, out_sz, "%s", cached_lang);
}

int deneb_system_language_format_save_command(const char *code,
                                              char *out,
                                              size_t out_sz)
{
    int n;

    if (!deneb_system_language_code_is_valid(code) || !out || out_sz == 0)
        return -1;

    n = snprintf(out, out_sz,
                 "uci -q set deneb.system=system; "
                 "uci -q set deneb.system.language='%s'; "
                 "uci -q commit deneb",
                 code);
    if (n < 0 || n >= (int)out_sz)
        return -1;

    return 0;
}
