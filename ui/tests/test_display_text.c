/* SPDX-License-Identifier: MPL-2.0 */
/* Text drawn on the touchscreen comes from the locale catalogs. This reads
 * the UI sources and fails on English written straight into the code, which
 * no language file can replace. */
#include "../../common/tests/fixture_host.h"
#include "../src/locale.c"

#include <ctype.h>
#include <dirent.h>

/* A literal inside one of these calls goes to a log, a shell or a comparison. */
static const char *const not_drawn[] = {
    "fprintf", "syslog", "ui_watch_warn", "_Static_assert", "system", "popen", "net_read_command",
    "deneb_background_action_start", "strcmp", "strncmp", "strstr", "memcmp", "sscanf",
};

/* English that stays in the source on purpose. */
static const char *const allowed[] = {
    /* Product, protocol and standard names, and the certification mark. */
    "Deneb", "Deneb RAM", "SSH    %s", "SSH ...", "microSD ...", "Cura API", "WPA2", "WPA3", "SSID",
    " G-code", "github.com/jatmn/Deneb", "South Korea\\nR-R-UVB-2PC",
    /* Units. */
    "%u MiB", "%s    %u MiB  /  %u MiB",
    /* Wi-Fi keyboard legends. */
    "QWERTYUIOP", "ASDFGHJKL@", "ZXCVBNM,/_", "ABC",
    /* Shown only if a catalog breaks the network.save_wifi_fmt template. */
    "Save %s",
    /* Not drawn: process environments, temporary path templates, hex digits, the
     * armor lines of a certificate file and the retired update command. */
    "PATH=/usr/sbin:/usr/bin:/sbin:/bin", "PATH=/sbin:/usr/sbin:/bin:/usr/bin",
    "/deneb-settings-XXXXXX", "/deneb-eth-XXXXXX", "0123456789ABCDEF",
    /* Read back the private UCI directory before committing the reset. */
    "uci -p '%s' -q show ",
    "-----BEGIN CERTIFICATE-----\\n", "-----END CERTIFICATE-----\\n",
    "rm -rf /tmp/update && mkdir -p /tmp/update && ", "tar xf %s -C /tmp/update && ",
    "chmod +x /tmp/update/update.sh && ",
};

/* locale.c holds the English catalog. ui_watch.h only formats log lines. */
static const char *const skipped_files[] = {"locale.c", "ui_watch.h"};

static bool listed(const char *const *list, size_t count, const char *text)
{
    for (size_t i = 0; i < count; ++i)
        if (!strcmp(list[i], text)) return true;
    return false;
}
#define LISTED(list, text) listed(list, sizeof(list) / sizeof(*(list)), text)

/* A word of three letters, with a space or a capital somewhere. Lower-case
 * tokens such as "pass" or "controller_unavailable" are identifiers. */
static bool reads_as_text(const char *text)
{
    bool word = false, marked = false;
    for (int run = 0; *text; ++text) {
        run = isalpha((unsigned char)*text) ? run + 1 : 0;
        word |= run >= 3;
        marked |= *text == ' ' || isupper((unsigned char)*text);
    }
    return word && marked;
}

/* Example data for the host screen captures is never built for a printer. */
static bool stub_only(const char *directive, size_t length)
{
    char *line = strndup(directive, length);
    assert(line);
    bool only = strstr(line, "BACKEND_COMM_STUB") && !strstr(line, "ifndef") &&
                !strstr(line, "!defined(BACKEND_COMM_STUB)") && !strstr(line, "||");
    free(line);
    return only;
}

/* Report each string literal that reads as text, is not a locale key and is
 * not the argument of a call that never draws. Returns how many were found. */
static int scan(const char *name, const char *code)
{
    enum { DEPTH = 64 };
    char calls[DEPTH][48] = {""}, word[48] = "", literal[512];
    bool stub[DEPTH] = {false};
    int depth = 0, nesting = 0, line = 1, found = 0;
    bool line_start = true;

    for (const char *p = code; *p;) {
        if (*p == '\n') {
            line++;
            line_start = true;
            p++;
        } else if (*p == ' ' || *p == '\t' || *p == '\r') {
            p++;
        } else if (p[0] == '/' && p[1] == '*') {
            const char *end = strstr(p + 2, "*/");
            assert(end);
            for (; p < end + 2; ++p) line += *p == '\n';
        } else if (p[0] == '/' && p[1] == '/') {
            p += strcspn(p, "\n");
        } else if (*p == '#' && line_start) {
            const char *directive = p + 1 + strspn(p + 1, " \t");
            if (!strncmp(directive, "define", 6) && (directive[6] == ' ' || directive[6] == '\t')) {
                /* A macro can hold a label that a later call draws. Skip the
                 * name and read its replacement text as code. */
                p = directive + 6 + strspn(directive + 6, " \t");
                while (isalnum((unsigned char)*p) || *p == '_') p++;
                line_start = false;
                continue;
            }
            const char *end = p;
            while (*end && (*end != '\n' || end[-1] == '\\')) line += *end++ == '\n';
            if (!strncmp(directive, "if", 2)) {
                assert(nesting < DEPTH);
                stub[nesting++] = stub_only(directive, (size_t)(end - directive));
            } else if (!strncmp(directive, "el", 2)) {
                assert(nesting > 0);
                stub[nesting - 1] = false;
            } else if (!strncmp(directive, "endif", 5)) {
                assert(nesting > 0);
                nesting--;
            }
            p = end;
        } else if (*p == '\'' || *p == '"') {
            char quote = *p++;
            size_t used = 0;
            for (; *p != quote; ++p) {
                assert(*p && *p != '\n' && used + 2 < sizeof(literal));
                if (*p == '\\') literal[used++] = *p++;
                literal[used++] = *p;
            }
            literal[used] = '\0';
            p++;
            bool hidden = false;
            for (int i = 0; i < nesting; ++i) hidden |= stub[i];
            if (quote == '"' && !hidden && reads_as_text(literal) && find_default(literal) < 0 &&
                !LISTED(allowed, literal) && !(depth && LISTED(not_drawn, calls[depth - 1]))) {
                fprintf(stderr, "%s:%d: \"%s\" is English in the source. Give it a key in "
                        "ui/src/locale.c and ui/locales/*.json and draw locale_get(key), "
                        "or add it to allowed[] in ui/tests/test_display_text.c with the reason.\n",
                        name, line, literal);
                found++;
            }
            word[0] = '\0';
            line_start = false;
        } else if (isalpha((unsigned char)*p) || *p == '_') {
            size_t length = 0;
            while (isalnum((unsigned char)p[length]) || p[length] == '_') length++;
            snprintf(word, sizeof(word), "%.*s", (int)length, p);
            p += length;
            line_start = false;
        } else {
            if (*p == '\\' && p[1] == '\n') {
                /* A continued macro line. */
                line++;
                p += 2;
                continue;
            }
            if (*p == '(') {
                assert(depth < DEPTH);
                snprintf(calls[depth++], sizeof(calls[0]), "%s", word);
            } else if (*p == ')' && depth) {
                depth--;
            } else if (*p == ';') {
                /* No call spans a statement. Recover from brackets split by #if. */
                depth = 0;
            }
            word[0] = '\0';
            line_start = false;
            p++;
        }
    }
    return found;
}

static int scan_directory(const char *path)
{
    DIR *directory = opendir(path);
    assert(directory);
    int found = 0, files = 0;
    for (struct dirent *entry; (entry = readdir(directory));) {
        size_t length = strlen(entry->d_name);
        if (length < 3 || (strcmp(entry->d_name + length - 2, ".c") && strcmp(entry->d_name + length - 2, ".h")) ||
            LISTED(skipped_files, entry->d_name))
            continue;
        char name[512];
        assert(snprintf(name, sizeof(name), "%s/%s", path, entry->d_name) < (int)sizeof(name));
        FILE *file = fopen(name, "r");
        assert(file && !fseek(file, 0, SEEK_END));
        long size = ftell(file);
        char *code = malloc((size_t)size + 1);
        assert(size > 0 && code && !fseek(file, 0, SEEK_SET));
        assert(fread(code, 1, (size_t)size, file) == (size_t)size && !fclose(file));
        code[size] = '\0';
        found += scan(name, code);
        free(code);
        files++;
    }
    assert(!closedir(directory) && files);
    return found;
}

int main(int argc, char **argv)
{
    /* The check itself: three lines hold English to draw, the rest do not. */
    static const char sample[] =
        "/* \"Comment text\" */\n"
        "#include \"Some Header.h\"\n"
        "#define MARKER \"/etc/deneb/setup-v1.complete\"\n"
        "#define TITLE \\\n    \"Check Title\"\n"
        "#define WARN(text) fprintf(stderr, \"Bad value %s\\n\", text)\n"
        "const char *f(lv_obj_t *label, bool lost)\n"
        "{\n"
        "    fprintf(stderr, \"Log line %d\\n\", '\"');\n"
        "    lv_label_set_text(label, locale_get(lost ? \"status.lost\" : \"language.zh_Hans\"));\n"
        "    lv_label_set_text(label, lost ? \"Run checks\" : locale_get(\"menu.status\"));\n"
        "    if (!strcmp(lv_label_get_text(label), \"Printer Name\")) return \"touch-miss\";\n"
        "#if defined(BACKEND_COMM_STUB) && !defined(DENEB_STATUS_ONLY)\n"
        "    lv_label_set_text(label, \"Studio west\");\n"
        "#else\n"
        "    lv_label_set_text_fmt(label, \"%u MiB\", 4u);\n"
        "#endif\n"
        "    return \"Offline\"; // \"Trailing note\"\n"
        "}\n";
    fputs("display-text: the next three reports are the self-check\n", stderr);
    assert(scan("sample.c", sample) == 3);
    /* A continued guard can have a printer-visible alternative far past the first line. */
    const char *guard = fixture_text(256, "if defined(BACKEND_COMM_STUB) \\\n%170s|| defined(DEVICE)", "");
    assert(stub_only(guard, (size_t)(strstr(guard, "||") - guard)));
    assert(!stub_only(guard, strlen(guard)));
    assert(reads_as_text("CONTROLLER") && reads_as_text("Tap   %u ms") && !reads_as_text("%d / 3"));

    assert(argc == 2);
    char screens[512];
    assert(snprintf(screens, sizeof(screens), "%s/screens", argv[1]) < (int)sizeof(screens));
    int found = scan_directory(argv[1]) + scan_directory(screens);
    assert(found == 0);
    return 0;
}
