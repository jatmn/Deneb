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
    char line[160];
    snprintf(line, sizeof(line), "%.*s", (int)length, directive);
    return strstr(line, "BACKEND_COMM_STUB") && !strstr(line, "ifndef") &&
           !strstr(line, "!defined(BACKEND_COMM_STUB)") && !strstr(line, "||");
}

/* Scan a writable copy. Count literals that read as text, are not locale keys and are
 * outside calls that never draw. Report each one on its original source line. */
static int scan(const char *name, char *code)
{
    enum { DEPTH = 64, LITERAL_LIMIT = 512 };
    bool ignored[DEPTH + 1] = {false};
    char word[48] = "";
    bool stub[DEPTH + 1] = {false};
    int depth = 0, nesting = 0, line = 1, found = 0;
    bool line_start = true;

    for (char *p = code; *p;) {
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
            char *directive = p + 1 + strspn(p + 1, " \t");
            if (!strncmp(directive, "define", 6) && (directive[6] == ' ' || directive[6] == '\t')) {
                /* A macro can hold a label that a later call draws. Skip the
                 * name and read its replacement text as code. */
                p = directive + 6 + strspn(directive + 6, " \t");
                while (isalnum((unsigned char)*p) || *p == '_') p++;
                line_start = false;
                continue;
            }
            char *end = p;
            while (*end && (*end != '\n' || end[-1] == '\\')) line += *end++ == '\n';
            if (!strncmp(directive, "if", 2)) {
                assert(nesting < DEPTH);
                stub[nesting + 1] = stub_only(directive, (size_t)(end - directive)) || stub[nesting];
                nesting++;
            } else if (!strncmp(directive, "el", 2)) {
                CHECK_THEN(nesting > 0, stub[nesting] = stub[nesting - 1]);
            } else if (!strncmp(directive, "endif", 5)) {
                CHECK_THEN(nesting > 0, nesting--);
            }
            p = end;
        } else if (*p == '\'' || *p == '"') {
            char quote = *p++;
            char *literal = p;
            for (; *p != quote; ++p) {
                assert(*p && *p != '\n' && p - literal + 2 < LITERAL_LIMIT);
                if (*p == '\\') CHECK_THEN(p[1], p++);
            }
            *p++ = '\0';
            if (quote == '"' && !stub[nesting] && reads_as_text(literal) && find_default(literal) < 0 &&
                !LISTED(allowed, literal) && !ignored[depth]) {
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
            COPY_RECORD(word, p, length < sizeof(word) ? length : 0, '\0');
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
                CHECK_THEN(depth < DEPTH, ignored[++depth] = LISTED(not_drawn, word));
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
    FIXTURE_RESULT(DIR *directory, opendir(path), directory);
    int found = 0, files = 0;
    struct dirent *entry;
    for (errno = 0; (entry = readdir(directory)); errno = 0) {
        size_t length = strlen(entry->d_name);
        if (length < 3 || (strcmp(entry->d_name + length - 2, ".c") && strcmp(entry->d_name + length - 2, ".h")) ||
            LISTED(skipped_files, entry->d_name))
            continue;
        char *name = fixture_text(512, "%s/%s", path, entry->d_name);
        FIXTURE_RESULT(FILE *file, fixture_stream(name, "r"), !fseek(file, 0, SEEK_END));
        FIXTURE_RESULT(long size, ftell(file), size > 0);
        FIXTURE_RESULT(char *code, fixture_alloc((size_t)size + 1), !fseek(file, 0, SEEK_SET));
        FINISH_HANDLE(file, fread(code, 1, (size_t)size, file) == (size_t)size);
        FAIL_FIXTURE_IF(memchr(code, 0, (size_t)size), "embedded NUL in %s\n", name);
        code[size] = '\0';
        found += scan(name, code);
        free(code);
        files++;
    }
    assert(!errno && !closedir(directory) && files);
    return found;
}

int main(int argc, char **argv)
{
    /* The check itself: three lines hold English to draw, the rest do not. */
    static char sample[] =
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
    assert(reads_as_text("CONTROLLER") && reads_as_text("Tap   %u ms") && !reads_as_text("%d / 3"));

    assert(argc == 2);
    char *screens = fixture_text(512, "%s/screens", argv[1]);
    int found = scan_directory(argv[1]) + scan_directory(screens);
    assert(found == 0);
    return 0;
}
