/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "../src/locale.c"

#include <assert.h>
#include <ctype.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void check_rejected_locale_path(const char *lang, const char *filename)
{
    FILE *file = fopen(filename, "w");
    assert(file != NULL);
    assert(fputs("{\"menu.status\":\"Unexpected locale\"}", file) >= 0);
    assert(fclose(file) == 0);
    assert(locale_set(lang) == 0);
    assert(strcmp(locale_current(), lang) == 0);
    assert(strcmp(locale_get("menu.status"), "Home") == 0);
    assert(unlink(filename) == 0);
}

static void check_material_guidance(bool english)
{
    const char *replace = locale_get("material.replace");
    const char *stop = locale_get("material.stop");
    assert(strstr(replace, locale_get("material.load_short")) && strstr(replace, stop));
    /* Each instruction names the button as it is labelled. */
    assert(strstr(locale_get("material.load_close"), locale_get("material.load_short")));
    assert(strstr(locale_get("material.unload_feeder"), locale_get("material.unload_short")));
    assert(strstr(locale_get("material.load_running"), locale_get("material.done")));
    assert(strstr(locale_get("material.old_hotter"), locale_get("temp.set")));
    assert(strstr(locale_get("material.insert_material"), locale_get("material.load_change")));
    assert(strstr(locale_get("material.target_too_low"), "170C"));
    const char *heat = locale_get("material.heat_unconfirmed");
    const char *move = locale_get("material.move_unconfirmed");
    const char *cancel = locale_get("material.stop_unconfirmed");
    assert(strcmp(heat, move) && strcmp(heat, cancel) && strcmp(move, cancel));
    assert((!strcmp(move, "Material move could not be confirmed.")) == english);
    char current[128];
    assert(!locale_format_s(current, sizeof(current), "material.current_fmt", "Sample PLA"));
    assert(strstr(current, "Sample PLA"));
}

static void check_light_format(const char *format, bool has_state)
{
    const char *percent = strchr(format, '%');
    if (has_state) {
        assert(percent && !strncmp(percent, "%s", 2));
        percent = strchr(percent + 2, '%');
    }
    assert(percent && !strcmp(percent, "%d%%"));
}

static void check_storage_and_notices(bool english)
{
    /* Formatting erases the card. Reset only removes Deneb's files from it. */
    assert(strstr(locale_get("format.scope"), "microSD"));
    assert(strstr(locale_get("reset.scope"), "Deneb"));
    assert(strstr(locale_get("reset.scope"), "SD"));
    assert(strstr(locale_get("reset.after"), "SSH"));
    assert(strcmp(locale_get("format.confirm"), locale_get("reset.confirm")));
    assert((!strcmp(locale_get("format.confirm"), "Erase and format")) == english);
    assert((!strcmp(locale_get("reset.confirm"), "Erase and reset")) == english);
    assert((!strcmp(locale_get("notice.interrupted_title"), "Print interrupted")) == english);
    char line[256];
    assert(!locale_format_s(line, sizeof(line), "notice.interrupted_progress_fmt", "73%"));
    assert(strstr(line, "73%"));
    assert(!locale_format_ss(line, sizeof(line), "notice.updated_fmt", "2.0", "1.9"));
    const char *current = strstr(line, "2.0"), *previous = strstr(line, "1.9");
    assert(current && previous && current < previous);
}

/* Sized from the compiled table, so new embedded strings keep this at capacity. */
static void test_capacity(void)
{
    enum { EXTRA_SLOTS = LOCALE_SLOTS - EN_DEFAULT_COUNT, LATE = EN_DEFAULT_COUNT - 1 };
    _Static_assert(EXTRA_SLOTS >= 16, "keep room for JSON-only locale keys");
    char key[MAX_KEY_LEN];
    char value[16];

    /* Every default but the last, every reserved JSON-only slot, one excess
     * key, then the last default and a replacement of the first default once
     * the table is full. */
    FILE *file = fopen("capacity.json", "w");
    assert(file != NULL);
    assert(fputc('{', file) == '{');
    for (int i = 0; i < LATE; i++)
        assert(fprintf(file, "\"%s\": \"T%d\",\n", en_defaults[i].key, i) > 0);
    for (int i = 0; i <= EXTRA_SLOTS; i++)
        assert(fprintf(file, "\"capacity.extra_%d\": \"X%d\",\n", i, i) > 0);
    assert(fprintf(file, "\"%s\": \"Late\",\n", en_defaults[LATE].key) > 0);
    assert(fprintf(file, "\"%s\": \"Again\"}", en_defaults[0].key) > 0);
    assert(ftell(file) < MAX_FILE_SIZE);
    assert(fclose(file) == 0);

    assert(locale_set("capacity") == 0);
    for (int i = 1; i < LATE; i++) {
        snprintf(value, sizeof(value), "T%d", i);
        assert(strcmp(locale_get(en_defaults[i].key), value) == 0);
    }
    for (int i = 0; i < EXTRA_SLOTS; i++) {
        snprintf(key, sizeof(key), "capacity.extra_%d", i);
        snprintf(value, sizeof(value), "X%d", i);
        assert(strcmp(locale_get(key), value) == 0);
    }
    snprintf(key, sizeof(key), "capacity.extra_%d", EXTRA_SLOTS);
    assert(locale_get(key) == key);
    assert(strcmp(locale_get(en_defaults[LATE].key), "Late") == 0);
    assert(strcmp(locale_get(en_defaults[0].key), "Again") == 0);

    /* A smaller catalog reuses the first JSON-only slot. */
    assert(locale_set("fixture.custom") == 0);
    assert(strcmp(locale_get("extra.title"), "Extra\n%s and %s") == 0);
    snprintf(key, sizeof(key), "capacity.extra_%d", 0);
    assert(locale_get(key) == key);
    snprintf(key, sizeof(key), "capacity.extra_%d", EXTRA_SLOTS - 1);
    assert(locale_get(key) == key);
    assert(strcmp(locale_get(en_defaults[0].key), "Again") != 0);
    assert(strcmp(locale_get(en_defaults[LATE].key), en_defaults[LATE].val) == 0);
    assert(unlink("capacity.json") == 0);
}

static void test_overlay(void)
{
    char directory[] = "./deneb-locale-XXXXXX";
    int cwd = open(".", O_RDONLY);
    assert(cwd >= 0);
    assert(mkdtemp(directory) != NULL);
    assert(chdir(directory) == 0);

    FILE *file = fopen("fixture.custom.json", "w");
    assert(file != NULL);
    assert(fputs("{\"menu.status\": \"Old value\",\n"
                 "\"menu.status\": \"Home\",\n"
                 "\"menu.settings\": \"Escaped \\\"quote\\\" \\u00c9\",\n"
                 "\"menu.print\": \"Invalid \\u12xz\",\n"
                 "\"extra.title\": \"Extra\\n%s and %s\",\n"
                 "}", file) >= 0);
    assert(fclose(file) == 0);

    assert(locale_init("fixture.custom") == 0);
    assert(strcmp(locale_current(), "fixture.custom") == 0);
    assert(strcmp(locale_get("menu.status"), "Home") == 0);
    const char *settings = locale_get("menu.settings");
    char formatted[64];
    assert(locale_format_ss(formatted, sizeof(formatted), "extra.title", "A", "B") == 0);
    assert(strcmp(formatted, "Extra\nA and B") == 0);
    assert(strcmp(settings, "Escaped \"quote\" É") == 0);
    assert(strcmp(locale_get("menu.print"), "Print from USB") == 0);
    test_capacity();

    assert(symlink("fixture.custom.json", "linked.json") == 0);
    assert(locale_set("linked") == 0);
    assert(strcmp(locale_get("menu.settings"), "Settings") == 0);
    assert(unlink("linked.json") == 0);

    assert(locale_set("en") == 0);
    assert(strcmp(locale_get("menu.settings"), "Settings") == 0);
    const char extra[] = "extra.title";
    assert(locale_get(extra) == extra);
    assert(unlink("fixture.custom.json") == 0);

    assert(mkdir("nested", 0700) == 0);
    check_rejected_locale_path("nested/custom", "nested/custom.json");
    check_rejected_locale_path("nested\\custom", "nested\\custom.json");
    check_rejected_locale_path("nested..custom", "nested..custom.json");
    assert(rmdir("nested") == 0);
    assert(fchdir(cwd) == 0);
    assert(close(cwd) == 0);
    assert(rmdir(directory) == 0);
}

static void check_setup_and_connections(bool english)
{
    const char *trust = locale_get("setup.trust");
    assert(strstr(trust, "SSH") && strstr(trust, "root") && strstr(trust, "(deneb)"));
    assert((!strcmp(locale_get("setup.next"), "Next")) == english);
    assert((!strcmp(locale_get("network.wifi_turning_off"), "Turning WiFi off...")) == english);
    assert((!strcmp(locale_get("digital_factory.unknown"), "No status available")) == english);
    char text[128];
    assert(!locale_format_s(text, sizeof(text), "digital_factory.status_pin_fmt", "001234"));
    assert(strstr(text, "001234"));
    assert(!locale_format_ss(text, sizeof(text), "network.wifi_connected_fmt", "Test %s", "192.0.2.1"));
    assert(strstr(text, "Test %s") && strstr(text, "192.0.2.1"));
}

/* The conversions of a text in order, each from its percent sign to its
 * letter. "%%" is a literal percent sign. */
static void placeholders(const char *text, char *out, size_t size)
{
    size_t used = 0;
    while ((text = strchr(text, '%'))) {
        if (text[1] == '%') {
            text += 2;
            continue;
        }
        do {
            assert(used + 1 < size);
            out[used++] = *text;
        } while (*text && !isalpha((unsigned char)*text++));
    }
    out[used] = '\0';
}

/* A key that is missing, too long for the loader or badly escaped falls back
 * to English on the panel without any error. A changed placeholder prints the
 * wrong value. Read the file itself: the loader drops what it cannot use. */
static void check_catalog(const char *code)
{
    static char text[MAX_FILE_SIZE];
    char name[32];
    snprintf(name, sizeof(name), "%s.json", code);
    FILE *file = fopen(name, "r");
    assert(file);
    size_t size = fread(text, 1, sizeof(text), file);
    assert(size > 0 && size < sizeof(text) && feof(file) && !fclose(file));
    text[size] = '\0';

    int faults = 0;
    for (int i = 0; i < EN_DEFAULT_COUNT; i++) {
        const char *key = en_defaults[i].key, *english = en_defaults[i].val;
        char entry[MAX_KEY_LEN + 8], value[MAX_VAL_LEN], expected[32], actual[32];
        snprintf(entry, sizeof(entry), "\"%s\": \"", key);
        const char *start = strstr(text, entry);
        if (!start) {
            fprintf(stderr, "%s: %s is missing\n", name, key);
            faults++;
            continue;
        }
        start += strlen(entry);
        const char *end = start;
        while (*end && *end != '"')
            end += *end == '\\' && end[1] ? 2 : 1;
        if (!*end || !decode_json_string(start, end, value, sizeof(value))) {
            fprintf(stderr, "%s: %s is longer than %d bytes or not valid JSON text\n",
                    name, key, MAX_VAL_LEN - 1);
            faults++;
            continue;
        }
        placeholders(english, expected, sizeof(expected));
        placeholders(value, actual, sizeof(actual));
        if (strcmp(expected, actual)) {
            fprintf(stderr, "%s: %s has placeholders \"%s\", English has \"%s\"\n",
                    name, key, actual, expected);
            faults++;
        }
        /* en.json is the built-in table in file form. */
        if (!strcmp(code, "en") && strcmp(value, english)) {
            fprintf(stderr, "%s: %s differs from the built-in text\n", name, key);
            faults++;
        }
    }
    /* English has only the built-in table and would show the bare key. */
    locale_catalog_t *loaded = load_catalog(name);
    for (int i = 0; loaded && i < loaded->extra_count; i++, faults++)
        fprintf(stderr, "%s: %s has no built-in text\n", name, loaded->strings + loaded->extra_keys[i]);
    free(loaded);
    assert(!faults);
}

/* The RAM preview and test image text follows the language like the rest. */
static void check_preview_text(bool english)
{
    static const char *const keys[] = {
        "preview.setup_intro", "preview.setup_trust", "preview.home", "preview.status_only",
        "preview.run_checks", "preview.last_temps", "preview.admin_ssh", "preview.admin_web",
        "preview.ssh_off", "preview.ssh_check", "preview.maintenance_off", "check.passed",
        "check.tap_dot", "check.hold_reset", "check.back", "check.timeout",
        "settings.admin", "release.check", "admin.ssh", "admin.on",
        "update.complete", "update.failed", "update.deneb",
    };
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); i++) {
        const char *text = locale_get(keys[i]);
        assert(*text && strcmp(text, keys[i]));
        assert((!strcmp(text, locale_english(keys[i]))) == english);
    }
    /* The log needs the English text whatever language is shown. */
    assert(!strcmp(locale_english("check.timeout"), "Check timed out"));
    const char unknown[] = "check.unknown";
    assert(locale_english(unknown) == unknown);
    char line[64];
    assert(!locale_format_ss(line, sizeof(line), "check.touch_stage_fmt", "2", "5"));
    assert(strstr(line, "2 / 5"));
    assert(!locale_format_s(line, sizeof(line), "network.hostname_fmt", "deneb"));
    assert(strstr(line, "deneb"));
}

int main(int argc, char **argv)
{
    /* idle: the catalog's wording for "when the printer is idle". */
    static const struct { const char *code, *home, *page, *idle; } languages[] = {
        {"en", "Home", "Page", "when idle"},
        {"de", "Startseite", "Seite", "Im Leerlauf"},
        {"en-1337", "H0m3", "P4g3", "wh3n 1dl3"},
        {"en-pirate", "Home Port", "Chart", "when idle"},
        {"fr", "Accueil", "Page", "au repos"},
        {"nl", "Startpagina", "Pagina", "als de printer vrij is"},
        {"zh-Hans", "状态", "#", "空闲"},
    };
    const char key[] = "menu.status";
    assert(locale_get(key) == key);
    test_overlay();

    assert(argc == 2);
    assert(chdir(argv[1]) == 0);
    for (size_t i = 0; i < sizeof(languages) / sizeof(languages[0]); i++) {
        check_catalog(languages[i].code);
        assert(locale_set(languages[i].code) == 0);
        check_preview_text(!strcmp(languages[i].code, "en"));
        check_setup_and_connections(!strcmp(languages[i].code, "en"));
        char material[128];
        assert(locale_format_s(material, sizeof(material), "material.set_fmt", "Sample PLA") == 0);
        assert(strstr(material, "Sample PLA"));
        assert(strcmp(locale_current(), languages[i].code) == 0);
        assert(strcmp(locale_get(key), languages[i].home) == 0);
        check_material_guidance(!strcmp(languages[i].code, "en"));
        assert(strstr(locale_get("usb.busy"), locale_get("menu.print")));
        const char *archive = locale_get("print.archive");
        assert(strstr(archive, "G-code") && strstr(archive, "USB"));
        const char *local = locale_get("print.local_incomplete");
        const char *usb = locale_get("update.incomplete");
        assert(*local && strcmp(local, "print.local_incomplete"));
        assert(*usb && strcmp(usb, "update.incomplete") && strcmp(local, usb));
        bool english = !strcmp(languages[i].code, "en");
        const char *wifi = locale_get("network.wifi_ntp_restart_failed");
        const char *eth = locale_get("network.eth_ntp_restart_failed");
        assert(strcmp(wifi, eth) && strstr(wifi, "NTP") && strstr(eth, "NTP"));
        assert(strstr(wifi, "SSH") && strstr(eth, "SSH"));
        /* The restart advice waits until the printer is idle, as the guides say. */
        assert(strstr(wifi, languages[i].idle) && strstr(eth, languages[i].idle));
        assert((strstr(wifi, "WiFi saved but time sync") != NULL) == english);
        assert((strstr(eth, "Ethernet saved but time sync") != NULL) == english);
        assert((!strcmp(locale_get("error.cleared"), "No fault reported")) == english);
        /* Novelty locales keep the standard English safety instructions. */
        bool plain_advice = !strncmp(languages[i].code, "en", 2);
        const char *bed = locale_get("error.bed");
        assert(*bed && strcmp(bed, "error.bed") && strcmp(bed, locale_get("error.nozzle")));
        assert((strstr(bed, "Invalid bed temperature") != NULL) == plain_advice);
        const char *timeout = locale_get("usb.review_timeout");
        const char *pending = locale_get("usb.review_pending");
        assert(strstr(timeout, locale_get("print.review")) && strcmp(timeout, locale_get("usb.waiting")));
        assert(*pending && strcmp(pending, timeout) && strcmp(pending, "usb.review_pending"));
        assert((!strcmp(timeout, "USB timed out. Tap Review print.")) == english);
        assert((!strcmp(pending, "Waiting for USB to retry review...")) == english);
        assert((!strcmp(locale_get("print.unconfirmed"), "unconfirmed")) == english);
        assert((!strcmp(locale_get("print.failed"), "failed")) == english);
        const char *light = locale_get("frame_lighting.unknown");
        const char *save = locale_get("frame_lighting.save_unknown");
        const char *setting = locale_get("frame_lighting.setting_fmt");
        const char *saved = locale_get("frame_lighting.status_fmt");
        const char *brightness = locale_get("frame_lighting.brightness_fmt");
        check_storage_and_notices(english);
        check_light_format(setting, true);
        check_light_format(saved, true);
        check_light_format(brightness, false);
        assert(strcmp(setting, saved));
        assert((!strcmp(setting, "Setting: %s at %d%%")) == english);
        assert((!strcmp(saved, "Saved: %s at %d%%")) == english);
        assert((!strcmp(brightness, "Brightness: %d%%")) == english);
        assert(*light && *save && strcmp(light, save));
        assert((!strcmp(light, "Light unknown. Choose On or Off.")) == english);
        assert((!strcmp(save, "Save unconfirmed. Choose On or Off.")) == english);
        assert(strcmp(locale_get("print.page"), languages[i].page) == 0);
        assert((!strcmp(local, "Local file scan incomplete")) == english);
        assert((!strcmp(usb, "USB scan incomplete")) == english);
        const char *required = locale_get("print_conflict.required");
        assert((!strcmp(required, "File requires")) == english);
        assert(strcmp(required, locale_get("print_conflict.loaded")));
        assert(strstr(locale_get("print_conflict.expired"), locale_get("print_conflict.close")));
        assert(strstr(locale_get("level.cancel_unconfirmed"), locale_get("print.cancel")));
        if (!strncmp(languages[i].code, "en-", 3)) {
            /* Keep critical advice readable even in the novelty locales. */
            assert(strstr(locale_get("error.power"), "24 V"));
            assert(strstr(locale_get("error.z"), "Do not move or home"));
            assert(strstr(locale_get("error.xy"), "Do not move or home"));
        }
    }

    char formatted[128];
    assert(locale_format_s(formatted, sizeof(formatted), "print.selected_fmt", "A.gcode") == 0);
    assert(strcmp(formatted, "已选择\nA.gcode\n\n开始前请检查材料/喷嘴。") == 0);
    assert(locale_set("missing") == 0);
    assert(strcmp(locale_get(key), "Home") == 0);
    locale_deinit();
    assert(locale_get(key) == key);
    return 0;
}
