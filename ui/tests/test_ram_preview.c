/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "../src/screens/screen_setup.c"
#include "../src/screens/screen_image_update.c"
static void thumbnail_published(void);
#define DENEB_TEST_THUMBNAIL_PUBLISHED thumbnail_published
#include "../src/screens/screen_print.c"
#include "backend_comm.h"
#include "net_utils.h"
#include "tls_fixture.h"
#include "usb_media.h"

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>

static unsigned inspections;
static bool fail_worker;
/* Exclude normal timeout as a reason for the blocked scan to exit. */
static atomic_bool freeze_deadline, delay_reap;
static _Atomic(pid_t) stalled_pid;
static int wait_error;
static sem_t scan_reaped;
int __real_clock_gettime(clockid_t, struct timespec *);
int __wrap_clock_gettime(clockid_t clock, struct timespec *now)
{
    if (clock == CLOCK_MONOTONIC && atomic_load(&freeze_deadline)) {
        *now = (struct timespec){.tv_sec = 1};
        return 0;
    }
    return __real_clock_gettime(clock, now);
}

pid_t __real_waitpid(pid_t, int *, int);
pid_t __wrap_waitpid(pid_t pid, int *status, int options)
{
    if (options == WNOHANG && wait_error) {
        errno = wait_error;
        wait_error = 0;
        return -1;
    }
    if (options == WNOHANG && (atomic_load(&delay_reap) || pid == atomic_load(&stalled_pid)))
        return 0;
    int result;
    pid_t child = __real_waitpid(pid, &result, options);
    if (child > 0) {
        if (status)
            *status = result;
        if (atomic_load(&freeze_deadline) && child == pid && WIFSIGNALED(result) &&
            WTERMSIG(result) == SIGKILL)
            assert(!sem_post(&scan_reaped));
    }
    return child;
}

static void check_failed_wait(int error)
{
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) {
        alarm(5);
        for (;;)
            pause();
    }
    pid_t pending = 0;
    wait_error = error;
    atomic_store(&delay_reap, true);
    assert(!usb_child_wait(pid, &pending, NULL));
    assert(!wait_error && pending == pid);
    siginfo_t info = {0};
    assert(!waitid(P_PID, pid, &info, WEXITED | WNOWAIT));
    assert(info.si_pid == pid && info.si_code == CLD_KILLED && info.si_status == SIGKILL);
    assert(!usb_child_finished(&pending) && pending == pid);
    atomic_store(&delay_reap, false);
    /* A second failed wait must still reap the exited child. */
    wait_error = error;
    assert(usb_child_finished(&pending) && !pending && !wait_error);
    assert(__real_waitpid(pid, NULL, WNOHANG) < 0 && errno == ECHILD);
}

int __real_pthread_create(pthread_t *, const pthread_attr_t *, void *(*)(void *), void *);
int __wrap_pthread_create(pthread_t *id, const pthread_attr_t *attr,
                          void *(*worker)(void *), void *arg)
{
    return fail_worker ? EAGAIN : __real_pthread_create(id, attr, worker, arg);
}

struct dirent *__real_readdir(DIR *dir);
struct dirent *__wrap_readdir(DIR *dir)
{
    if (!access("hold-scan", F_OK)) {
        assert(!close(open("reading", O_WRONLY | O_CREAT, 0600)));
        sleep(20);
    }
    bool fail_read = !access("fail-read", F_OK);
    errno = 0;
    struct dirent *entry = __real_readdir(dir);
    if (entry && !strcmp(entry->d_name, "gone.gcode")) {
        entry->d_type = DT_REG;
        assert(!unlinkat(dirfd(dir), entry->d_name, 0));
    }
    if (!entry && fail_read)
        errno = EIO;
    return entry;
}
static atomic_bool usb_present;
static atomic_uint mount_id = 10;
unsigned long long usb_media_root(const char *drive, char *path, size_t size)
{
    unsigned expected = atomic_load(&mount_id);
    char id[32];
    snprintf(id, sizeof(id), "%u", expected);
    assert(!strcmp(id, drive) && size >= sizeof("usb"));
    memcpy(path, "usb", sizeof("usb"));
    return expected;
}
/* PENDING is a helper that has not answered yet. FAILED is one that the
 * lookup gave up on. */
#define LATE USB_LOOKUP_PENDING
#define LOST USB_LOOKUP_FAILED
static usb_lookup_t identity = USB_LOOKUP_READY;
/* Whether the last lookup came after a request for a fresh reading, with
 * no other lookup between them. Only a tap may ask for one. */
static bool fresh_wanted, fresh_lookup;
/* The drive that the last lookup had to keep, or 0 for any drive. */
static unsigned long long kept_drive;
/* A second drive with an earlier letter, or 0. A search for any drive finds it. */
static unsigned second_drive;
/* Fail the next lookup only. */
static bool lose_once;
void usb_media_lookup_fresh(void) { fresh_wanted = true; }
usb_lookup_t usb_media_lookup(unsigned long long *drive)
{
    fresh_lookup = fresh_wanted;
    kept_drive = *drive;
    fresh_wanted = false;
    if (lose_once) {
        lose_once = false;
        *drive = 0;
        return LOST;
    }
    /* A late or failed lookup must never be used as evidence that a disk
     * is still present, even if the output holds the last valid sequence. */
    *drive = !usb_present ? 0 : second_drive && *drive != atomic_load(&mount_id) ? second_drive :
             atomic_load(&mount_id);
    return identity;
}
/* Each screen that polls reports its close exactly once. */
static int lookups_ended;
void usb_media_lookup_end(void) { ++lookups_ended; }
bool usb_media_on_mount(int fd)
{
    struct stat st;
    assert(!fstat(fd, &st) && S_ISREG(st.st_mode));
    return access("wrong-file", F_OK) != 0;
}
/* The FAT attributes of the fixture. The drive marks two entries hidden
 * until a marker clears the bit, and cannot read those of a third. */
int usb_media_hidden(int fd)
{
    static const char *const hidden[] = {"usb/System Volume Information", "usb/hidden.gcode"};
    struct stat opened, named;
    assert(!fstat(fd, &opened) && (fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDONLY);
    if (!stat("usb/unreadable.gcode", &named) && named.st_ino == opened.st_ino) {
        errno = EIO;
        return -1;
    }
    for (size_t i = 0; i < sizeof(hidden) / sizeof(*hidden) && access("not-hidden", F_OK); ++i)
        if (!stat(hidden[i], &named) && named.st_ino == opened.st_ino)
            return 1;
    return 0;
}
static unsigned live_checks;
unsigned long long usb_media_id(int fd)
{
    ++live_checks;
    assert(fd >= 0);
    struct stat st;
    if (fd >= 0) {
        if (fstat(fd, &st))
            return 0;
        if (S_ISREG(st.st_mode) && !access("hold-file", F_OK)) {
            assert(!close(open("reading-file", O_CREAT | O_WRONLY, 0600)));
            sleep(20);
        }
        if (!access(S_ISDIR(st.st_mode) ? "wrong-directory" : "wrong-file", F_OK) ||
            (live_checks == 2 && !access("swap-during-scan", F_OK)))
            return atomic_load(&mount_id) + 1;
    }
    return usb_present ? atomic_load(&mount_id) : 0;
}
static deneb_sd_state_t media = DENEB_SD_MISSING;
deneb_sd_state_t deneb_sd_inspect(deneb_sd_info_t *info, bool check_empty)
{
    assert(!check_empty);
    ++inspections;
    /* A mounted partition on an unaccepted card must not appear ready. */
    if (info && media != DENEB_SD_MISSING)
        *info = (deneb_sd_info_t){.sectors = 8192 * 2048, .partitions = 2, .data_partition = 2};
    return media;
}

/* Only link the destinations that a preview menu may offer. */
static lv_obj_t *blank(void) { return ui_create_screen(0, 0, false); }
#define LEAF(id) const screen_ops_t screen_##id = {.name = #id, .create = blank, .show_back = true}
LEAF(status);
LEAF(language);
LEAF(nozzle_size);
static printer_state_t temperatures;
const printer_state_t *backend_get_state(void) { return &temperatures; }
int backend_has_active_print_context(void) { return 0; }
int backend_manual_action_allowed(void) { assert(0); return 0; }
int backend_is_stop_print_inflight(void) { assert(0); return 0; }
static bool link_up;
static bool wired_dhcp;
void net_read_command(char *dst, size_t size, const char *cmd)
{
    const char *result = "";
    if (strstr(cmd, "get system.@system[0].hostname")) result = "Host";
    else if (strstr(cmd, "get wireless.sta.ssid")) result = "Fixture";
    else if (strstr(cmd, "get wireless.radio0.disabled") ||
             strstr(cmd, "get wireless.sta.disabled")) result = "0";
    else if (strstr(cmd, "call network.interface.wwan status") &&
             strstr(cmd, "[\"ipv4-address\"][0].address")) result = link_up ? "radio" : "";
    else if (strstr(cmd, "addr show eth0")) result = link_up ? "192.0.2.42" : "";
    else if (strstr(cmd, "get network.lan.proto")) result = wired_dhcp ? "dhcp" : "static";
    else assert(0);
    snprintf(dst, size, "%s", result);
}
int deneb_ssh_running(void) { return 0; }
int deneb_web_pages_enabled(void) { return 0; }
/* The fixture has no Web service. Only a refused start is exercised. */
static atomic_bool clock_set = true, time_arrives;
bool deneb_web_pages_set(bool enabled)
{
    assert(enabled);
    if (time_arrives)
        clock_set = true;
    return false;
}
bool deneb_clock_is_set(void) { return clock_set; }
extern const screen_ops_t screen_admin;
extern const screen_ops_t screen_temp;
LEAF(about);
LEAF(diagnostics);

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    assert(area && pixels);
    lv_display_flush_ready(display);
}

static lv_obj_t *root(void)
{
    lv_obj_t *page_root = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_update_layout(page_root);
    return page_root;
}

/* A setup page has a title, a card with the text, and a row of buttons. The
 * text needs no scrolling. */
static const char *setup_text(void)
{
    lv_obj_t *content = root();
    assert(lv_obj_get_child_count(content) == 3);
    lv_obj_t *card = lv_obj_get_child(content, 1);
    assert(!lv_obj_get_scroll_bottom(card));
    return lv_label_get_text(lv_obj_get_child(lv_obj_get_child(card, 0), 0));
}

static void step(const char *message, int button)
{
    assert(deneb_setup_active());
    assert(strstr(setup_text(), message));
    lv_obj_send_event(lv_obj_get_child(lv_obj_get_child(root(), -1), button), LV_EVENT_CLICKED, NULL);
}

static int locale_dir = -1, work_dir = -1;
static const char *const translations[] = {"nl", "de", "fr", "zh-Hans", "en-pirate", "en-1337"};

/* LOCALE_DIR is the working directory. Load a catalog from the source tree,
 * then return to the fixture directory. */
static void language(const char *code)
{
    assert(!fchdir(locale_dir) && !locale_set(code) && !fchdir(work_dir));
    assert(!strcmp(code, "en") || strcmp(locale_get("menu.status"), "Home"));
}

/* The preview's own setup text follows the language and fits. */
static void check_setup_text(const char *key)
{
    for (size_t i = 0; i < sizeof(translations) / sizeof(*translations); ++i) {
        language(translations[i]);
        screen_mgr_rebuild_stack();
        assert(!strcmp(setup_text(), locale_get(key)));
        assert(strcmp(setup_text(), locale_english(key)));
    }
    language("en");
    screen_mgr_rebuild_stack();
}

static void select_row(unsigned rows, int row, const char *name)
{
    lv_obj_t *content = root();
    assert(lv_obj_get_child_count(content) == rows);
    lv_obj_send_event(lv_obj_get_child(content, row), LV_EVENT_CLICKED, NULL);
    assert(!strcmp(screen_mgr_current_name(), name));
}

static bool has_text(lv_obj_t *obj, const char *text)
{
    if (lv_obj_check_type(obj, &lv_label_class) && !strcmp(lv_label_get_text(obj), text))
        return true;
    for (unsigned i = 0; i < lv_obj_get_child_count(obj); ++i)
        if (has_text(lv_obj_get_child(obj, i), text))
            return true;
    return false;
}

/* A title label directly followed by its value in the same column. */
static bool has_pair(lv_obj_t *obj, const char *title, const char *value)
{
    for (unsigned i = 0; i < lv_obj_get_child_count(obj); ++i) {
        lv_obj_t *child = lv_obj_get_child(obj, i), *next = lv_obj_get_child(obj, i + 1);
        if (lv_obj_check_type(child, &lv_label_class) && !strcmp(lv_label_get_text(child), title) &&
            next && lv_obj_check_type(next, &lv_label_class) && !strcmp(lv_label_get_text(next), value))
            return true;
        if (has_pair(child, title, value))
            return true;
    }
    return false;
}

/* Only the picker fixture has access to an approved catalog. */
static bool catalog_present, catalog_busy, fail_growth;
static unsigned material_saves;

void *__real_realloc(void *, size_t);
void *__wrap_realloc(void *old, size_t bytes)
{
    if (fail_growth && bytes == (DENEB_PRINT_PROFILE_BUILTIN_COUNT + 32) * sizeof(deneb_material_record_t)) {
        fail_growth = false;
        return NULL;
    }
    return __real_realloc(old, bytes);
}

int deneb_sd_acquire_ready(deneb_sd_lease_t *lease)
{
    if (catalog_busy)
        return DENEB_SD_LEASE_UNAVAILABLE;
    if (!catalog_present)
        return DENEB_SD_LEASE_ABSENT;
    lease->volume = open(".", O_RDONLY | O_DIRECTORY);
    assert(lease->volume >= 0);
    return 0;
}

bool deneb_sd_lease_current(const deneb_sd_lease_t *lease)
{
    return catalog_present && lease->volume >= 0;
}

void deneb_sd_release(deneb_sd_lease_t *lease)
{
    assert(lease->volume >= 0 && !close(lease->volume));
    lease->volume = -1;
}

int deneb_settings_save_planned(deneb_settings_plan_t plan, void *context, char *const assignments[])
{
    char *assignment = assignments[0];
    deneb_print_profile_materials_t now;
    assert(!deneb_print_profile_read_materials(&now) && plan(&now, context) == 1);
    assert(!strcmp(assignment, DENEB_PROFILE_MATERIAL_KEY "=00000020-0000-0000-0000-000000000001"));
    /* The material selected before is still in the nozzle. */
    assert(!strcmp(assignments[1], DENEB_PROFILE_NOZZLE_MATERIAL_KEY
                                   "=0000001f-0000-0000-0000-000000000001") && !assignments[2]);
    FILE *file = fopen("selected-guid", "w");
    assert(file && fprintf(file, "%s\n", strchr(assignment, '=') + 1) > 0 && !fclose(file));
    ++material_saves;
    return 0;
}

static void check_material_pages(void)
{
    const char *path_env = getenv("PATH");
    char *old_path = strdup(path_env ? path_env : "/nonexistent");
    FILE *uci = fopen("uci", "wx");
    assert(old_path && uci);
    fputs("#!/bin/sh\n[ ! -f selected-guid ] || IFS= read -r guid < selected-guid\n"
          "case \"$*\" in\n"
          "'-q get " DENEB_PROFILE_MATERIAL_KEY "') [ \"$guid\" ] && printf '%s\\n' \"$guid\" ;;\n"
          "'-q show " DENEB_PROFILE_SHOW "') echo \"" DENEB_PROFILE_MATERIAL_KEY "='$guid'\" ;;\n"
          "*) exit 2 ;;\nesac\n", uci);
    assert(!fclose(uci) && !chmod("uci", 0700) && !setenv("PATH", ".", 1));
    select_row(3, 2, "material.set");
    lv_obj_t *summary = lv_obj_get_child(root(), 0);
    lv_obj_t *nav = lv_obj_get_child(root(), 1);
    lv_obj_t *up = lv_obj_get_child(nav, 1);
    lv_obj_t *heading = lv_obj_get_child(up, 0);
    assert(lv_label_get_long_mode(heading) == LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *controls = lv_obj_get_child(root(), 2);
    lv_obj_t *back = lv_obj_get_child(controls, 0);
    lv_obj_t *forward = lv_obj_get_child(controls, 2);
    lv_obj_t *reload = lv_obj_get_child(nav, 2);
    lv_obj_t *list = lv_obj_get_child(root(), 3);
    assert(has_text(reload, LV_SYMBOL_REFRESH) && has_text(list, "Generic"));
    assert(lv_obj_is_hidden(up) && has_text(nav, locale_get("material.brand")));
    assert(lv_obj_is_hidden(controls) && !lv_obj_is_hidden(summary));
    assert(has_text(summary, "Current material: Generic PLA"));
    assert(!has_text(root(), locale_get("material.import")));
    assert(lv_obj_has_state(back, LV_STATE_DISABLED) && lv_obj_has_state(forward, LV_STATE_DISABLED));
    assert(!mkdir("profiles", 0700));
    char path[80];
    /* Seventeen brands plus Generic and Ultimaker. Identical colors straddle a page break. */
    for (unsigned i = 0; i <= 32; ++i) {
        snprintf(path, sizeof(path), "profiles/%08x-0000-0000-0000-000000000001.json", i);
        FILE *file = fopen(path, "wx");
        assert(file);
        fprintf(file, "{\"guid\":\"%08x-0000-0000-0000-000000000001\",\"version\":1,"
                      "\"brand\":\"Sample%02u\",\"type\":\"PETG\",\"color\":\"Blue%02u\"}",
                i, i < 16 ? i : 16, i == 32 ? 31 : i);
        assert(!fclose(file));
    }
    catalog_present = true;
    fail_growth = true;
    lv_obj_send_event(reload, LV_EVENT_CLICKED, NULL);
    assert(!fail_growth && has_text(list, "Generic") && has_text(list, locale_get("material.memory")));
    assert(!has_text(root(), locale_get("material.limit")) && !has_text(list, locale_get("storage.unavailable")));
    /* Start with the first of the identically named colors selected. */
    FILE *current = fopen("selected-guid", "wx");
    assert(current && fputs("0000001f-0000-0000-0000-000000000001\n", current) >= 0 && !fclose(current));
    lv_obj_send_event(reload, LV_EVENT_CLICKED, NULL);
    assert(!lv_obj_is_hidden(controls));
    assert(has_text(controls, "1 / 2") && lv_obj_get_child_count(list) == 16);
    assert(!has_text(list, "Sample16") && !lv_obj_has_state(forward, LV_STATE_DISABLED));
    lv_obj_send_event(forward, LV_EVENT_CLICKED, NULL);
    assert(has_text(controls, "2 / 2") && has_text(list, "Sample16"));
    assert(lv_obj_has_state(forward, LV_STATE_DISABLED));
    lv_obj_send_event(lv_obj_get_child(list, -2), LV_EVENT_CLICKED, NULL);
    assert(lv_obj_is_hidden(controls) && has_text(list, "PETG"));
    assert(!lv_obj_is_hidden(up) && has_text(heading, LV_SYMBOL_LEFT "  Sample16"));
    lv_obj_send_event(lv_obj_get_child(list, 0), LV_EVENT_CLICKED, NULL);
    assert(!lv_obj_is_hidden(controls) && has_text(heading, LV_SYMBOL_LEFT "  Sample16 / PETG"));
    assert(has_text(controls, "1 / 2") && lv_obj_get_child_count(list) == 16);
    assert(has_text(list, "Blue16") && has_text(list, "1. Blue31"));
    assert(has_text(lv_obj_get_child(list, -1), LV_SYMBOL_OK) && lv_obj_is_hidden(summary));
    lv_obj_send_event(forward, LV_EVENT_CLICKED, NULL);
    assert(lv_obj_get_child_count(list) == 1 && has_text(controls, "2 / 2"));
    assert(has_text(list, "2. Blue31") && !has_text(list, LV_SYMBOL_OK));
    lv_obj_send_event(lv_obj_get_child(list, 0), LV_EVENT_CLICKED, NULL);
    assert(!material_saves && has_text(root(), "Sample16\nPETG\n2. Blue31"));
    screen_mgr_pop(); /* Back keeps the same color page. */
    assert(!material_saves && has_text(controls, "2 / 2"));
    lv_obj_send_event(lv_obj_get_child(list, 0), LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(lv_obj_get_child(root(), -1), LV_EVENT_CLICKED, NULL);
    const char *selection = "Current material: Sample16 PETG / 2. Blue31";
    assert(material_saves == 1 && has_text(list, LV_SYMBOL_OK) && lv_obj_is_hidden(summary));
    lv_obj_send_event(back, LV_EVENT_CLICKED, NULL);
    assert(has_text(list, "1. Blue31") && !has_text(list, LV_SYMBOL_OK));
    assert(!lv_obj_is_hidden(summary) && has_text(summary, selection));
    lv_obj_send_event(forward, LV_EVENT_CLICKED, NULL);
    assert(has_text(list, "2. Blue31") && has_text(list, LV_SYMBOL_OK) && lv_obj_is_hidden(summary));
    lv_obj_send_event(up, LV_EVENT_CLICKED, NULL);
    assert(!lv_obj_is_hidden(summary) && has_text(summary, selection));
    lv_obj_send_event(up, LV_EVENT_CLICKED, NULL);
    assert(has_text(controls, "2 / 2") && has_text(list, "Sample16"));
    lv_obj_send_event(back, LV_EVENT_CLICKED, NULL);
    assert(has_text(controls, "1 / 2") && !has_text(list, "Sample16"));
    lv_obj_send_event(reload, LV_EVENT_CLICKED, NULL);
    assert(has_text(summary, selection) && has_text(controls, "1 / 2"));
    catalog_present = false;
    lv_obj_send_event(reload, LV_EVENT_CLICKED, NULL);
    assert(material_saves == 1 && lv_obj_is_hidden(controls));
    assert(lv_obj_get_child_count(list) == 2 && has_text(list, "Generic") && has_text(list, "Ultimaker"));
    assert(!has_text(summary, selection));
    assert(has_text(root(), locale_get("material.current_unknown")));
    deneb_material_guid_t saved;
    deneb_print_profile_read_loaded_material_guid(saved, sizeof(saved));
    assert(!strcmp(saved, "00000020-0000-0000-0000-000000000001"));
    catalog_present = catalog_busy = true;
    lv_obj_send_event(reload, LV_EVENT_CLICKED, NULL);
    const char *warning = locale_get("storage.unavailable");
    assert(has_text(list, warning) && has_text(list, "Generic"));
    lv_obj_send_event(lv_obj_get_child(list, 1), LV_EVENT_CLICKED, NULL);
    assert(has_text(list, warning) && has_text(list, "PLA"));
    lv_obj_send_event(lv_obj_get_child(list, 1), LV_EVENT_CLICKED, NULL);
    assert(has_text(list, warning) && has_text(list, "Generic"));
    catalog_busy = false;
    lv_obj_send_event(reload, LV_EVENT_CLICKED, NULL);
    assert(material_saves == 1 && has_text(summary, selection));
    assert(!has_text(list, warning) && !has_text(list, locale_get("material.memory")));
    catalog_present = false;
    assert(!setenv("PATH", old_path, 1) && !unlink("uci") && !unlink("selected-guid"));
    free(old_path);
    for (unsigned i = 0; i <= 32; ++i) {
        snprintf(path, sizeof(path), "profiles/%08x-0000-0000-0000-000000000001.json", i);
        assert(!unlink(path));
    }
    assert(!rmdir("profiles"));
    screen_mgr_pop();
}

static void write_certificate(const char *data)
{
    FILE *file = fopen("tls/server.pem", "w");
    assert(file && fputs(data, file) >= 0 && !fclose(file));
}

/* Network reads the certificate again each time it opens. */
static void check_certificate_card(const char *title)
{
    assert(!mkdir("tls", 0700));
    write_certificate(tls_fixture);
    screen_mgr_pop();
    select_row(9, 2, "settings.network");
    assert(has_pair(root(), title, tls_fixture_display));
    write_certificate("-----BEGIN CERTIFICATE-----\nnot base64\n-----END CERTIFICATE-----\n");
    screen_mgr_pop();
    select_row(9, 2, "settings.network");
    assert(has_pair(root(), title, locale_get("network.web_cert_invalid")));
    assert(!has_text(root(), tls_fixture_display));
    assert(!unlink("tls/server.pem") && !rmdir("tls"));
}

static void locked(int row, const char *key)
{
    lv_obj_t *button = lv_obj_get_child(root(), row);
    assert(lv_obj_has_state(button, LV_STATE_DISABLED));
    assert(has_text(button, locale_get(key)));
    assert(has_text(button, locale_get("preview.locked")));
    const char *name = screen_mgr_current_name();
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
    assert(!strcmp(screen_mgr_current_name(), name));
}

static void check_temperatures(void)
{
    temperatures = (printer_state_t){.connected = true, .nozzle_temp_cur = 27, .bed_temp_cur = 22};
    select_row(7, 3, "menu.temp");
    assert(has_text(root(), "27\u00b0C") && has_text(root(), "22\u00b0C"));
    assert(has_text(root(), locale_get("preview.read_only")));
    assert(!has_text(root(), locale_get("temp.set")) && !has_text(root(), locale_get("temp.cooldown")));
    temperatures.nozzle_temp_missing = true;
    screen_temp.refresh();
    assert(!has_text(root(), "27\u00b0C") && has_text(root(), "22\u00b0C"));
    temperatures.has_error = true;
    screen_temp.refresh();
    assert(has_text(root(), locale_get("preview.fault")) && has_text(root(), "22\u00b0C"));
    snprintf(temperatures.error_key, sizeof(temperatures.error_key), "controller_unavailable");
    screen_temp.refresh();
    assert(!has_text(root(), "22\u00b0C") && has_text(root(), locale_get("status.lost")));
    temperatures.has_error = false;
    temperatures.connected = false;
    screen_temp.refresh();
    assert(!has_text(root(), "22\u00b0C") && has_text(root(), locale_get("status.lost")));
    screen_mgr_pop();
}

/* Use a real deadline even when the child supervisor's clock is frozen. */
static long long test_ms(void)
{
    struct timespec now;
    assert(!__real_clock_gettime(CLOCK_MONOTONIC, &now));
    return now.tv_sec * 1000LL + now.tv_nsec / 1000000;
}

static void wait_step(long long deadline, const screen_ops_t *screen)
{
    assert(test_ms() < deadline);
    usleep(2000);
    if (screen)
        screen->refresh();
}

static void wait_for_signal(sem_t *signal)
{
    long long deadline = test_ms() + 5000;
    while (sem_trywait(signal)) {
        assert(errno == EAGAIN || errno == EINTR);
        wait_step(deadline, NULL);
    }
}

static void wait_for_marker(const char *name)
{
    long long deadline = test_ms() + 5000;
    while (access(name, F_OK)) {
        assert(errno == ENOENT || errno == EINTR);
        wait_step(deadline, NULL);
    }
}

static void finish_scan(void)
{
    long long deadline = test_ms() + DENEB_USB_TIMEOUT_MS + 5000;
    while (has_text(root(), locale_get("update.scanning")))
        wait_step(deadline, &screen_print);
}

static void finish_delayed_scan(void)
{
    finish_scan();
    assert(has_text(root(), locale_get("usb.waiting")));
    screen_print.refresh();
    assert(has_text(root(), locale_get("usb.waiting")));
    atomic_store(&delay_reap, false);
    long long deadline = test_ms() + 5000;
    while (has_text(root(), locale_get("usb.waiting")))
        wait_step(deadline, &screen_print);
    assert(has_text(root(), locale_get("update.incomplete")));
}

static void check_usb_review(void)
{
    /* The preview reads the USB fixture without preparing a microSD card.
     * Only the spawned reviewer can find the fixture UCI. */
    assert(!setenv("PATH", "/nonexistent", 1));
    FILE *uci = fopen("uci", "wx");
    assert(uci);
    assert(fprintf(uci, "#!/bin/sh\ncase \"$*\" in\n"
                   "'-q show " DENEB_PROFILE_SHOW "') echo \"" DENEB_PROFILE_MATERIAL_KEY "='%s'\" ;;\n"
                   "'-q get " DENEB_PROFILE_SECTION "nozzle_size') echo 0.6 ;;\n"
                   "*) exit 1 ;;\nesac\n", deneb_print_profile_material_choice(2)->guid) > 0);
    assert(!fclose(uci) && !chmod("uci", 0700));
    /* The first USB screen after boot can open before the identity helper
     * has started. The page keeps scanning for as many refreshes as that
     * takes. It never reports a result for a late lookup. */
    identity = LATE;
    select_row(7, 1, "menu.print");
    for (int i = 0; i < 8; ++i) {
        assert(!scanning && retry_listing && has_text(root(), locale_get("update.scanning")));
        assert(!has_text(root(), locale_get("update.incomplete")));
        assert(!has_text(root(), locale_get("preview.no_usb")));
        screen_print.refresh();
    }
    /* A lookup that fails must not leave the page saying that it is
     * scanning. It says that the scan is incomplete, while the lookups
     * fail or the next one is late, and keeps the load queued: the result
     * appears by itself as soon as a lookup answers. */
    for (int i = 0; i < 4; ++i) {
        identity = i == 3 ? LATE : LOST;
        screen_print.refresh();
        assert(!scanning && retry_listing && has_text(root(), locale_get("update.incomplete")));
        assert(!has_text(root(), locale_get("update.scanning")));
        assert(!has_text(root(), locale_get("preview.no_usb")));
    }
    identity = USB_LOOKUP_READY;
    screen_print.refresh();
    assert(!retry_listing && !has_text(root(), locale_get("update.incomplete")));
    assert(has_text(root(), locale_get("preview.no_usb")));
    assert(has_text(root(), locale_get("preview.read_only")));
    assert(has_text(root(), locale_get("print.review")));
    assert(!has_text(root(), locale_get("print.pause")) && !has_text(root(), locale_get("print.stop")));
    assert(!mkdir("usb", 0700));
    FILE *file = fopen("usb/test.gcode", "wx");
    assert(file && fputs("; material_guid: 11111111-1111-1111-1111-111111111111\n"
                         "; nozzle_size: 0.4\n", file) >= 0 && !fclose(file));
    assert(!symlink("test.gcode", "usb/link.gcode"));
    lv_obj_t *refresh = lv_obj_get_child(lv_obj_get_child(root(), 0), -1);
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    assert(!has_text(root(), "test.gcode"));
    assert(!close(open("hold-scan", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    assert(!sem_init(&scan_reaped, 0, 0));
    atomic_store(&freeze_deadline, true);
    usb_present = true;
    screen_print.refresh();
    wait_for_marker("reading");
    identity = LATE;
    screen_print.refresh();
    assert(scanning && !discard_scan && !atomic_load(&scan.cancel));
    identity = USB_LOOKUP_READY;
    screen_print.refresh();
    assert(has_text(root(), locale_get("update.scanning")));
    /* Closing Print ends its lookups, so the next screen never receives
     * an answer that this one asked for. */
    int ended = lookups_ended;
    screen_mgr_pop();
    assert(lookups_ended == ended + 1);
    /* Leaving Print must cancel and reap the scan before we reopen it. */
    wait_for_signal(&scan_reaped);
    atomic_store(&freeze_deadline, false);
    assert(!unlink("reading"));
    select_row(7, 1, "menu.print");
    refresh = lv_obj_get_child(lv_obj_get_child(root(), 0), -1);
    /* An unattended scan must time out too. */
    finish_scan();
    assert(has_text(root(), locale_get("update.incomplete")));
    assert(!unlink("hold-scan") && !unlink("reading"));
    /* Keep waitpid pending past the worker's cleanup budget. No tap
     * should be needed to clear the waiting notice after the child exits. */
    atomic_store(&delay_reap, true);
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_delayed_scan();
    atomic_store(&delay_reap, true);
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(has_text(root(), locale_get("usb.waiting")));
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    assert(has_text(root(), locale_get("usb.waiting")));
    atomic_store(&delay_reap, false);
    long long until = test_ms() + 5000;
    while (!has_text(root(), "test.gcode"))
        wait_step(until, &screen_print);
    assert(has_text(root(), "test.gcode") && !has_text(root(), locale_get("usb.waiting")));
    atomic_store(&delay_reap, true);
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(has_text(root(), locale_get("usb.waiting")));
    usb_present = false;
    screen_print.refresh();
    assert(has_text(root(), locale_get("preview.no_usb")));
    /* The removed disk's reader is still stuck. A new disk must work
     * without waiting for it, and the old reader must stay tracked. */
    pid_t first_reader = scan.pending;
    assert(first_reader > 0);
    atomic_store(&stalled_pid, first_reader);
    atomic_store(&delay_reap, false);
    ++mount_id;
    usb_present = true;
    screen_print.refresh();
    finish_scan();
    assert(has_text(root(), "test.gcode") && retired_reader == first_reader && !scan.pending);
    /* Stop at two readers, even if the disk changes again. Releasing
     * the older slot should service the queued request automatically. */
    atomic_store(&delay_reap, true);
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    pid_t second_reader = scan.pending;
    assert(second_reader > 0 && second_reader != first_reader);
    ++mount_id;
    screen_print.refresh();
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    assert(!scanning && retry_listing && has_text(root(), locale_get("usb.waiting")));
    assert(retired_reader == first_reader && scan.pending == second_reader);
    atomic_store(&stalled_pid, second_reader);
    atomic_store(&delay_reap, false);
    until = test_ms() + 5000;
    while (!has_text(root(), "test.gcode"))
        wait_step(until, &screen_print);
    assert(retired_reader == second_reader && !scan.pending && !retry_listing);
    assert(__real_waitpid(first_reader, NULL, WNOHANG) < 0 && errno == ECHILD);
    atomic_store(&stalled_pid, 0);
    until = test_ms() + 5000;
    while (retired_reader)
        wait_step(until, &screen_print);
    assert(__real_waitpid(second_reader, NULL, WNOHANG) < 0 && errno == ECHILD);
    assert(has_text(root(), "test.gcode"));
    assert(!close(open("wrong-directory", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(has_text(root(), locale_get("update.incomplete")) && !has_text(root(), "test.gcode"));
    assert(!unlink("wrong-directory"));
    /* Both candidates precede the requested page, regardless of directory order. */
    assert(!close(open("usb/gone.gcode", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    struct scan_info skipped;
    assert(scan_print_files("usb", "", file_entries, atomic_load(&mount_id), MAX_FILES, &skipped) < 0);
    assert(access("usb/gone.gcode", F_OK) && errno == ENOENT);
    assert(!close(open("usb/gone.gcode", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(access("usb/gone.gcode", F_OK) && errno == ENOENT);
    assert(has_text(root(), locale_get("update.incomplete")) && !has_text(root(), "test.gcode"));
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(has_text(root(), "test.gcode"));
    const char *long_name = "usb/abcdefghijklmnopqrstuvwxyz-abcdefghijklmnopqrstuvwxyz-too-long.gcode";
    file = fopen(long_name, "wx");
    assert(file && !fclose(file));
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(has_text(root(), locale_get("update.incomplete")) && !unlink(long_name));
    const char *invalid[] = { "usb/\x80.gcode", "usb/\xc0\x80.ufp", "usb/\xe2\x82.gcode",
                              "usb/\xed\xa0\x80.ufp", "usb/\xf4\x90\x80\x80.gcode" };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        assert(!close(open(invalid[i], O_CREAT | O_EXCL | O_WRONLY, 0600)));
        lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
        finish_scan();
        assert(has_text(root(), locale_get("update.incomplete")) && !has_text(root(), "test.gcode"));
        assert(!unlink(invalid[i]));
    }
    assert(!close(open("usb/caf\u00e9-\u661f-\U0001f31f.gcode", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(has_text(root(), "caf\u00e9-\u661f-\U0001f31f.gcode"));
    assert(!unlink("usb/caf\u00e9-\u661f-\U0001f31f.gcode"));
    char path[48];
    /* test.gcode plus 31 numbered jobs exactly fill the list. */
    for (int i = 1; i < 32; ++i) {
        snprintf(path, sizeof(path), "usb/test%d.gcode", i);
        file = fopen(path, "wx");
        assert(file && !fclose(file));
    }
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(lv_obj_get_child_count(lv_obj_get_child(root(), 1)) == 32);
    assert(!more_files && !file_offset);
    /* The extra job can appear anywhere in readdir order. */
    assert(!close(open("usb/extra.gcode", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    lv_obj_t *overflow = lv_obj_get_child(root(), 1);
    assert(lv_obj_get_child_count(overflow) == 34 && has_text(overflow, "Page 1"));
    assert(!has_text(overflow, locale_get("update.incomplete")));
    assert(file_count == MAX_FILES && more_files);
    print_file_entry_t first[MAX_FILES];
    memcpy(first, file_entries, sizeof(first));
    lv_obj_send_event(file_buttons[0], LV_EVENT_CLICKED, NULL);
    assert(selected_idx == 0);
    lv_obj_t *pager = lv_obj_get_child(overflow, -1);
    assert(lv_obj_has_state(lv_obj_get_child(pager, 0), LV_STATE_DISABLED));
    /* Even if Next itself meets a failed lookup, retain the page without
     * reading a directory until a fresh identity matches the disk. The
     * page says that the scan is incomplete meanwhile, not that it is
     * scanning, and loads by itself once a lookup answers. */
    identity = LATE;
    screen_print.refresh();
    identity = LOST;
    lv_obj_send_event(lv_obj_get_child(pager, -1), LV_EVENT_CLICKED, NULL);
    assert(fresh_lookup && retry_listing && !scanning && !file_count && file_offset == MAX_FILES);
    assert(has_text(overflow, locale_get("update.incomplete")));
    assert(!has_text(overflow, locale_get("update.scanning")));
    screen_print.refresh();
    identity = LATE;
    screen_print.refresh();
    assert(retry_listing && !scanning && !file_count && file_offset == MAX_FILES);
    assert(has_text(overflow, locale_get("update.incomplete")));
    assert(!has_text(overflow, locale_get("preview.no_usb")));
    /* Review has no rows to act on and reports its own failed lookup on
     * the status line. That report goes too when the page loads. */
    identity = LOST;
    lv_obj_send_event(lv_obj_get_child(root(), 3), LV_EVENT_CLICKED, NULL);
    assert(has_text(status_msg, locale_get("update.incomplete")));
    assert(retry_listing && !retry_review && file_offset == MAX_FILES);
    identity = USB_LOOKUP_READY;
    screen_print.refresh();
    assert(scanning && !*lv_label_get_text(status_msg));
    assert(!has_text(root(), locale_get("update.incomplete")));
    finish_scan();
    assert(selected_idx == -1 && !selected_name[0] && !selected_path[0]);
    assert(file_count == 1 && !more_files && has_text(overflow, "Page 2"));
    lv_obj_send_event(file_buttons[0], LV_EVENT_CLICKED, NULL);
    /* Review during a late lookup is kept, not reported as a failure.
     * Choosing a file again withdraws it: no review starts afterwards. */
    identity = LATE;
    lv_obj_send_event(lv_obj_get_child(root(), 3), LV_EVENT_CLICKED, NULL);
    assert(retry_review && !scanning && selected_idx == 0 && file_offset == MAX_FILES);
    assert(!has_text(root(), locale_get("update.incomplete")));
    lv_obj_send_event(file_buttons[0], LV_EVENT_CLICKED, NULL);
    assert(!retry_review);
    identity = USB_LOOKUP_READY;
    screen_print.refresh();
    assert(!scanning && !strcmp(screen_mgr_current_name(), "menu.print"));
    assert(file_count == 1 && has_text(overflow, "Page 2"));
    for (int i = 0; i < MAX_FILES; ++i)
        assert(strcmp(first[i].name, file_entries[0].name));
    pager = lv_obj_get_child(overflow, 0);
    assert(lv_obj_has_state(lv_obj_get_child(pager, -1), LV_STATE_DISABLED));
    lv_obj_send_event(lv_obj_get_child(pager, 0), LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(file_count == MAX_FILES && more_files && has_text(overflow, "Page 1"));
    for (int i = 0; i < MAX_FILES; ++i)
        assert(!strcmp(first[i].name, file_entries[i].name));
    /* A late identity reply on Next must not hide the timed-out reader.
     * Reaping it preserves the offset even if the last job disappears. */
    lv_obj_send_event(file_buttons[0], LV_EVENT_CLICKED, NULL);
    atomic_store(&delay_reap, true);
    lv_obj_send_event(lv_obj_get_child(root(), 3), LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(scan.pending && has_text(status_msg, locale_get("usb.review_timeout")));
    identity = LATE;
    lv_obj_send_event(lv_obj_get_child(lv_obj_get_child(overflow, 0), -1), LV_EVENT_CLICKED, NULL);
    assert(retry_listing && !scanning && file_offset == MAX_FILES);
    assert(has_text(overflow, locale_get("usb.waiting")));
    assert(!has_text(overflow, locale_get("update.scanning")));
    identity = LOST;
    screen_print.refresh();
    assert(scan.pending && retry_listing && file_offset == MAX_FILES);
    assert(has_text(overflow, locale_get("usb.waiting")));
    identity = USB_LOOKUP_READY;
    screen_print.refresh();
    assert(scan.pending && !scanning && has_text(overflow, locale_get("usb.waiting")));
    assert(!unlink("usb/extra.gcode"));
    atomic_store(&delay_reap, false);
    until = test_ms() + 5000;
    while (retry_listing)
        wait_step(until, &screen_print);
    finish_scan();
    assert(!file_count && has_text(overflow, "Page 2") && has_text(overflow, locale_get("print.no_files")));
    assert(!has_text(overflow, locale_get("update.incomplete")));
    assert(!close(open("usb/extra.gcode", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    lv_obj_send_event(lv_obj_get_child(lv_obj_get_child(overflow, 0), 0), LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(file_count == MAX_FILES && more_files && !file_offset);
    /* Never continue a page walk on a replacement mount. */
    ++mount_id;
    lv_obj_send_event(lv_obj_get_child(lv_obj_get_child(overflow, 0), -1), LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(file_count == MAX_FILES && !file_offset && has_text(overflow, "Page 1"));
    /* The same rule holds when the replacement arrives during a late lookup. */
    identity = LATE;
    lv_obj_send_event(lv_obj_get_child(lv_obj_get_child(overflow, 0), -1), LV_EVENT_CLICKED, NULL);
    assert(has_text(overflow, locale_get("update.scanning")));
    identity = LOST;
    screen_print.refresh();
    assert(retry_listing && !scanning && file_offset == MAX_FILES);
    assert(has_text(overflow, locale_get("update.incomplete")));
    assert(!has_text(overflow, locale_get("update.scanning")));
    ++mount_id;
    identity = USB_LOOKUP_READY;
    screen_print.refresh();
    assert(scanning && !has_text(overflow, locale_get("update.incomplete")));
    finish_scan();
    assert(file_count == MAX_FILES && !file_offset && has_text(overflow, "Page 1"));
    /* Confirmed removal drops a queued page and clears the pager. */
    identity = LATE;
    lv_obj_send_event(lv_obj_get_child(lv_obj_get_child(overflow, 0), -1), LV_EVENT_CLICKED, NULL);
    identity = LOST;
    screen_print.refresh();
    assert(retry_listing && !scanning && file_offset == MAX_FILES);
    usb_present = false;
    identity = USB_LOOKUP_READY;
    screen_print.refresh();
    assert(!retry_listing && !scanning && !file_offset && !file_count);
    assert(has_text(overflow, locale_get("preview.no_usb")));
    usb_present = true;
    assert(!unlink("usb/extra.gcode"));
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(lv_obj_get_child_count(lv_obj_get_child(root(), 1)) == 32);
    assert(!more_files && !file_offset);
    assert(!close(open("fail-read", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(!has_text(root(), "test.gcode") && has_text(root(), locale_get("update.incomplete")));
    assert(lv_obj_get_child_count(lv_obj_get_child(root(), 1)) == 1);
    assert(!unlink("fail-read"));
    for (int i = 1; i < 32; ++i) {
        snprintf(path, sizeof(path), "usb/test%d.gcode", i);
        assert(!unlink(path));
    }
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    lv_obj_t *list = lv_obj_get_child(root(), 1);
    assert(lv_obj_get_child_count(list) == 1 && has_text(list, "test.gcode"));
    lv_obj_send_event(lv_obj_get_child(list, 0), LV_EVENT_CLICKED, NULL);
    lv_obj_t *review = lv_obj_get_child(root(), 3);
    /* A replacement drive with the same filename needs a fresh selection. */
    ++mount_id;
    lv_obj_send_event(review, LV_EVENT_CLICKED, NULL);
    assert(!strcmp(screen_mgr_current_name(), "menu.print"));
    finish_scan();
    assert(has_text(root(), locale_get("print.select_usb_file")));
    lv_obj_send_event(lv_obj_get_child(list, 0), LV_EVENT_CLICKED, NULL);
    ++mount_id;
    screen_print.refresh();
    finish_scan();
    assert(has_text(root(), locale_get("print.select_usb_file")));
    lv_obj_send_event(lv_obj_get_child(list, 0), LV_EVENT_CLICKED, NULL);
    assert(!close(open("hold-file", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    atomic_store(&freeze_deadline, true);
    lv_obj_send_event(review, LV_EVENT_CLICKED, NULL);
    wait_for_marker("reading-file");
    assert(has_text(root(), locale_get("update.scanning")));
    atomic_store(&freeze_deadline, false);
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(!strcmp(screen_mgr_current_name(), "menu.print") && has_text(root(), "test.gcode"));
    assert(!unlink("hold-file") && !unlink("reading-file"));
    assert(!sem_destroy(&scan_reaped));
    lv_obj_send_event(lv_obj_get_child(list, 0), LV_EVENT_CLICKED, NULL);
    atomic_store(&delay_reap, true);
    lv_obj_send_event(review, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(scan.pending && !retry_review && has_text(root(), "USB timed out. Tap Review print."));
    assert(!has_text(root(), locale_get("usb.waiting")));
    lv_obj_send_event(review, LV_EVENT_CLICKED, NULL);
    screen_print.refresh();
    assert(retry_review && !scanning && scan.pending);
    assert(has_text(root(), "Waiting for USB to retry review..."));
    /* A late lookup keeps that request. It starts once the reader has gone. */
    identity = LATE;
    screen_print.refresh();
    assert(retry_review && !scanning && scan.pending && selected_idx == 0);
    identity = USB_LOOKUP_READY;
    atomic_store(&delay_reap, false);
    until = test_ms() + 5000;
    while (retry_review)
        wait_step(until, &screen_print);
    finish_scan();
    assert(!strcmp(screen_mgr_current_name(), "print.review"));
    assert(has_text(root(), locale_get("print.requirements")));
    screen_mgr_pop();
    assert(!strcmp(screen_mgr_current_name(), "menu.print") && has_text(list, "test.gcode"));
    assert(!close(open("wrong-file", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    lv_obj_send_event(review, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(has_text(root(), locale_get("print.changed")));
    assert(!has_text(root(), locale_get("print.requirements")));
    screen_mgr_pop();
    assert(!unlink("wrong-file"));
    /* Refresh during a late lookup is kept, never reported as a failure.
     * The rows go, the page says that it is scanning, and the list is read
     * again when the helper answers. The tap asks for a reading of its
     * own; the refreshes that wait for it must not, or none would finish. */
    identity = LATE;
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    assert(fresh_lookup && retry_listing && !scanning && !has_text(list, "test.gcode"));
    for (int i = 0; i < 4; ++i) {
        assert(has_text(root(), locale_get("update.scanning")));
        assert(!has_text(root(), locale_get("update.incomplete")));
        screen_print.refresh();
        assert(!fresh_lookup && !kept_drive && retry_listing && !scanning);
    }
    /* When that lookup fails instead, the page must not go on saying that
     * it is scanning. It says that the scan is incomplete and keeps the
     * Refresh, also while the next lookup is late. */
    identity = LOST;
    screen_print.refresh();
    identity = LATE;
    for (int i = 0; i < 2; ++i) {
        assert(retry_listing && !scanning && has_text(root(), locale_get("update.incomplete")));
        assert(!has_text(root(), locale_get("update.scanning")));
        screen_print.refresh();
    }
    /* Then the list is read without another tap, and the report goes. The
     * drive that answered is the chosen one again, although it is the same. */
    identity = USB_LOOKUP_READY;
    screen_print.refresh();
    assert(scanning && !retry_listing && !has_text(root(), locale_get("update.incomplete")));
    second_drive = 999;
    screen_print.refresh();
    assert(kept_drive == mount_id && listed_drive == mount_id);
    second_drive = 0;
    finish_scan();
    assert(has_text(list, "test.gcode") && !has_text(root(), locale_get("update.incomplete")));
    /* The same for a Refresh whose own lookup fails. A second Refresh
     * during the next late lookup says that it is scanning again. */
    identity = LOST;
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    assert(retry_listing && !scanning && !has_text(list, "test.gcode"));
    assert(has_text(root(), locale_get("update.incomplete")));
    assert(!has_text(root(), locale_get("update.scanning")));
    identity = LATE;
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    assert(retry_listing && has_text(root(), locale_get("update.scanning")));
    assert(!has_text(root(), locale_get("update.incomplete")));
    identity = USB_LOOKUP_READY;
    screen_print.refresh();
    assert(scanning);
    finish_scan();
    assert(has_text(list, "test.gcode") && !has_text(root(), locale_get("update.incomplete")));
    /* A second drive does not disturb a scan. Another Refresh that stops the
     * scan finds it, whether the lookup answers at once or late. */
    for (int late = 0; late < 2; ++late) {
        assert(!close(open("hold-scan", O_CREAT | O_EXCL | O_WRONLY, 0600)));
        lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
        wait_for_marker("reading");
        second_drive = 999;
        screen_print.refresh();
        assert(scanning && !discard_scan && kept_drive == mount_id);
        identity = late ? LATE : USB_LOOKUP_READY;
        lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
        assert(scanning && discard_scan && !kept_drive);
        assert(!unlink("hold-scan") && !unlink("reading"));
        identity = USB_LOOKUP_READY;
        finish_scan();
        assert(listed_drive == second_drive && has_text(list, "test.gcode"));
        /* The first drive appears again once this one has gone. */
        second_drive = 0;
        screen_print.refresh();
        finish_scan();
        assert(listed_drive == mount_id && has_text(list, "test.gcode"));
    }
    /* A lookup that fails during a scan stops it. The page says that the
     * scan is incomplete, not that it is scanning. As soon as a lookup
     * answers it is scanning again, and reads the list. */
    assert(!close(open("hold-scan", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    wait_for_marker("reading");
    identity = LOST;
    screen_print.refresh();
    assert(scanning && discard_scan && has_text(root(), locale_get("update.incomplete")));
    assert(!has_text(root(), locale_get("update.scanning")));
    assert(!unlink("hold-scan") && !unlink("reading"));
    /* The operator asked for no other drive, so a second one is no answer. */
    second_drive = 999;
    identity = USB_LOOKUP_READY;
    screen_print.refresh();
    assert(kept_drive == mount_id);
    assert(has_text(root(), locale_get("update.scanning")));
    assert(!has_text(root(), locale_get("update.incomplete")));
    finish_scan();
    assert(has_text(list, "test.gcode") && !has_text(root(), locale_get("update.incomplete")));
    /* Review during a late lookup is kept too. A lookup that fails drops
     * it, with the rows that can no longer be trusted, and says so. */
    lv_obj_send_event(lv_obj_get_child(list, 0), LV_EVENT_CLICKED, NULL);
    identity = LATE;
    lv_obj_send_event(review, LV_EVENT_CLICKED, NULL);
    assert(retry_review && !scanning && selected_idx == 0);
    assert(has_text(status_msg, locale_get("update.scanning")));
    identity = LOST;
    screen_print.refresh();
    assert(!retry_review && !scanning && !has_text(list, "test.gcode"));
    assert(has_text(status_msg, locale_get("update.incomplete")));
    assert(has_text(list, locale_get("update.incomplete")) && retry_listing);
    identity = USB_LOOKUP_READY;
    screen_print.refresh();
    finish_scan();
    assert(!strcmp(screen_mgr_current_name(), "menu.print") && has_text(list, "test.gcode"));
    assert(listed_drive == mount_id);
    second_drive = 0;
    /* A replacement drive drops it as well: its list appears instead. */
    lv_obj_send_event(lv_obj_get_child(list, 0), LV_EVENT_CLICKED, NULL);
    identity = LATE;
    lv_obj_send_event(review, LV_EVENT_CLICKED, NULL);
    assert(retry_review);
    ++mount_id;
    identity = USB_LOOKUP_READY;
    screen_print.refresh();
    assert(!retry_review && selected_idx == -1 && !scan.name[0]);
    finish_scan();
    assert(!strcmp(screen_mgr_current_name(), "menu.print") && has_text(list, "test.gcode"));
    assert(has_text(root(), locale_get("print.select_usb_file")));
    /* Refresh withdraws it and reads the list again. */
    lv_obj_send_event(lv_obj_get_child(list, 0), LV_EVENT_CLICKED, NULL);
    identity = LATE;
    lv_obj_send_event(review, LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    assert(!retry_review && retry_listing && !scanning && !kept_drive);
    identity = USB_LOOKUP_READY;
    screen_print.refresh();
    assert(scanning && !scan.name[0]);
    finish_scan();
    assert(!strcmp(screen_mgr_current_name(), "menu.print") && has_text(list, "test.gcode"));
    /* Without a selection there is nothing to keep. */
    identity = LATE;
    lv_obj_send_event(review, LV_EVENT_CLICKED, NULL);
    assert(!retry_review && has_text(status_msg, locale_get("print.select_first")));
    /* Closing the screen cancels it: the reopened list starts no review. */
    lv_obj_send_event(lv_obj_get_child(list, 0), LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(review, LV_EVENT_CLICKED, NULL);
    assert(retry_review);
    screen_mgr_pop();
    assert(!retry_review);
    identity = USB_LOOKUP_READY;
    select_row(7, 1, "menu.print");
    refresh = lv_obj_get_child(lv_obj_get_child(root(), 0), -1);
    list = lv_obj_get_child(root(), 1);
    review = lv_obj_get_child(root(), 3);
    screen_print.refresh();
    /* The list can be complete by now. A review would have named its file. */
    assert(!scan.name[0]);
    finish_scan();
    assert(!strcmp(screen_mgr_current_name(), "menu.print") && has_text(list, "test.gcode"));
    /* Kept through any number of late refreshes, the review starts at the
     * first one that confirms the same drive. The tap asks for a reading
     * of its own, like every tap here. The refreshes that wait do not. */
    lv_obj_send_event(lv_obj_get_child(list, 0), LV_EVENT_CLICKED, NULL);
    identity = LATE;
    lv_obj_send_event(review, LV_EVENT_CLICKED, NULL);
    assert(fresh_lookup && kept_drive == mount_id);
    for (int i = 0; i < 6; ++i) {
        assert(retry_review && !scanning && selected_idx == 0);
        assert(!has_text(root(), locale_get("update.incomplete")));
        screen_print.refresh();
        assert(!fresh_lookup && kept_drive == mount_id);
    }
    identity = USB_LOOKUP_READY;
    screen_print.refresh();
    assert(!retry_review && scanning && !strcmp(scan.name, "test.gcode"));
    until = test_ms() + 5000;
    while (!atomic_load(&scan.done))
        wait_step(until, NULL);
    identity = LATE;
    screen_print.refresh();
    assert(scanning && !strcmp(screen_mgr_current_name(), "menu.print"));
    identity = USB_LOOKUP_READY;
    finish_scan();
    assert(!strcmp(screen_mgr_current_name(), "print.review"));
    assert(has_text(root(), locale_get("print.requirements")));
    assert(has_pair(root(), "Installed", "Generic PETG   /   0.6"));
    assert(has_pair(root(), "File requires", "Unknown   /   0.4"));
    /* The fixture has no preview, so the review shows the fallback frame. */
    assert(!picture.data && has_text(root(), locale_get("print.no_preview")));
    assert(has_text(root(), locale_get("print_conflict.title")));
    assert(has_text(root(), locale_get("preview.read_only")));
    assert(!has_text(root(), locale_get("print.start")));
    assert(!has_text(root(), locale_get("print_conflict.continue")));
    /* A late lookup keeps the review open, however long it stays late.
     * Only a failed one closes it and clears the rows behind it. */
    identity = LATE;
    for (int i = 0; i < 8; ++i) {
        screen_review.refresh();
        assert(kept_drive == mount_id && !strcmp(screen_mgr_current_name(), "print.review"));
    }
    identity = USB_LOOKUP_READY;
    screen_review.refresh();
    assert(!strcmp(screen_mgr_current_name(), "print.review"));
    identity = LATE;
    screen_review.refresh();
    assert(!strcmp(screen_mgr_current_name(), "print.review"));
    identity = LOST;
    ended = lookups_ended;
    screen_review.refresh();
    /* The review returns to its own list, which keeps polling. */
    assert(lookups_ended == ended);
    assert(!strcmp(screen_mgr_current_name(), "menu.print") && !has_text(root(), "test.gcode"));
    assert(!has_text(root(), locale_get("preview.no_usb")) && !scanning && retry_listing);
    identity = USB_LOOKUP_READY;
    screen_print.refresh();
    finish_scan();
    lv_obj_send_event(lv_obj_get_child(list, 0), LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(review, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(!strcmp(screen_mgr_current_name(), "print.review"));
    /* One failed lookup closes the review even when the list behind it
     * then gets an answer. The list does not keep its rows as if nothing
     * had happened: it says why, and reads the drive again by itself. */
    lose_once = true;
    screen_review.refresh();
    assert(!lose_once && !strcmp(screen_mgr_current_name(), "menu.print"));
    assert(!has_text(root(), "test.gcode") && retry_listing && !scanning);
    assert(has_text(root(), locale_get("update.incomplete")));
    screen_print.refresh();
    assert(scanning && !has_text(root(), locale_get("update.incomplete")));
    finish_scan();
    assert(has_text(list, "test.gcode") && !has_text(root(), locale_get("update.incomplete")));
    lv_obj_send_event(lv_obj_get_child(list, 0), LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(review, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(!strcmp(screen_mgr_current_name(), "print.review"));
    usb_present = false;
    screen_review.refresh();
    assert(!strcmp(screen_mgr_current_name(), "menu.print"));
    assert(!has_text(root(), "test.gcode"));
    /* Each folder scan and review runs in a fresh child. A replacement
     * stick must start at the root, even if it has the same nested job. */
    assert(!mkdir("usb/Parts", 0700));
    assert(!rename("usb/test.gcode", "usb/Parts/Macro Lens.gcode"));
    /* Open Print from USB with a stick in while the helper is still late.
     * The list appears when it answers, without a tap. */
    screen_mgr_pop();
    usb_present = true;
    identity = LATE;
    select_row(7, 1, "menu.print");
    for (int i = 0; i < 8; ++i) {
        screen_print.refresh();
        assert(!scanning && !file_count && has_text(root(), locale_get("update.scanning")));
        assert(!has_text(root(), locale_get("update.incomplete")));
    }
    /* Lookups that fail say so, and the list still appears without a tap. */
    identity = LOST;
    for (int i = 0; i < 3; ++i) {
        screen_print.refresh();
        assert(!scanning && !file_count && retry_listing);
        assert(has_text(root(), locale_get("update.incomplete")));
        assert(!has_text(root(), locale_get("update.scanning")));
    }
    /* A screen opened again while they still fail reports it again. */
    screen_mgr_pop();
    select_row(7, 1, "menu.print");
    assert(retry_listing && has_text(root(), locale_get("update.incomplete")));
    assert(!has_text(root(), locale_get("update.scanning")));
    identity = USB_LOOKUP_READY;
    screen_print.refresh();
    assert(scanning && !has_text(root(), locale_get("update.incomplete")));
    finish_scan();
    assert(!has_text(root(), locale_get("update.incomplete")));
    refresh = lv_obj_get_child(lv_obj_get_child(root(), 0), -1);
    list = lv_obj_get_child(root(), 1);
    review = lv_obj_get_child(root(), 3);
    assert(has_text(list, "Parts") && !has_text(list, "Macro Lens.gcode"));
    /* Windows marks System Volume Information hidden, and a job can be
     * hidden too. Neither is listed. The attribute decides, not the name:
     * without it both are ordinary entries. */
    assert(!mkdir("usb/System Volume Information", 0700));
    assert(!close(open("usb/hidden.gcode", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    assert(!close(open("usb/shown.gcode", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(file_count == 2 && has_text(list, "Parts") && has_text(list, "shown.gcode"));
    assert(!has_text(list, "System Volume Information") && !has_text(list, "hidden.gcode"));
    assert(!has_text(root(), locale_get("update.incomplete")));
    assert(!close(open("not-hidden", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(file_count == 4 && has_text(list, "System Volume Information") && has_text(list, "hidden.gcode"));
    assert(!unlink("not-hidden"));
    /* An entry whose attributes cannot be read is never taken as visible.
     * The preview shows no list that it could not check. */
    assert(!close(open("usb/unreadable.gcode", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(!file_count && has_text(root(), locale_get("update.incomplete")));
    assert(!has_text(list, "shown.gcode") && !has_text(list, "unreadable.gcode"));
    assert(!unlink("usb/unreadable.gcode") && !unlink("usb/hidden.gcode") && !unlink("usb/shown.gcode"));
    assert(!rmdir("usb/System Volume Information"));
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(file_count == 1 && has_text(list, "Parts"));
    /* A folder tap that meets a failed lookup says that the scan is
     * incomplete. The folder stays chosen and opens by itself when a
     * lookup answers. */
    identity = LOST;
    lv_obj_send_event(lv_obj_get_child(list, 0), LV_EVENT_CLICKED, NULL);
    assert(fresh_lookup && retry_listing && !scanning && !strcmp(folder, "Parts/"));
    for (int i = 0; i < 2; ++i) {
        assert(has_text(list, locale_get("update.incomplete")));
        assert(!has_text(list, locale_get("update.scanning")));
        screen_print.refresh();
    }
    identity = USB_LOOKUP_READY;
    screen_print.refresh();
    assert(scanning && !retry_listing && !has_text(root(), locale_get("update.incomplete")));
    finish_scan();
    assert(has_text(list, LV_SYMBOL_UP) && has_text(list, "Macro Lens.gcode"));
    assert(!has_text(root(), locale_get("update.incomplete")));
    lv_obj_send_event(lv_obj_get_child(list, 1), LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(review, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(has_text(root(), "Parts/Macro Lens.gcode") && has_text(root(), locale_get("preview.read_only")));
    assert(!has_text(root(), locale_get("print.import")) && !has_text(root(), locale_get("print.start")));
    screen_mgr_pop();
    assert(!rename("usb/Parts/Macro Lens.gcode", "usb/Parts/test.ufp"));
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    finish_scan();
    lv_obj_send_event(lv_obj_get_child(list, 0), LV_EVENT_CLICKED, NULL);
    finish_scan();
    lv_obj_send_event(lv_obj_get_child(list, 1), LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(review, LV_EVENT_CLICKED, NULL);
    finish_scan();
    assert(has_text(root(), "Parts/test.ufp") && has_text(root(), locale_get("print.archive")));
    assert(!has_text(root(), locale_get("print.import")) && !has_text(root(), locale_get("print.start")));
    assert(!rename("usb/Parts/test.ufp", "usb/Parts/Macro Lens.gcode"));
    ++mount_id;
    screen_review.refresh();
    finish_scan();
    assert(!strcmp(screen_mgr_current_name(), "menu.print") && has_text(list, "Parts"));
    assert(!has_text(list, LV_SYMBOL_UP) && !selected_path[0]);
    usb_present = false;
    assert(!rename("usb/Parts/Macro Lens.gcode", "usb/test.gcode") && !rmdir("usb/Parts"));
    assert(!unlink("usb/link.gcode") && !unlink("usb/test.gcode") && !rmdir("usb"));
    assert(!unlink("uci"));
    lv_obj_send_event(refresh, LV_EVENT_CLICKED, NULL);
    assert(has_text(root(), locale_get("preview.no_usb")) && !has_text(root(), "test.gcode"));
    screen_mgr_pop();
}

static sem_t published, resume_worker;
static bool pause_publication;

/* Stop inside read_result after publishing the fully received buffer,
 * before the worker tests cancellation and tries to reclaim it. */
static void thumbnail_published(void)
{
    if (pause_publication) {
        assert(!sem_post(&published));
        wait_for_signal(&resume_worker);
    }
}

static void *receive_thumbnail(void *arg)
{
    assert(read_result(*(int *)arg));
    return NULL;
}

static void check_thumbnail_exit(void)
{
    int pair[2];
    assert(!scanning && !socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair));
    static const unsigned char pixels[116 * 116 * 2] = {1};
    print_preview_t data = {0};
    memcpy(scan.name, "job.ufp", sizeof("job.ufp"));
    assert(!sem_init(&published, 0, 0) && !sem_init(&resume_worker, 0, 0));
    assert(send(pair[0], &data, sizeof(data), 0) == sizeof(data));
    assert(send(pair[0], pixels, sizeof(pixels), 0) == sizeof(pixels));
    scanning = pause_publication = true;
    atomic_store(&scan.cancel, false);
    pthread_t worker;
    assert(!pthread_create(&worker, NULL, receive_thumbnail, &pair[1]));
    wait_for_signal(&published);
    assert(atomic_load(&scan.pixels) && !atomic_load(&scan.cancel));
    print_destroy();
    assert(!atomic_load(&scan.pixels) && atomic_load(&scan.cancel));
    assert(!sem_post(&resume_worker) && !pthread_join(worker, NULL));
    assert(!atomic_load(&scan.pixels));
    scanning = pause_publication = false;
    assert(!sem_destroy(&published) && !sem_destroy(&resume_worker));

    /* Also cover completed, already cancelled and thumbnail-less results. */
    for (int pass = 0; pass < 3; ++pass) {
        assert(send(pair[0], &data, sizeof(data), 0) == sizeof(data));
        if (pass != 2)
            assert(send(pair[0], pixels, sizeof(pixels), 0) == sizeof(pixels));
        scanning = true;
        atomic_store(&scan.cancel, false);
        if (pass == 1)
            print_destroy();
        assert(read_result(pair[1]));
        assert((atomic_load(&scan.pixels) != NULL) == (pass == 0));
        if (pass != 1)
            print_destroy();
        assert(!atomic_load(&scan.pixels));
        scanning = false;
    }
    assert(!close(pair[0]) && !close(pair[1]));
}

static void check_update_scan(lv_obj_t *scan, const char *expected)
{
    lv_obj_send_event(scan, LV_EVENT_CLICKED, NULL);
    long long deadline = test_ms() + 5000;
    while (lv_obj_has_state(scan, LV_STATE_DISABLED))
        wait_step(deadline, &screen_update);
    assert(has_text(root(), expected));
    assert(has_text(root(), locale_get("update.disabled")));
}

/* Every fixture carries only the Deneb envelope marker, and the stand-in
 * usign refuses its signature. */
static const char *deneb_found(int count)
{
    static char text[160];
    snprintf(text, sizeof(text), "%s  %d\n%s%s", locale_get("update.count"), count,
             locale_get("update.refused"),
             locale_get("update.bad_signature"));
    return text;
}

static void check_update_info(void)
{
    assert(!mkdir("usb", 0700));
    static const char usign[] = "#!/bin/sh\nexit 1\n";
    static const char key[] = "untrusted comment: test key\n"
                              "RWQxMjM0NTY3OGtra2tra2tra2tra2tra2tra2tra2tra2tra2tra2tr\n";
    int fd = open("usign", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0700);
    assert(fd >= 0 && write(fd, usign, sizeof(usign) - 1) == sizeof(usign) - 1 && !close(fd));
    fd = open("update-key.pub", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    assert(fd >= 0 && write(fd, key, sizeof(key) - 1) == sizeof(key) - 1 && !close(fd));
    char image[100] = "preview";
    memcpy(image + sizeof(image) - 72, "DENEB002", 8);
    fd = open("usb/test.bin", O_WRONLY | O_CREAT | O_EXCL, 0600);
    assert(fd >= 0 && write(fd, image, sizeof(image)) == sizeof(image) && !close(fd));
    select_row(5, 1, "maintenance.update_firmware");
    assert(has_text(root(), locale_get("update.disabled")));
    assert(lv_obj_get_child_count(root()) == 2); /* The text and one button. */
    lv_obj_t *scan = lv_obj_get_child(root(), -1);
    assert(has_text(scan, locale_get("update.rescan")));
    /* A directory at the old path does not establish a mounted stick. */
    usb_present = false;
    check_update_scan(scan, locale_get("preview.no_usb"));
    usb_present = true;
    /* The first scan after boot: the identity helper is still starting.
     * The page says it is scanning for as many refreshes as that takes,
     * then scans. It never reports an incomplete scan for a late helper.
     * The tap asks for a drive read after it, since the page may have left
     * a request open before the stick changed. The refreshes that wait for
     * that reading must not ask again, or none would finish. */
    identity = LATE;
    lv_obj_send_event(scan, LV_EVENT_CLICKED, NULL);
    assert(fresh_lookup && !kept_drive);
    for (int i = 0; i < 20; ++i) {
        assert(lv_obj_has_state(scan, LV_STATE_DISABLED) && atomic_load(&result) == CHECKING);
        assert(has_text(root(), locale_get("update.scanning")));
        assert(!has_text(root(), locale_get("update.incomplete")));
        screen_update.refresh();
        assert(!fresh_lookup);
    }
    identity = USB_LOOKUP_READY;
    long long deadline = test_ms() + 5000;
    while (lv_obj_has_state(scan, LV_STATE_DISABLED))
        wait_step(deadline, &screen_update);
    assert(has_text(root(), deneb_found(1)));
    /* A late confirmation keeps the count. A new disk withdraws it. */
    identity = LATE;
    for (int i = 0; i < 20; ++i) {
        screen_update.refresh();
        assert(!fresh_lookup && kept_drive == mount_id && has_text(root(), deneb_found(1)));
    }
    identity = USB_LOOKUP_READY;
    ++mount_id;
    screen_update.refresh();
    assert(has_text(root(), locale_get("update.incomplete")));
    /* A helper that the lookup gave up on ends the scan at once, before
     * any volume is opened, and withdraws a count it cannot confirm. */
    identity = LOST;
    lv_obj_send_event(scan, LV_EVENT_CLICKED, NULL);
    assert(!lv_obj_has_state(scan, LV_STATE_DISABLED) && atomic_load(&result) == -1);
    assert(has_text(root(), locale_get("update.incomplete")));
    identity = USB_LOOKUP_READY;
    check_update_scan(scan, deneb_found(1));
    identity = LOST;
    screen_update.refresh();
    assert(has_text(root(), locale_get("update.incomplete")));
    assert(!lv_obj_has_state(scan, LV_STATE_DISABLED));
    /* The lookup may be late first and fail afterwards. Another scan looks
     * for any drive again. */
    identity = LATE;
    lv_obj_send_event(scan, LV_EVENT_CLICKED, NULL);
    assert(!kept_drive);
    screen_update.refresh();
    assert(lv_obj_has_state(scan, LV_STATE_DISABLED) && has_text(root(), locale_get("update.scanning")));
    identity = LOST;
    screen_update.refresh();
    assert(!lv_obj_has_state(scan, LV_STATE_DISABLED) && has_text(root(), locale_get("update.incomplete")));
    identity = USB_LOOKUP_READY;
    const char *faults[] = {"wrong-directory", "wrong-file", "fail-read", "swap-during-scan"};
    for (size_t i = 0; i < sizeof(faults) / sizeof(*faults); ++i) {
        assert(!close(open(faults[i], O_WRONLY | O_CREAT | O_EXCL, 0600)));
        check_update_scan(scan, locale_get("update.incomplete"));
        assert(!unlink(faults[i]));
    }
    /* Fill the directory to the limit. The child must still perform only
     * two live identity checks while checking every candidate's mount. */
    char path[32];
    for (int i = 1; i < UPDATE_LIMIT; ++i) {
        snprintf(path, sizeof(path), "usb/candidate%d", i);
        fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
        assert(fd >= 0 && write(fd, image, sizeof(image)) == sizeof(image) && !close(fd));
    }
    check_update_scan(scan, deneb_found(128));
    for (int i = 1; i < UPDATE_LIMIT; ++i) {
        snprintf(path, sizeof(path), "usb/candidate%d", i);
        assert(!unlink(path));
    }
    usb_present = false;
    screen_update.refresh();
    assert(has_text(root(), locale_get("preview.no_usb")));
    assert(lv_obj_get_child_count(root()) == 2 && has_text(scan, locale_get("update.rescan")));

    /* Back must cancel the update reader even if readdir is blocked. */
    usb_present = true;
    assert(!sem_init(&scan_reaped, 0, 0));
    atomic_store(&freeze_deadline, true);
    assert(!close(open("hold-scan", O_WRONLY | O_CREAT | O_EXCL, 0600)));
    lv_obj_send_event(scan, LV_EVENT_CLICKED, NULL);
    wait_for_marker("reading");
    screen_mgr_pop();
    wait_for_signal(&scan_reaped);
    atomic_store(&freeze_deadline, false);
    assert(!sem_destroy(&scan_reaped));
    assert(!unlink("hold-scan") && !unlink("reading"));
    /* Back while the helper is still late ends the request. Nothing scans
     * when it answers afterwards, and the reopened page starts clean. */
    select_row(5, 1, "maintenance.update_firmware");
    scan = lv_obj_get_child(root(), -1);
    identity = LATE;
    lv_obj_send_event(scan, LV_EVENT_CLICKED, NULL);
    assert(atomic_load(&result) == CHECKING);
    int ended = lookups_ended;
    screen_mgr_pop();
    identity = USB_LOOKUP_READY;
    assert(atomic_load(&result) == -1 && !update_pending && lookups_ended == ended + 1);
    select_row(5, 1, "maintenance.update_firmware");
    scan = lv_obj_get_child(root(), -1);
    assert(has_text(root(), locale_get("update.hint")) && !lv_obj_has_state(scan, LV_STATE_DISABLED));
    check_update_scan(scan, deneb_found(1));
    screen_mgr_pop();
    usb_present = false;
    assert(!unlink("usb/test.bin") && !rmdir("usb"));
    assert(!unlink("usign") && !unlink("update-key.pub"));
}

static void wait_for_storage(lv_obj_t *web, const char *message)
{
    long long deadline = test_ms() + 5000;
    while (lv_obj_has_state(web, LV_STATE_DISABLED))
        wait_step(deadline, &screen_admin);
    assert(!lv_obj_has_state(web, LV_STATE_DISABLED));
    assert(has_text(root(), message));
    assert(!has_text(root(), locale_get("admin.format_note")));
    assert(!has_text(root(), locale_get("admin.format")));
    /* The preview dashboard is read-only and takes no pairing code. */
    assert(!has_text(root(), locale_get("admin.pair")));
}

/* The Access and storage notices follow the language, and each button line
 * fits its button in either state. */
static void check_admin_text(void)
{
    static const char *const notes[] = {"preview.admin_ssh", "preview.admin_web"};
    for (size_t i = 0; i < sizeof(translations) / sizeof(*translations); ++i) {
        language(translations[i]);
        screen_mgr_rebuild_stack();
        wait_for_storage(lv_obj_get_child(root(), 3), locale_get("admin.card_missing"));
        lv_obj_t *page = root();
        for (int j = 0; j < 2; ++j) {
            assert(!strcmp(lv_label_get_text(lv_obj_get_child(page, 2 * j)), locale_get(notes[j])));
            assert(!has_text(page, locale_english(notes[j])));
        }
        lv_obj_t *ssh = lv_obj_get_child(page, 1), *web = lv_obj_get_child(page, 3);
        lv_obj_t *ssh_line = lv_obj_get_child(ssh, 0), *web_line = lv_obj_get_child(web, 0);
        char expected[192];
        assert(!strcmp(lv_label_get_text(ssh_line), locale_get("preview.ssh_off")));
        assert(strcmp(lv_label_get_text(ssh_line), locale_english("preview.ssh_off")));
        snprintf(expected, sizeof(expected), "%s    %s", locale_get("admin.web_ui"), locale_get("admin.off"));
        assert(!strcmp(lv_label_get_text(web_line), expected));
        /* A start refused for the clock says so in this language. */
        clock_set = false;
        lv_obj_send_event(web, LV_EVENT_CLICKED, NULL);
        wait_for_storage(web, locale_get("admin.card_missing"));
        assert(has_text(page, locale_get("admin.clock_unset")));
        assert(!has_text(page, locale_english("admin.clock_unset")));
        clock_set = true;
        for (int on = 0; on < 2; ++on) {
            lv_label_set_text(ssh_line, locale_get(on ? "preview.ssh_check" : "preview.ssh_off"));
            lv_label_set_text_fmt(web_line, "%s    %s", locale_get("admin.web_ui"),
                                  locale_get(on ? "admin.on" : "admin.off"));
            lv_obj_update_layout(page);
            assert(lv_obj_get_width(ssh_line) <= lv_obj_get_content_width(ssh));
            assert(lv_obj_get_width(web_line) <= lv_obj_get_content_width(web));
        }
    }
    language("en");
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "--scan-usb-updates")) {
        usb_present = true;
        mount_id = (unsigned)strtoul(argv[2], NULL, 10);
        int rc = usb_update_child(argv[2]);
        /* Only re-read sysfs for the directory before and after scanning. */
        assert(rc || live_checks == 2);
        return rc;
    }
    if ((argc == 5 || argc == 6) && !strcmp(argv[1], "--scan-usb")) {
        /* Check the real spawn environment before substituting the fixture. */
        assert(getenv("PATH") && !strcmp(getenv("PATH"), "/sbin:/usr/sbin:/bin:/usr/bin"));
        assert(!setenv("PATH", ".", 1));
        usb_present = true;
        mount_id = (unsigned)strtoul(argv[2], NULL, 10);
        return usb_scan_child(argv[2], argv[3], argv[4], argv[5]);
    }
    check_failed_wait(EIO);
    check_failed_wait(ECHILD);
    const char *names[] = {"x\xc2\xa2", "x\xe2\x82\xac", "x\xf0\x9f\x8c\x9f"};
    for (size_t i = 0; i < sizeof(names) / sizeof(*names); ++i) {
        size_t length = strlen(names[i]);
        assert(valid_filename_encoding(names[i], length));
        for (size_t cut = 2; cut < length; ++cut)
            assert(!valid_filename_encoding(names[i], cut));
    }
    assert(argc == 2);
    locale_dir = open(argv[1], O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    char tmp[] = "./preview-XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp) && !mkdir(DENEB_SETUP_DIR, 0700));
    work_dir = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(locale_dir >= 0 && work_dir >= 0);
    lv_init();
    deneb_fonts_init();
    assert(!locale_init("en"));
    assert(!strcmp(locale_get("usb.waiting"), "USB timed out. Tap the refresh icon."));
    static uint16_t buffer[320 * 40];
    lv_display_t *display = lv_display_create(320, 240);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, buffer, NULL, sizeof(buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    screen_mgr_init();
    assert(deneb_setup_begin());
    check_setup_text("preview.setup_intro");
    step("until reboot", -1);
    step("No microSD", -2);
    media = DENEB_SD_FIRST_USE;
    step("disabled", -1);
    step("8192 MiB, 2 partition", -1);
    media = DENEB_SD_READY;
    step("trusted network", -2);
    step("microSD ready on partition 2", -1);
    check_setup_text("preview.setup_trust");
    step("trusted network", -1);
    assert(setup_complete() && !deneb_setup_active() && inspections == 3);
    assert(!strcmp(screen_mgr_current_name(), "status"));
    screen_mgr_pop();
    check_usb_review();
    check_thumbnail_exit();
    select_row(7, 2, "menu.material");
    locked(0, "material.load_change");
    locked(1, "material.move");
    check_material_pages();
    screen_mgr_pop();
    check_temperatures();
    locked(4, "menu.jog");
    select_row(7, 5, "menu.maintenance");
    check_update_info();
    locked(2, "maintenance.move_buildplate");
    locked(3, "maintenance.level_buildplate");
    select_row(5, 4, "diagnostics");
    screen_mgr_pop();
    screen_mgr_pop();
    select_row(7, 6, "menu.settings");
    assert(!has_text(root(), locale_get("settings.touch_sound")));
    assert(!has_text(root(), locale_get("settings.startup_sound")));
    assert(!has_text(root(), locale_get("settings.job_warnings")));
    select_row(9, 2, "settings.network");
    assert(has_text(root(), "Connecting to Fixture...") && has_text(root(), "not connected"));
    const char *cert_title = locale_get("network.web_cert_label");
    assert(has_pair(root(), cert_title, "Not created yet"));
    link_up = true;
    select_row(8, 2, "settings.network");
    assert(has_text(root(), "Connected to Fixture (radio)") && has_text(root(), "192.0.2.42 (static)"));
    wired_dhcp = true;
    select_row(8, 2, "settings.network");
    assert(has_text(root(), "192.0.2.42 (DHCP)"));
    link_up = false;
    select_row(8, 2, "settings.network");
    assert(!has_text(root(), "192.0.2.42") && has_text(root(), "not connected"));
    locked(3, "network.wifi_power");
    assert(!has_text(root(), locale_get("network.disconnect_wifi")));
    assert(!has_text(root(), locale_get("network.setup_wifi")));
    locked(4, "network.import_wifi");
    locked(5, "network.import_eth");
    locked(6, "network.reset_eth");
    check_certificate_card(cert_title);
    screen_mgr_pop();
    locked(4, "settings.digital_factory");
    locked(5, "settings.frame_lighting");
    locked(8, "release.check");
    select_row(9, 6, "settings.factory_reset");
    assert(has_text(root(), locale_get("reset.disabled")));
    lv_obj_t *buttons = lv_obj_get_child(root(), -1);
    assert(lv_obj_has_state(lv_obj_get_child(buttons, 1), LV_STATE_DISABLED));
    lv_obj_send_event(lv_obj_get_child(buttons, 0), LV_EVENT_CLICKED, NULL);
    assert(!strcmp(screen_mgr_current_name(), "menu.settings"));
    media = DENEB_SD_FIRST_USE;
    select_row(9, 3, "settings.admin");
    lv_obj_t *ssh = lv_obj_get_child(root(), 1);
    lv_obj_t *web = lv_obj_get_child(root(), 3);
    assert(lv_obj_has_state(ssh, LV_STATE_DISABLED));
    wait_for_storage(web, locale_get("admin.card_idle"));
    /* A failed refresh leaves the previous card result visible. */
    fail_worker = true;
    select_row(7, -1, "settings.admin");
    assert(has_text(root(), locale_get("settings.save_failed")));
    assert(has_text(root(), locale_get("admin.card_idle")));
    assert(!lv_obj_has_state(web, LV_STATE_DISABLED));
    fail_worker = false;
    media = DENEB_SD_READY;
    select_row(7, -1, "settings.admin");
    wait_for_storage(web, "microSD ready on partition 2");
    media = DENEB_SD_CHANGED;
    select_row(7, -1, "settings.admin");
    assert(!has_text(root(), "microSD ready on partition 2"));
    wait_for_storage(web, locale_get("storage.changed"));
    assert(!has_text(root(), locale_get("admin.card_idle")));
    assert(!has_text(root(), locale_get("storage.replace")));
    media = DENEB_SD_MISSING;
    select_row(7, -1, "settings.admin");
    wait_for_storage(web, locale_get("admin.card_missing"));
    assert(lv_obj_has_state(ssh, LV_STATE_DISABLED));
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(ssh, 0)), "SSH disabled"));
    assert(has_text(root(), "RAM preview. No changes to network settings."));
    assert(has_text(root(), "HTTPS status only. Anyone on this network can view it while enabled."));
    assert(has_text(web, "Web UI    Off - tap to turn on"));
    /* A refused start names the clock only when the clock is the cause,
     * and the next refresh clears either message. */
    clock_set = false;
    lv_obj_send_event(web, LV_EVENT_CLICKED, NULL);
    wait_for_storage(web, "The clock is not set. Connect a network that provides the time, then try again.");
    assert(!has_text(root(), locale_get("admin.unknown")));
    assert(has_text(web, "Web UI    Off - tap to turn on"));
    /* Network time that arrives during the refused start does not hide it. */
    time_arrives = true;
    lv_obj_send_event(web, LV_EVENT_CLICKED, NULL);
    wait_for_storage(web, locale_get("admin.clock_unset"));
    assert(clock_set);
    time_arrives = false;
    lv_obj_send_event(web, LV_EVENT_CLICKED, NULL);
    wait_for_storage(web, locale_get("admin.unknown"));
    assert(!has_text(root(), locale_get("admin.clock_unset")));
    select_row(7, -1, "settings.admin");
    wait_for_storage(web, locale_get("admin.card_missing"));
    assert(!has_text(root(), locale_get("admin.unknown")));
    assert(!has_text(root(), locale_get("admin.clock_unset")));
    check_admin_text();
    assert(!close(locale_dir) && !close(work_dir));
    locale_deinit();
    lv_deinit();
    assert(!unlink(DENEB_SETUP_DIR "/" SETUP_MARKER) && !unlink(DENEB_SETUP_LOCK));
    assert(!rmdir(DENEB_SETUP_DIR) && !chdir("..") && !rmdir(tmp));
    return 0;
}
