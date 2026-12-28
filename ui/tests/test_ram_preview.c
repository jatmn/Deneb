/* SPDX-License-Identifier: MPL-2.0 */
#include "../../common/tests/fixture_fd.h"
#include "../src/screens/screen_setup.c"
#include "../src/screens/screen_image_update.c"
static void thumbnail_published(void);
#define DENEB_TEST_THUMBNAIL_PUBLISHED thumbnail_published
#include "../src/screens/screen_print.c"
#include "backend_comm.h"
#include "net_utils.h"
#include "binary_fixture.h"
#include "settings_fixture.h"
#include "tls_fixture.h"
#include "usb_media.h"
#include "lvgl_fixture.h"

#include <dirent.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>

static unsigned inspections;
static bool fail_worker;
/* Exclude normal timeout as a reason for the blocked scan to exit. */
static atomic_bool freeze_deadline, delay_reap;
static _Atomic(pid_t) stalled_pid;
static int wait_error;
static sem_t scan_reaped;
WRAP_HOST_CALL(int, clock_gettime, clockid_t clock, struct timespec *now)
{
    if (clock == CLOCK_MONOTONIC && atomic_load(&freeze_deadline)) {
        *now = (struct timespec){.tv_sec = 1};
        return 0;
    }
    return __real_clock_gettime(clock, now);
}

WRAP_HOST_CALL(pid_t, waitpid, pid_t pid, int *status, int options)
{
    if (options == WNOHANG && wait_error) {
        errno = wait_error;
        wait_error = 0;
        return -1;
    }
    RETURN_WHEN(options == WNOHANG && (atomic_load(&delay_reap) || pid == atomic_load(&stalled_pid)), 0);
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
    pid_t pid = fixture_fork();
    if (!pid) {
        alarm(5);
        for (;;)
            pause();
    }
    pid_t pending = 0;
    wait_error = error;
    atomic_store(&delay_reap, true);
    EXPECT_RESULT(usb_child_wait(pid, &pending, NULL), 0, !wait_error && pending == pid);
    FIXTURE_OUTPUT(siginfo_t info = {0}, !waitid(P_PID, pid, &info, WEXITED | WNOWAIT));
    assert(info.si_pid == pid && info.si_code == CLD_KILLED && info.si_status == SIGKILL);
    assert(!usb_child_finished(&pending) && pending == pid);
    atomic_store(&delay_reap, false);
    /* A second failed wait must still reap the exited child. */
    EXPECT_AFTER(wait_error = error, usb_child_finished(&pending) && !pending && !wait_error);
    assert(__real_waitpid(pid, NULL, WNOHANG) < 0 && errno == ECHILD);
}

WRAP_HOST_CALL(int, pthread_create, pthread_t *id, const pthread_attr_t *attr,
               void *(*worker)(void *), void *arg)
{
    return fail_worker ? EAGAIN : __real_pthread_create(id, attr, worker, arg);
}

WRAP_HOST_CALL(struct dirent *, readdir, DIR *dir)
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
    INJECT_WHEN(!entry && fail_read, errno = EIO);
    return entry;
}
static atomic_bool usb_present;
static atomic_uint mount_id = 10;
unsigned long long usb_media_root(const char *drive, char *path, size_t size)
{
    unsigned expected = atomic_load(&mount_id);
    assert(!strcmp(fixture_text(32, "%u", expected), drive) && size >= sizeof("usb"));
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
    EXPECT_FD_INFO(fd, st, S_ISREG(st.st_mode));
    return access("wrong-file", F_OK) != 0;
}
/* The FAT attributes of the fixture. The drive marks two entries hidden
 * until a marker clears the bit, and cannot read those of a third. */
int usb_media_hidden(int fd)
{
    static const char *const hidden[] = {"usb/System Volume Information", "usb/hidden.gcode"};
    struct stat opened, named;
    assert(!fstat(fd, &opened) && (fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDONLY);
    RETURN_WHEN(!stat("usb/unreadable.gcode", &named) && named.st_ino == opened.st_ino, fail_syscall(EIO));
    for (size_t i = 0; i < sizeof(hidden) / sizeof(*hidden) && access("not-hidden", F_OK); ++i)
        RETURN_WHEN(!stat(hidden[i], &named) && named.st_ino == opened.st_ino, 1);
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
    INJECT_WHEN(time_arrives, clock_set = true);
    return false;
}
bool deneb_clock_is_set(void) { return clock_set; }
extern const screen_ops_t screen_admin;
extern const screen_ops_t screen_temp;
LEAF(about);
LEAF(diagnostics);

static lv_obj_t *root(void)
{
    lv_obj_t *page_root = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_update_layout(page_root);
    return page_root;
}

FIXTURE_REPLY(static bool page_message(const char *key), has_text(root(), locale_get(key)))

/* A setup page has a title, a card with the text, and a row of buttons. The
 * text needs no scrolling. */
static const char *setup_text(void)
{
    FIXTURE_RESULT(lv_obj_t *content, root(), lv_obj_get_child_count(content) == 3);
    FIXTURE_RESULT(lv_obj_t *card, lv_obj_get_child(content, 1), !lv_obj_get_scroll_bottom(card));
    return lv_label_get_text(lv_obj_get_child(lv_obj_get_child(card, 0), 0));
}

static void step(const char *message, int button)
{
    EXPECT_FLAG(deneb_setup_active(), true, strstr(setup_text(), message));
    send_click(lv_obj_get_child(lv_obj_get_child(root(), -1), button));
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
        EXPECT_SCREEN(screen_mgr_rebuild_stack(), !strcmp(setup_text(), locale_get(key)));
        assert(strcmp(setup_text(), locale_english(key)));
    }
    language("en");
    screen_mgr_rebuild_stack();
}

static void select_row(unsigned rows, int row, const char *name)
{
    FIXTURE_RESULT(lv_obj_t *content, root(), lv_obj_get_child_count(content) == rows);
    EXPECT_CLICK(lv_obj_get_child(content, row), !strcmp(screen_mgr_current_name(), name));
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

WRAP_HOST_CALL(void *, realloc, void *old, size_t bytes)
{
    if (fail_growth && bytes == (DENEB_PRINT_PROFILE_BUILTIN_COUNT + 32) * sizeof(deneb_material_record_t)) {
        fail_growth = false;
        return NULL;
    }
    return __real_realloc(old, bytes);
}

int deneb_sd_acquire_ready(deneb_sd_lease_t *lease)
{
    RETURN_WHEN(catalog_busy, DENEB_SD_LEASE_UNAVAILABLE);
    RETURN_WHEN(!catalog_present, DENEB_SD_LEASE_ABSENT);
    lease->volume = checked_fd(open(".", O_RDONLY | O_DIRECTORY));
    return 0;
}

FIXTURE_REPLY(bool deneb_sd_lease_current(const deneb_sd_lease_t *lease), catalog_present && lease->volume >= 0)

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
    put_format("selected-guid", "w", "%s\n", strchr(assignment, '=') + 1);
    ++material_saves;
    return 0;
}

static void check_material_pages(void)
{
    const char *path_env = getenv("PATH");
    FIXTURE_RESULT(char *old_path, strdup(path_env ? path_env : "/nonexistent"), old_path);
    install_uci("#!/bin/sh\n[ ! -f selected-guid ] || IFS= read -r guid < selected-guid\n"
                "case \"$*\" in\n"
                "'-q get " DENEB_PROFILE_MATERIAL_KEY "') [ \"$guid\" ] && printf '%s\\n' \"$guid\" ;;\n"
                "'-q show " DENEB_PROFILE_SHOW "') echo \"" DENEB_PROFILE_MATERIAL_KEY "='$guid'\" ;;\n"
                "*) exit 2 ;;\nesac\n");
    assert(!setenv("PATH", ".", 1));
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
    assert(!page_message("material.import"));
    assert(lv_obj_has_state(back, LV_STATE_DISABLED) && lv_obj_has_state(forward, LV_STATE_DISABLED));
    assert(!mkdir("profiles", 0700));
    char path[80];
    /* Seventeen brands plus Generic and Ultimaker. Identical colors straddle a page break. */
    for (unsigned i = 0; i <= 32; ++i) {
        snprintf(path, sizeof(path), "profiles/%08x-0000-0000-0000-000000000001.json", i);
        put_format(path, "wx", "{\"guid\":\"%08x-0000-0000-0000-000000000001\",\"version\":1,"
                   "\"brand\":\"Sample%02u\",\"type\":\"PETG\",\"color\":\"Blue%02u\"}",
                   i, i < 16 ? i : 16, i == 32 ? 31 : i);
    }
    catalog_present = true;
    fail_growth = true;
    EXPECT_CLICK(reload, !fail_growth && has_text(list, "Generic") && has_text(list, locale_get("material.memory")));
    assert(!page_message("material.limit") && !has_text(list, locale_get("storage.unavailable")));
    /* Start with the first of the identically named colors selected. */
    put_text("selected-guid", "wx", "0000001f-0000-0000-0000-000000000001\n");
    EXPECT_CLICK(reload, !lv_obj_is_hidden(controls));
    assert(has_text(controls, "1 / 2") && lv_obj_get_child_count(list) == 16);
    assert(!has_text(list, "Sample16") && !lv_obj_has_state(forward, LV_STATE_DISABLED));
    EXPECT_CLICK(forward, has_text(controls, "2 / 2") && has_text(list, "Sample16"));
    assert(lv_obj_has_state(forward, LV_STATE_DISABLED));
    EXPECT_CLICK(lv_obj_get_child(list, -2), lv_obj_is_hidden(controls) && has_text(list, "PETG"));
    assert(!lv_obj_is_hidden(up) && has_text(heading, LV_SYMBOL_LEFT "  Sample16"));
    send_click(lv_obj_get_child(list, 0));
    assert(!lv_obj_is_hidden(controls) && has_text(heading, LV_SYMBOL_LEFT "  Sample16 / PETG"));
    assert(has_text(controls, "1 / 2") && lv_obj_get_child_count(list) == 16);
    assert(has_text(list, "Blue16") && has_text(list, "1. Blue31"));
    assert(has_text(lv_obj_get_child(list, -1), LV_SYMBOL_OK) && lv_obj_is_hidden(summary));
    EXPECT_CLICK(forward, lv_obj_get_child_count(list) == 1 && has_text(controls, "2 / 2"));
    assert(has_text(list, "2. Blue31") && !has_text(list, LV_SYMBOL_OK));
    EXPECT_CLICK(lv_obj_get_child(list, 0),
                 !material_saves && has_text(root(), "Sample16\nPETG\n2. Blue31"));
    screen_mgr_pop(); /* Back keeps the same color page. */
    assert(!material_saves && has_text(controls, "2 / 2"));
    send_click(lv_obj_get_child(list, 0));
    send_click(lv_obj_get_child(root(), -1));
    const char *selection = "Current material: Sample16 PETG / 2. Blue31";
    assert(material_saves == 1 && has_text(list, LV_SYMBOL_OK) && lv_obj_is_hidden(summary));
    EXPECT_CLICK(back, has_text(list, "1. Blue31") && !has_text(list, LV_SYMBOL_OK));
    assert(!lv_obj_is_hidden(summary) && has_text(summary, selection));
    EXPECT_CLICK(forward, has_text(list, "2. Blue31") && has_text(list, LV_SYMBOL_OK) && lv_obj_is_hidden(summary));
    EXPECT_CLICK(up, !lv_obj_is_hidden(summary) && has_text(summary, selection));
    EXPECT_CLICK(up, has_text(controls, "2 / 2") && has_text(list, "Sample16"));
    EXPECT_CLICK(back, has_text(controls, "1 / 2") && !has_text(list, "Sample16"));
    EXPECT_CLICK(reload, has_text(summary, selection) && has_text(controls, "1 / 2"));
    INPUT_STEP(catalog_present, false, EXPECT_CLICK(reload, material_saves == 1 && lv_obj_is_hidden(controls)));
    assert(lv_obj_get_child_count(list) == 2 && has_text(list, "Generic") && has_text(list, "Ultimaker"));
    EXPECT_FLAG(has_text(summary, selection), false, page_message("material.current_unknown"));
    PREPARE_FIXTURE(deneb_material_guid_t saved, deneb_print_profile_read_loaded_material_guid(saved, sizeof(saved)));
    assert(!strcmp(saved, "00000020-0000-0000-0000-000000000001"));
    catalog_present = catalog_busy = true;
    send_click(reload);
    const char *warning = locale_get("storage.unavailable");
    assert(has_text(list, warning) && has_text(list, "Generic"));
    EXPECT_CLICK(lv_obj_get_child(list, 1), has_text(list, warning) && has_text(list, "PLA"));
    EXPECT_CLICK(lv_obj_get_child(list, 1), has_text(list, warning) && has_text(list, "Generic"));
    INPUT_STEP(catalog_busy, false, EXPECT_CLICK(reload, material_saves == 1 && has_text(summary, selection)));
    assert(!has_text(list, warning) && !has_text(list, locale_get("material.memory")));
    catalog_present = false;
    assert(!setenv("PATH", old_path, 1) && !unlink("uci") && !unlink("selected-guid"));
    free(old_path);
    for (unsigned i = 0; i <= 32; ++i) {
        EXPECT_AFTER(snprintf(path, sizeof(path), "profiles/%08x-0000-0000-0000-000000000001.json", i), !unlink(path));
    }
    assert(!rmdir("profiles"));
    screen_mgr_pop();
}

/* Network reads the certificate again each time it opens. */
static void check_certificate_card(const char *title)
{
    assert(!mkdir("tls", 0700));
    put("tls/server.pem", tls_fixture);
    screen_mgr_pop();
    EXPECT_SCREEN(select_row(9, 2, "settings.network"), has_pair(root(), title, tls_fixture_display));
    put("tls/server.pem", "-----BEGIN CERTIFICATE-----\nnot base64\n-----END CERTIFICATE-----\n");
    screen_mgr_pop();
    EXPECT_SCREEN(select_row(9, 2, "settings.network"), has_pair(root(), title, locale_get("network.web_cert_invalid")));
    assert(!has_text(root(), tls_fixture_display));
    assert(!unlink("tls/server.pem") && !rmdir("tls"));
}

static void locked(int row, const char *key)
{
    lv_obj_t *button = lv_obj_get_child(root(), row);
    EXPECT_FLAG(lv_obj_has_state(button, LV_STATE_DISABLED), true, has_text(button, locale_get(key)));
    assert(has_text(button, locale_get("preview.locked")));
    const char *name = screen_mgr_current_name();
    EXPECT_CLICK(button, !strcmp(screen_mgr_current_name(), name));
}

static void check_temperatures(void)
{
    temperatures = (printer_state_t){.connected = true, .nozzle_temp_cur = 27, .bed_temp_cur = 22};
    EXPECT_AFTER(select_row(7, 3, "menu.temp"), has_text(root(), "27\u00b0C") && has_text(root(), "22\u00b0C"));
    assert(page_message("preview.read_only"));
    assert(!page_message("temp.set") && !page_message("temp.cooldown"));
    temperatures.nozzle_temp_missing = true;
    EXPECT_SCREEN(screen_temp.refresh(), !has_text(root(), "27\u00b0C") && has_text(root(), "22\u00b0C"));
    temperatures.has_error = true;
    EXPECT_AFTER(screen_temp.refresh(), page_message("preview.fault") && has_text(root(), "22\u00b0C"));
    snprintf(temperatures.error_key, sizeof(temperatures.error_key), "controller_unavailable");
    EXPECT_AFTER(screen_temp.refresh(), !has_text(root(), "22\u00b0C") && page_message("status.lost"));
    temperatures.has_error = false;
    temperatures.connected = false;
    EXPECT_AFTER(screen_temp.refresh(), !has_text(root(), "22\u00b0C") && page_message("status.lost"));
    screen_mgr_pop();
}

/* Use a real deadline even when the child supervisor's clock is frozen. */
static long long test_ms(void)
{
    FIXTURE_OUTPUT(struct timespec now, !__real_clock_gettime(CLOCK_MONOTONIC, &now));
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

#define POLL_SCREEN(deadline, screen, pending) do { \
    while (pending) \
        wait_step(deadline, screen); \
} while (0)

static void finish_scan(void)
{
    long long deadline = test_ms() + DENEB_USB_TIMEOUT_MS + 5000;
    POLL_SCREEN(deadline, &screen_print, page_message("update.scanning"));
}

static void tap_and_finish_scan(lv_obj_t *button)
{
    send_click(button);
    finish_scan();
}

static void finish_delayed_scan(void)
{
    EXPECT_SCREEN(finish_scan(), page_message("usb.waiting"));
    EXPECT_SCREEN(screen_print.refresh(), page_message("usb.waiting"));
    atomic_store(&delay_reap, false);
    long long deadline = test_ms() + 5000;
    EXPECT_AFTER(POLL_SCREEN(deadline, &screen_print, page_message("usb.waiting")), page_message("update.incomplete"));
}

FIXTURE_ACTION(static void refresh_print_with(usb_lookup_t lookup),
               INPUT_STEP(identity, lookup, screen_print.refresh()))

#define EXPECT_SCAN(button, effect) EXPECT_SCREEN(tap_and_finish_scan(button), effect)
#define EXPECT_REFRESH(lookup, effect) EXPECT_SCREEN(refresh_print_with(lookup), effect)

static void expect_test_listing(lv_obj_t *list)
{
    EXPECT_SCREEN(finish_scan(), !strcmp(screen_mgr_current_name(), "menu.print") && has_text(list, "test.gcode"));
}

static void request_late_review(lv_obj_t *list, lv_obj_t *review)
{
    send_click(lv_obj_get_child(list, 0));
    INPUT_STEP(identity, LATE, send_click(review));
}

static void hold_directory_scan(lv_obj_t *button)
{
    assert(!close(open("hold-scan", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    OBSERVE_AFTER(send_click(button), wait_for_marker("reading"));
}

static void fail_next_page_lookup(lv_obj_t *overflow)
{
    identity = LATE;
    EXPECT_CLICK(lv_obj_get_child(lv_obj_get_child(overflow, 0), -1), has_text(overflow, locale_get("update.scanning")));
    EXPECT_SCREEN(refresh_print_with(LOST), retry_listing && !scanning && file_offset == MAX_FILES);
    assert(has_text(overflow, locale_get("update.incomplete")));
    assert(!has_text(overflow, locale_get("update.scanning")));
}

static void check_usb_review(void)
{
    /* The preview reads the USB fixture without preparing a microSD card.
     * Only the spawned reviewer can find the fixture UCI. */
    assert(!setenv("PATH", "/nonexistent", 1));
    put_format("uci", "wx", "#!/bin/sh\ncase \"$*\" in\n"
               "'-q show " DENEB_PROFILE_SHOW "') echo \"" DENEB_PROFILE_MATERIAL_KEY "='%s'\" ;;\n"
               "'-q get " DENEB_PROFILE_SECTION "nozzle_size') echo 0.6 ;;\n"
               "*) exit 1 ;;\nesac\n", deneb_print_profile_material_choice(2)->guid);
    assert(!chmod("uci", 0700));
    /* While boot waits for the first identity, only Scanning is valid. */
    INPUT_STEP(identity, LATE, select_row(7, 1, "menu.print"));
    for (int i = 0; i < 8; ++i) {
        assert(!scanning && retry_listing && page_message("update.scanning"));
        assert(!page_message("update.incomplete"));
        assert(!page_message("preview.no_usb"));
        screen_print.refresh();
    }
    /* A failed lookup keeps the queued request but changes the notice, even on a later delay. */
    for (int i = 0; i < 4; ++i) {
        EXPECT_REFRESH(i == 3 ? LATE : LOST, !scanning && retry_listing && page_message("update.incomplete"));
        assert(!page_message("update.scanning"));
        assert(!page_message("preview.no_usb"));
    }
    EXPECT_REFRESH(USB_LOOKUP_READY, !retry_listing && !page_message("update.incomplete"));
    EXPECT_FLAG(page_message("preview.no_usb"), true, page_message("preview.read_only"));
    assert(page_message("print.review"));
    assert(!page_message("print.pause") && !page_message("print.stop"));
    assert(!mkdir("usb", 0700));
    put_text("usb/test.gcode", "wx", "; material_guid: 11111111-1111-1111-1111-111111111111\n"
             "; nozzle_size: 0.4\n");
    assert(!symlink("test.gcode", "usb/link.gcode"));
    lv_obj_t *refresh = lv_obj_get_child(lv_obj_get_child(root(), 0), -1);
    EXPECT_CLICK(refresh, !has_text(root(), "test.gcode"));
    assert(!close(open("hold-scan", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    assert(!sem_init(&scan_reaped, 0, 0));
    atomic_store(&freeze_deadline, true);
    OBSERVE_AFTER(INPUT_STEP(usb_present, true, screen_print.refresh()), wait_for_marker("reading"));
    EXPECT_SCREEN(refresh_print_with(LATE), scanning && !discard_scan && !atomic_load(&scan.cancel));
    EXPECT_SCREEN(refresh_print_with(USB_LOOKUP_READY), page_message("update.scanning"));
    /* Back cancels the lookup and reaps the scan before Print can reopen. */
    int ended = lookups_ended;
    EXPECT_SCREEN(screen_mgr_pop(), lookups_ended == ended + 1);
    wait_for_signal(&scan_reaped);
    atomic_store(&freeze_deadline, false);
    assert(!unlink("reading"));
    select_row(7, 1, "menu.print");
    refresh = lv_obj_get_child(lv_obj_get_child(root(), 0), -1);
    /* An unattended scan must time out too. */
    EXPECT_SCREEN(finish_scan(), page_message("update.incomplete"));
    assert(!unlink("hold-scan") && !unlink("reading"));
    /* Keep waitpid pending past the worker's cleanup budget. No tap
     * should be needed to clear the waiting notice after the child exits. */
    atomic_store(&delay_reap, true);
    send_click(refresh);
    finish_delayed_scan();
    atomic_store(&delay_reap, true);
    EXPECT_SCREEN(tap_and_finish_scan(refresh), page_message("usb.waiting"));
    EXPECT_CLICK(refresh, page_message("usb.waiting"));
    atomic_store(&delay_reap, false);
    long long until = test_ms() + 5000;
    POLL_SCREEN(until, &screen_print, !has_text(root(), "test.gcode"));
    assert(has_text(root(), "test.gcode") && !page_message("usb.waiting"));
    atomic_store(&delay_reap, true);
    EXPECT_SCREEN(tap_and_finish_scan(refresh), page_message("usb.waiting"));
    EXPECT_SCREEN(INPUT_STEP(usb_present, false, screen_print.refresh()), page_message("preview.no_usb"));
    /* The removed disk's reader is still stuck. A new disk must work
     * without waiting for it, and the old reader must stay tracked. */
    FIXTURE_RESULT(pid_t first_reader, scan.pending, first_reader > 0);
    atomic_store(&stalled_pid, first_reader);
    atomic_store(&delay_reap, false);
    ++mount_id;
    INPUT_STEP(usb_present, true, screen_print.refresh());
    EXPECT_SCREEN(finish_scan(), has_text(root(), "test.gcode") && retired_reader == first_reader && !scan.pending);
    /* Stop at two readers, even if the disk changes again. Releasing
     * the older slot should service the queued request automatically. */
    atomic_store(&delay_reap, true);
    tap_and_finish_scan(refresh);
    FIXTURE_RESULT(pid_t second_reader, scan.pending, second_reader > 0 && second_reader != first_reader);
    ++mount_id;
    screen_print.refresh();
    EXPECT_CLICK(refresh, !scanning && retry_listing && page_message("usb.waiting"));
    assert(retired_reader == first_reader && scan.pending == second_reader);
    atomic_store(&stalled_pid, second_reader);
    atomic_store(&delay_reap, false);
    until = test_ms() + 5000;
    POLL_SCREEN(until, &screen_print, !has_text(root(), "test.gcode"));
    assert(retired_reader == second_reader && !scan.pending && !retry_listing);
    assert(__real_waitpid(first_reader, NULL, WNOHANG) < 0 && errno == ECHILD);
    atomic_store(&stalled_pid, 0);
    until = test_ms() + 5000;
    POLL_SCREEN(until, &screen_print, retired_reader);
    assert(__real_waitpid(second_reader, NULL, WNOHANG) < 0 && errno == ECHILD);
    assert(has_text(root(), "test.gcode"));
    assert(!close(open("wrong-directory", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    EXPECT_SCAN(refresh, page_message("update.incomplete") && !has_text(root(), "test.gcode"));
    assert(!unlink("wrong-directory"));
    /* A file disappears during both a skipped page and a normal scan. */
    assert(!close(open("usb/gone.gcode", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    struct scan_info skipped;
    assert(scan_print_files("usb", "", file_entries, atomic_load(&mount_id), MAX_FILES, &skipped) < 0);
    assert(access("usb/gone.gcode", F_OK) && errno == ENOENT);
    assert(!close(open("usb/gone.gcode", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    EXPECT_SCREEN(tap_and_finish_scan(refresh), access("usb/gone.gcode", F_OK) && errno == ENOENT);
    assert(page_message("update.incomplete") && !has_text(root(), "test.gcode"));
    EXPECT_SCREEN(tap_and_finish_scan(refresh), has_text(root(), "test.gcode"));
    FOR_EACH_TEXT(rejected,
        "usb/abcdefghijklmnopqrstuvwxyz-abcdefghijklmnopqrstuvwxyz-too-long.gcode",
        "usb/\x80.gcode", "usb/\xc0\x80.ufp", "usb/\xe2\x82.gcode",
        "usb/\xed\xa0\x80.ufp", "usb/\xf4\x90\x80\x80.gcode"
    ) {
        assert(!close(open(rejected, O_CREAT | O_EXCL | O_WRONLY, 0600)));
        EXPECT_SCAN(refresh, page_message("update.incomplete") && !has_text(root(), "test.gcode"));
        assert(!unlink(rejected));
    }
    assert(!close(open("usb/caf\u00e9-\u661f-\U0001f31f.gcode", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    EXPECT_SCREEN(tap_and_finish_scan(refresh), has_text(root(), "caf\u00e9-\u661f-\U0001f31f.gcode"));
    assert(!unlink("usb/caf\u00e9-\u661f-\U0001f31f.gcode"));
    /* test.gcode plus 31 numbered jobs exactly fill the list. */
    const char *jobs = "usb/test%d.gcode";
    numbered_files(jobs, 1, 32, 0666, "", 0);
    EXPECT_SCREEN(tap_and_finish_scan(refresh), lv_obj_get_child_count(lv_obj_get_child(root(), 1)) == 32);
    assert(!more_files && !file_offset);
    /* The extra job can appear anywhere in readdir order. */
    assert(!close(open("usb/extra.gcode", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    tap_and_finish_scan(refresh);
    lv_obj_t *overflow = lv_obj_get_child(root(), 1);
    assert(lv_obj_get_child_count(overflow) == 34 && has_text(overflow, "Page 1"));
    EXPECT_FLAG(has_text(overflow, locale_get("update.incomplete")), false, file_count == MAX_FILES && more_files);
    FIXTURE_COPY(print_file_entry_t, first, MAX_FILES, file_entries);
    EXPECT_CLICK(file_buttons[0], selected_idx == 0);
    lv_obj_t *pager = lv_obj_get_child(overflow, -1);
    assert(lv_obj_has_state(lv_obj_get_child(pager, 0), LV_STATE_DISABLED));
    /* Even if Next itself meets a failed lookup, retain the page without
     * reading a directory until a fresh identity matches the disk. The
     * page says that the scan is incomplete meanwhile, not that it is
     * scanning, and loads by itself once a lookup answers. */
    refresh_print_with(LATE);
    INPUT_STEP(identity, LOST, send_click(lv_obj_get_child(pager, -1)));
    assert(fresh_lookup && retry_listing && !scanning && !file_count && file_offset == MAX_FILES);
    assert(has_text(overflow, locale_get("update.incomplete")));
    assert(!has_text(overflow, locale_get("update.scanning")));
    screen_print.refresh();
    EXPECT_AFTER(refresh_print_with(LATE), retry_listing && !scanning && !file_count && file_offset == MAX_FILES);
    assert(has_text(overflow, locale_get("update.incomplete")));
    assert(!has_text(overflow, locale_get("preview.no_usb")));
    /* Review has no rows to act on and reports its own failed lookup on
     * the status line. That report goes too when the page loads. */
    identity = LOST;
    EXPECT_CLICK(lv_obj_get_child(root(), 3), has_text(status_msg, locale_get("update.incomplete")));
    assert(retry_listing && !retry_review && file_offset == MAX_FILES);
    EXPECT_SCREEN(refresh_print_with(USB_LOOKUP_READY), scanning && !*lv_label_get_text(status_msg));
    assert(!page_message("update.incomplete"));
    EXPECT_SCREEN(finish_scan(), selected_idx == -1 && !selected_name[0] && !selected_path[0]);
    assert(file_count == 1 && !more_files && has_text(overflow, "Page 2"));
    send_click(file_buttons[0]);
    /* Review during a late lookup is kept, not reported as a failure.
     * Choosing a file again withdraws it: no review starts afterwards. */
    INPUT_STEP(identity, LATE, send_click(lv_obj_get_child(root(), 3)));
    assert(retry_review && !scanning && selected_idx == 0 && file_offset == MAX_FILES);
    assert(!page_message("update.incomplete"));
    EXPECT_CLICK(file_buttons[0], !retry_review);
    EXPECT_AFTER(refresh_print_with(USB_LOOKUP_READY), !scanning && !strcmp(screen_mgr_current_name(), "menu.print"));
    assert(file_count == 1 && has_text(overflow, "Page 2"));
    EXPECT_RANGE(int, i, 0, MAX_FILES, strcmp(first[i].name, file_entries[0].name));
    pager = lv_obj_get_child(overflow, 0);
    assert(lv_obj_has_state(lv_obj_get_child(pager, -1), LV_STATE_DISABLED));
    EXPECT_SCAN(lv_obj_get_child(pager, 0), file_count == MAX_FILES && more_files && has_text(overflow, "Page 1"));
    EXPECT_RANGE(int, i, 0, MAX_FILES, !strcmp(first[i].name, file_entries[i].name));
    /* A late identity reply on Next must not hide the timed-out reader.
     * Reaping it preserves the offset even if the last job disappears. */
    send_click(file_buttons[0]);
    atomic_store(&delay_reap, true);
    EXPECT_SCAN(lv_obj_get_child(root(), 3), scan.pending && has_text(status_msg, locale_get("usb.review_timeout")));
    INPUT_STEP(identity, LATE, send_click(lv_obj_get_child(lv_obj_get_child(overflow, 0), -1)));
    assert(retry_listing && !scanning && file_offset == MAX_FILES);
    EXPECT_FLAG(has_text(overflow, locale_get("usb.waiting")), true, !has_text(overflow, locale_get("update.scanning")));
    EXPECT_SCREEN(refresh_print_with(LOST), scan.pending && retry_listing && file_offset == MAX_FILES);
    assert(has_text(overflow, locale_get("usb.waiting")));
    EXPECT_REFRESH(USB_LOOKUP_READY, scan.pending && !scanning && has_text(overflow, locale_get("usb.waiting")));
    assert(!unlink("usb/extra.gcode"));
    atomic_store(&delay_reap, false);
    until = test_ms() + 5000;
    POLL_SCREEN(until, &screen_print, retry_listing);
    finish_scan();
    assert(!file_count && has_text(overflow, "Page 2") && has_text(overflow, locale_get("print.no_files")));
    assert(!has_text(overflow, locale_get("update.incomplete")));
    assert(!close(open("usb/extra.gcode", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    tap_and_finish_scan(lv_obj_get_child(lv_obj_get_child(overflow, 0), 0));
    assert(file_count == MAX_FILES && more_files && !file_offset);
    /* Never continue a page walk on a replacement mount. */
    ++mount_id;
    tap_and_finish_scan(lv_obj_get_child(lv_obj_get_child(overflow, 0), -1));
    assert(file_count == MAX_FILES && !file_offset && has_text(overflow, "Page 1"));
    /* A queued page belongs to its drive. Replacement restarts at page one. */
    fail_next_page_lookup(overflow);
    ++mount_id;
    EXPECT_AFTER(refresh_print_with(USB_LOOKUP_READY), scanning && !has_text(overflow, locale_get("update.incomplete")));
    EXPECT_SCREEN(finish_scan(), file_count == MAX_FILES && !file_offset && has_text(overflow, "Page 1"));

    /* Removal clears the pager. */
    fail_next_page_lookup(overflow);
    usb_present = false;
    EXPECT_AFTER(refresh_print_with(USB_LOOKUP_READY), !retry_listing && !scanning && !file_offset && !file_count);
    assert(has_text(overflow, locale_get("preview.no_usb")));
    usb_present = true;
    assert(!unlink("usb/extra.gcode"));
    EXPECT_SCREEN(tap_and_finish_scan(refresh), lv_obj_get_child_count(lv_obj_get_child(root(), 1)) == 32);
    assert(!more_files && !file_offset);
    assert(!close(open("fail-read", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    EXPECT_SCAN(refresh, !has_text(root(), "test.gcode") && page_message("update.incomplete"));
    assert(lv_obj_get_child_count(lv_obj_get_child(root(), 1)) == 1);
    assert(!unlink("fail-read"));
    numbered_files(jobs, 1, 32, 0, NULL, 0);
    tap_and_finish_scan(refresh);
    lv_obj_t *list = lv_obj_get_child(root(), 1);
    assert(lv_obj_get_child_count(list) == 1 && has_text(list, "test.gcode"));
    send_click(lv_obj_get_child(list, 0));
    /* A replacement with the same filename invalidates selection at Review and at refresh. */
    lv_obj_t *review = lv_obj_get_child(root(), 3);
    for (int tap = 1; tap >= 0; --tap) {
        ++mount_id;
        if (tap) {
            EXPECT_CLICK(review, !strcmp(screen_mgr_current_name(), "menu.print"));
        } else {
            screen_print.refresh();
        }
        EXPECT_SCREEN(finish_scan(), page_message("print.select_usb_file"));
        send_click(lv_obj_get_child(list, 0));
    }
    assert(!close(open("hold-file", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    atomic_store(&freeze_deadline, true);
    send_click(review);
    EXPECT_AFTER(wait_for_marker("reading-file"), page_message("update.scanning"));
    atomic_store(&freeze_deadline, false);
    EXPECT_SCAN(refresh, !strcmp(screen_mgr_current_name(), "menu.print") && has_text(root(), "test.gcode"));
    assert(!unlink("hold-file") && !unlink("reading-file"));
    assert(!sem_destroy(&scan_reaped));
    send_click(lv_obj_get_child(list, 0));
    atomic_store(&delay_reap, true);
    EXPECT_SCAN(review, scan.pending && !retry_review && has_text(root(), "USB timed out. Tap Review print."));
    assert(!page_message("usb.waiting"));
    send_click(review);
    EXPECT_SCREEN(screen_print.refresh(), retry_review && !scanning && scan.pending);
    assert(has_text(root(), "Waiting for USB to retry review..."));
    /* A late lookup keeps that request. It starts once the reader has gone. */
    EXPECT_SCREEN(refresh_print_with(LATE), retry_review && !scanning && scan.pending && selected_idx == 0);
    identity = USB_LOOKUP_READY;
    atomic_store(&delay_reap, false);
    until = test_ms() + 5000;
    POLL_SCREEN(until, &screen_print, retry_review);
    EXPECT_SCREEN(finish_scan(), !strcmp(screen_mgr_current_name(), "print.review"));
    assert(page_message("print.requirements"));
    EXPECT_SCREEN(screen_mgr_pop(), !strcmp(screen_mgr_current_name(), "menu.print") && has_text(list, "test.gcode"));
    assert(!close(open("wrong-file", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    EXPECT_SCREEN(tap_and_finish_scan(review), page_message("print.changed"));
    assert(!page_message("print.requirements"));
    screen_mgr_pop();
    assert(!unlink("wrong-file"));
    /* Refresh clears the list and asks once. Repeated requests would starve the helper. */
    identity = LATE;
    EXPECT_CLICK(refresh, fresh_lookup && retry_listing && !scanning && !has_text(list, "test.gcode"));
    for (int i = 0; i < 4; ++i) {
        assert(page_message("update.scanning"));
        assert(!page_message("update.incomplete"));
        EXPECT_SCREEN(screen_print.refresh(), !fresh_lookup && !kept_drive && retry_listing && !scanning);
    }
    /* The failure notice persists until the next answer. */
    refresh_print_with(LOST);
    identity = LATE;
    for (int i = 0; i < 2; ++i) {
        assert(retry_listing && !scanning && page_message("update.incomplete"));
        assert(!page_message("update.scanning"));
        screen_print.refresh();
    }
    /* The first reply pins the same drive again without a tap. */
    EXPECT_REFRESH(USB_LOOKUP_READY, scanning && !retry_listing && !page_message("update.incomplete"));
    second_drive = 999;
    EXPECT_SCREEN(screen_print.refresh(), kept_drive == mount_id && listed_drive == mount_id);
    second_drive = 0;
    EXPECT_SCREEN(finish_scan(), has_text(list, "test.gcode") && !page_message("update.incomplete"));
    /* The same for a Refresh whose own lookup fails. A second Refresh
     * during the next late lookup says that it is scanning again. */
    INPUT_STEP(identity, LOST, EXPECT_CLICK(refresh, retry_listing && !scanning && !has_text(list, "test.gcode")));
    assert(page_message("update.incomplete"));
    assert(!page_message("update.scanning"));
    INPUT_STEP(identity, LATE, EXPECT_CLICK(refresh, retry_listing && page_message("update.scanning")));
    assert(!page_message("update.incomplete"));
    EXPECT_SCREEN(refresh_print_with(USB_LOOKUP_READY), scanning);
    EXPECT_SCREEN(finish_scan(), has_text(list, "test.gcode") && !page_message("update.incomplete"));
    /* A second drive does not disturb a scan. Another Refresh that stops the
     * scan finds it, whether the lookup answers at once or late. */
    for (int late = 0; late < 2; ++late) {
        hold_directory_scan(refresh);
        second_drive = 999;
        EXPECT_SCREEN(screen_print.refresh(), scanning && !discard_scan && kept_drive == mount_id);
        identity = late ? LATE : USB_LOOKUP_READY;
        EXPECT_CLICK(refresh, scanning && discard_scan && !kept_drive);
        assert(!unlink("hold-scan") && !unlink("reading"));
        identity = USB_LOOKUP_READY;
        EXPECT_SCREEN(finish_scan(), listed_drive == second_drive && has_text(list, "test.gcode"));
        /* The first drive appears again once this one has gone. */
        INPUT_STEP(second_drive, 0, screen_print.refresh());
        EXPECT_SCREEN(finish_scan(), listed_drive == mount_id && has_text(list, "test.gcode"));
    }
    /* Drop a scan on lookup failure, then resume on the original drive. */
    hold_directory_scan(refresh);
    EXPECT_REFRESH(LOST, scanning && discard_scan && page_message("update.incomplete"));
    assert(!page_message("update.scanning"));
    assert(!unlink("hold-scan") && !unlink("reading"));
    /* The operator asked for no other drive, so a second one is no answer. */
    EXPECT_SCREEN(INPUT_STEP(second_drive, 999, refresh_print_with(USB_LOOKUP_READY)), kept_drive == mount_id);
    assert(page_message("update.scanning"));
    assert(!page_message("update.incomplete"));
    EXPECT_SCREEN(finish_scan(), has_text(list, "test.gcode") && !page_message("update.incomplete"));
    /* Review during a late lookup is kept too. A lookup that fails drops
     * it, with the rows that can no longer be trusted, and says so. */
    EXPECT_SCREEN(request_late_review(list, review), retry_review && !scanning && selected_idx == 0);
    assert(has_text(status_msg, locale_get("update.scanning")));
    EXPECT_SCREEN(refresh_print_with(LOST), !retry_review && !scanning && !has_text(list, "test.gcode"));
    assert(has_text(status_msg, locale_get("update.incomplete")));
    assert(has_text(list, locale_get("update.incomplete")) && retry_listing);
    refresh_print_with(USB_LOOKUP_READY);
    EXPECT_AFTER(expect_test_listing(list), listed_drive == mount_id);
    second_drive = 0;
    /* A replacement drive drops it as well: its list appears instead. */
    EXPECT_SCREEN(request_late_review(list, review), retry_review);
    ++mount_id;
    EXPECT_SCREEN(refresh_print_with(USB_LOOKUP_READY), !retry_review && selected_idx == -1 && !scan.name[0]);
    EXPECT_AFTER(expect_test_listing(list), page_message("print.select_usb_file"));
    /* Refresh withdraws it and reads the list again. */
    request_late_review(list, review);
    EXPECT_CLICK(refresh, !retry_review && retry_listing && !scanning && !kept_drive);
    EXPECT_SCREEN(refresh_print_with(USB_LOOKUP_READY), scanning && !scan.name[0]);
    expect_test_listing(list);
    /* Without a selection there is nothing to keep. */
    identity = LATE;
    EXPECT_CLICK(review, !retry_review && has_text(status_msg, locale_get("print.select_first")));
    /* Closing the screen cancels it: the reopened list starts no review. */
    send_click(lv_obj_get_child(list, 0));
    EXPECT_CLICK(review, retry_review);
    EXPECT_SCREEN(screen_mgr_pop(), !retry_review);
    INPUT_STEP(identity, USB_LOOKUP_READY, select_row(7, 1, "menu.print"));
    refresh = lv_obj_get_child(lv_obj_get_child(root(), 0), -1);
    list = lv_obj_get_child(root(), 1);
    review = lv_obj_get_child(root(), 3);
    screen_print.refresh();
    /* The list can be complete by now. A review would have named its file. */
    assert(!scan.name[0]);
    expect_test_listing(list);
    /* Waiting for Review never restarts the lookup. The first matching drive wins. */
    EXPECT_SCREEN(request_late_review(list, review), fresh_lookup && kept_drive == mount_id);
    for (int i = 0; i < 6; ++i) {
        assert(retry_review && !scanning && selected_idx == 0);
        assert(!page_message("update.incomplete"));
        EXPECT_SCREEN(screen_print.refresh(), !fresh_lookup && kept_drive == mount_id);
    }
    EXPECT_AFTER(refresh_print_with(USB_LOOKUP_READY), !retry_review && scanning && !strcmp(scan.name, "test.gcode"));
    until = test_ms() + 5000;
    POLL_SCREEN(until, NULL, !atomic_load(&scan.done));
    EXPECT_SCREEN(refresh_print_with(LATE), scanning && !strcmp(screen_mgr_current_name(), "menu.print"));
    identity = USB_LOOKUP_READY;
    EXPECT_SCREEN(finish_scan(), !strcmp(screen_mgr_current_name(), "print.review"));
    assert(page_message("print.requirements"));
    assert(has_pair(root(), "Installed", "Generic PETG   /   0.6"));
    assert(has_pair(root(), "File requires", "Unknown   /   0.4"));
    /* The fixture has no preview, so the review shows the fallback frame. */
    assert(!picture.data && page_message("print.no_preview"));
    assert(page_message("print_conflict.title"));
    EXPECT_FLAG(page_message("preview.read_only"), true, !page_message("print.start"));
    assert(!page_message("print_conflict.continue"));
    /* Late, ready and late again keep the review open. Only loss closes it. */
    identity = LATE;
    for (int i = 0; i < 8; ++i) {
        screen_review.refresh();
        assert(kept_drive == mount_id && !strcmp(screen_mgr_current_name(), "print.review"));
    }
    identity = USB_LOOKUP_READY;
    EXPECT_SCREEN(screen_review.refresh(), !strcmp(screen_mgr_current_name(), "print.review"));
    identity = LATE;
    EXPECT_SCREEN(screen_review.refresh(), !strcmp(screen_mgr_current_name(), "print.review"));
    identity = LOST;
    ended = lookups_ended;
    screen_review.refresh();
    /* The review returns to its own list, which keeps polling. */
    assert(lookups_ended == ended);
    assert(!strcmp(screen_mgr_current_name(), "menu.print") && !has_text(root(), "test.gcode"));
    assert(!page_message("preview.no_usb") && !scanning && retry_listing);
    refresh_print_with(USB_LOOKUP_READY);
    finish_scan();
    send_click(lv_obj_get_child(list, 0));
    EXPECT_SCREEN(tap_and_finish_scan(review), !strcmp(screen_mgr_current_name(), "print.review"));
    /* One failed lookup closes the review even when the list behind it
     * then gets an answer. The list does not keep its rows as if nothing
     * had happened: it says why, and reads the drive again by itself. */
    lose_once = true;
    EXPECT_SCREEN(screen_review.refresh(), !lose_once && !strcmp(screen_mgr_current_name(), "menu.print"));
    assert(!has_text(root(), "test.gcode") && retry_listing && !scanning);
    assert(page_message("update.incomplete"));
    EXPECT_SCREEN(screen_print.refresh(), scanning && !page_message("update.incomplete"));
    EXPECT_SCREEN(finish_scan(), has_text(list, "test.gcode") && !page_message("update.incomplete"));
    send_click(lv_obj_get_child(list, 0));
    EXPECT_SCREEN(tap_and_finish_scan(review), !strcmp(screen_mgr_current_name(), "print.review"));
    usb_present = false;
    EXPECT_SCREEN(screen_review.refresh(), !strcmp(screen_mgr_current_name(), "menu.print"));
    assert(!has_text(root(), "test.gcode"));
    /* Each folder scan and review runs in a fresh child. A replacement
     * stick must start at the root, even if it has the same nested job. */
    EXPECT_RESULT(mkdir("usb/Parts", 0700), 0, !rename("usb/test.gcode", "usb/Parts/Macro Lens.gcode"));
    /* Open Print from USB with a stick in while the helper is still late.
     * The list appears when it answers, without a tap. */
    screen_mgr_pop();
    usb_present = true;
    INPUT_STEP(identity, LATE, select_row(7, 1, "menu.print"));
    for (int i = 0; i < 8; ++i) {
        EXPECT_AFTER(screen_print.refresh(), !scanning && !file_count && page_message("update.scanning"));
        assert(!page_message("update.incomplete"));
    }
    /* Lookups that fail say so, and the list still appears without a tap. */
    identity = LOST;
    for (int i = 0; i < 3; ++i) {
        EXPECT_SCREEN(screen_print.refresh(), !scanning && !file_count && retry_listing);
        assert(page_message("update.incomplete"));
        assert(!page_message("update.scanning"));
    }
    /* A screen opened again while they still fail reports it again. */
    screen_mgr_pop();
    EXPECT_SCREEN(select_row(7, 1, "menu.print"), retry_listing && page_message("update.incomplete"));
    assert(!page_message("update.scanning"));
    EXPECT_AFTER(refresh_print_with(USB_LOOKUP_READY), scanning && !page_message("update.incomplete"));
    EXPECT_SCREEN(finish_scan(), !page_message("update.incomplete"));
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
    EXPECT_SCAN(refresh, file_count == 2 && has_text(list, "Parts") && has_text(list, "shown.gcode"));
    assert(!has_text(list, "System Volume Information") && !has_text(list, "hidden.gcode"));
    assert(!page_message("update.incomplete"));
    assert(!close(open("not-hidden", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    tap_and_finish_scan(refresh);
    assert(file_count == 4 && has_text(list, "System Volume Information") && has_text(list, "hidden.gcode"));
    assert(!unlink("not-hidden"));
    /* An entry whose attributes cannot be read is never taken as visible.
     * The preview shows no list that it could not check. */
    assert(!close(open("usb/unreadable.gcode", O_CREAT | O_EXCL | O_WRONLY, 0600)));
    EXPECT_SCREEN(tap_and_finish_scan(refresh), !file_count && page_message("update.incomplete"));
    assert(!has_text(list, "shown.gcode") && !has_text(list, "unreadable.gcode"));
    assert(!unlink("usb/unreadable.gcode") && !unlink("usb/hidden.gcode") && !unlink("usb/shown.gcode"));
    assert(!rmdir("usb/System Volume Information"));
    EXPECT_SCREEN(tap_and_finish_scan(refresh), file_count == 1 && has_text(list, "Parts"));
    /* A folder tap that meets a failed lookup says that the scan is
     * incomplete. The folder stays chosen and opens by itself when a
     * lookup answers. */
    identity = LOST;
    EXPECT_CLICK(lv_obj_get_child(list, 0), fresh_lookup && retry_listing && !scanning && !strcmp(folder, "Parts/"));
    for (int i = 0; i < 2; ++i) {
        assert(has_text(list, locale_get("update.incomplete")));
        assert(!has_text(list, locale_get("update.scanning")));
        screen_print.refresh();
    }
    EXPECT_REFRESH(USB_LOOKUP_READY, scanning && !retry_listing && !page_message("update.incomplete"));
    EXPECT_SCREEN(finish_scan(), has_text(list, LV_SYMBOL_UP) && has_text(list, "Macro Lens.gcode"));
    assert(!page_message("update.incomplete"));
    send_click(lv_obj_get_child(list, 1));
    EXPECT_SCAN(review, has_text(root(), "Parts/Macro Lens.gcode") && page_message("preview.read_only"));
    assert(!page_message("print.import") && !page_message("print.start"));
    screen_mgr_pop();
    assert(!rename("usb/Parts/Macro Lens.gcode", "usb/Parts/test.ufp"));
    tap_and_finish_scan(refresh);
    tap_and_finish_scan(lv_obj_get_child(list, 0));
    send_click(lv_obj_get_child(list, 1));
    EXPECT_SCAN(review, has_text(root(), "Parts/test.ufp") && page_message("print.archive"));
    assert(!page_message("print.import") && !page_message("print.start"));
    assert(!rename("usb/Parts/test.ufp", "usb/Parts/Macro Lens.gcode"));
    ++mount_id;
    screen_review.refresh();
    EXPECT_SCREEN(finish_scan(), !strcmp(screen_mgr_current_name(), "menu.print") && has_text(list, "Parts"));
    assert(!has_text(list, LV_SYMBOL_UP) && !selected_path[0]);
    usb_present = false;
    assert(!rename("usb/Parts/Macro Lens.gcode", "usb/test.gcode") && !rmdir("usb/Parts"));
    assert(!unlink("usb/link.gcode") && !unlink("usb/test.gcode") && !rmdir("usb"));
    assert(!unlink("uci"));
    EXPECT_CLICK(refresh,
                 page_message("preview.no_usb") && !has_text(root(), "test.gcode"));
    screen_mgr_pop();
}

static sem_t published, resume_worker;
static bool pause_publication;

/* Stop inside read_result after publishing the fully received buffer,
 * before the worker tests cancellation and tries to reclaim it. */
static void thumbnail_published(void)
{
    INJECT_WHEN(pause_publication, OBSERVE_AFTER(assert(!sem_post(&published)), wait_for_signal(&resume_worker)));
}

FIXTURE_REPLY(static void *receive_thumbnail(void *arg), CHECKED_VALUE(read_result(*(int *)arg), NULL))

static void check_thumbnail_exit(void)
{
    FIXTURE_OUTPUT(int pair[2], !scanning && !socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair));
    static const unsigned char pixels[116 * 116 * 2] = {1};
    print_preview_t data = {0};
    memcpy(scan.name, "job.ufp", sizeof("job.ufp"));
    assert(!sem_init(&published, 0, 0) && !sem_init(&resume_worker, 0, 0));
    assert(send(pair[0], &data, sizeof(data), 0) == sizeof(data));
    assert(send(pair[0], pixels, sizeof(pixels), 0) == sizeof(pixels));
    scanning = pause_publication = true;
    atomic_store(&scan.cancel, false);
    FIXTURE_OUTPUT(pthread_t worker, !pthread_create(&worker, NULL, receive_thumbnail, &pair[1]));
    EXPECT_AFTER(wait_for_signal(&published), atomic_load(&scan.pixels) && !atomic_load(&scan.cancel));
    EXPECT_AFTER(print_destroy(), !atomic_load(&scan.pixels) && atomic_load(&scan.cancel));
    assert(!sem_post(&resume_worker) && !pthread_join(worker, NULL));
    assert(!atomic_load(&scan.pixels));
    scanning = pause_publication = false;
    assert(!sem_destroy(&published) && !sem_destroy(&resume_worker));

    /* Also cover completed, already cancelled and thumbnail-less results. */
    for (int pass = 0; pass < 3; ++pass) {
        assert(send(pair[0], &data, sizeof(data), 0) == sizeof(data));
        EXPECT_WHEN(pass != 2, send(pair[0], pixels, sizeof(pixels), 0) == sizeof(pixels));
        scanning = true;
        atomic_store(&scan.cancel, false);
        if (pass == 1)
            print_destroy();
        EXPECT_FLAG(read_result(pair[1]), true, (atomic_load(&scan.pixels) != NULL) == (pass == 0));
        if (pass != 1)
            print_destroy();
        assert(!atomic_load(&scan.pixels));
        scanning = false;
    }
    assert(!close(pair[0]) && !close(pair[1]));
}

static void expect_update_result(lv_obj_t *scan, const char *expected)
{
    long long deadline = test_ms() + 5000;
    POLL_SCREEN(deadline, &screen_update, lv_obj_has_state(scan, LV_STATE_DISABLED));
    EXPECT_FLAG(has_text(root(), expected), true, page_message("update.disabled"));
}

FIXTURE_ACTION(static void check_update_scan(lv_obj_t *scan, const char *expected),
               OBSERVE_AFTER(send_click(scan), expect_update_result(scan, expected)))

/* Every fixture carries only the Deneb envelope marker, and the stand-in
 * usign refuses its signature. */
static const char *deneb_found(int count)
{
    static char text[160];
    fixture_format(text, "%s  %d\n%s%s", locale_get("update.count"), count,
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
    fixture_write_fd(open("usign", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0700), usign, sizeof(usign) - 1);
    fixture_write_fd(open("update-key.pub", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600), key, sizeof(key) - 1);
    char image[100] = "preview";
    memcpy(image + sizeof(image) - 72, "DENEB002", 8);
    fixture_write_fd(open("usb/test.bin", O_WRONLY | O_CREAT | O_EXCL, 0600), image, sizeof(image));
    EXPECT_AFTER(select_row(5, 1, "maintenance.update_firmware"), page_message("update.disabled"));
    assert(lv_obj_get_child_count(root()) == 2); /* The text and one button. */
    FIXTURE_RESULT(lv_obj_t *scan, lv_obj_get_child(root(), -1), has_text(scan, locale_get("update.rescan")));
    /* A directory at the old path does not establish a mounted stick. */
    INPUT_STEP(usb_present, false, check_update_scan(scan, locale_get("preview.no_usb")));
    usb_present = true;
    /* Only the tap requests fresh identity. Refreshes wait through a late boot. */
    INPUT_STEP(identity, LATE, EXPECT_CLICK(scan, fresh_lookup && !kept_drive));
    for (int i = 0; i < 20; ++i) {
        assert(lv_obj_has_state(scan, LV_STATE_DISABLED) && atomic_load(&result) == CHECKING);
        assert(page_message("update.scanning"));
        assert(!page_message("update.incomplete"));
        EXPECT_SCREEN(screen_update.refresh(), !fresh_lookup);
    }
    INPUT_STEP(identity, USB_LOOKUP_READY, expect_update_result(scan, deneb_found(1)));
    /* A late confirmation keeps the count. A new disk withdraws it. */
    identity = LATE;
    for (int i = 0; i < 20; ++i) {
        screen_update.refresh();
        assert(!fresh_lookup && kept_drive == mount_id && has_text(root(), deneb_found(1)));
    }
    identity = USB_LOOKUP_READY;
    ++mount_id;
    EXPECT_SCREEN(screen_update.refresh(), page_message("update.incomplete"));
    /* A helper that the lookup gave up on ends the scan at once, before
     * any volume is opened, and withdraws a count it cannot confirm. */
    identity = LOST;
    EXPECT_CLICK(scan, !lv_obj_has_state(scan, LV_STATE_DISABLED) && atomic_load(&result) == -1);
    assert(page_message("update.incomplete"));
    INPUT_STEP(identity, USB_LOOKUP_READY, check_update_scan(scan, deneb_found(1)));
    EXPECT_SCREEN(INPUT_STEP(identity, LOST, screen_update.refresh()), page_message("update.incomplete"));
    assert(!lv_obj_has_state(scan, LV_STATE_DISABLED));
    /* The lookup may be late first and fail afterwards. Another scan looks
     * for any drive again. */
    INPUT_STEP(identity, LATE, EXPECT_CLICK(scan, !kept_drive));
    EXPECT_AFTER(screen_update.refresh(), lv_obj_has_state(scan, LV_STATE_DISABLED) && page_message("update.scanning"));
    INPUT_STEP(identity, LOST, screen_update.refresh());
    assert(!lv_obj_has_state(scan, LV_STATE_DISABLED) && page_message("update.incomplete"));
    identity = USB_LOOKUP_READY;
    FOR_EACH_TEXT(fault, "wrong-directory", "wrong-file", "fail-read", "swap-during-scan") {
        assert(!close(open(fault, O_WRONLY | O_CREAT | O_EXCL, 0600)));
        check_update_scan(scan, locale_get("update.incomplete"));
        assert(!unlink(fault));
    }
    /* Fill the directory to the limit. The child must still perform only
     * two live identity checks while checking every candidate's mount. */
    const char *candidates = "usb/candidate%d";
    numbered_files(candidates, 1, UPDATE_LIMIT, 0600, image, sizeof(image));
    check_update_scan(scan, deneb_found(128));
    numbered_files(candidates, 1, UPDATE_LIMIT, 0, NULL, 0);
    EXPECT_SCREEN(INPUT_STEP(usb_present, false, screen_update.refresh()), page_message("preview.no_usb"));
    assert(lv_obj_get_child_count(root()) == 2 && has_text(scan, locale_get("update.rescan")));

    /* Back must cancel the update reader even if readdir is blocked. */
    usb_present = true;
    assert(!sem_init(&scan_reaped, 0, 0));
    atomic_store(&freeze_deadline, true);
    hold_directory_scan(scan);
    OBSERVE_AFTER(screen_mgr_pop(), wait_for_signal(&scan_reaped));
    atomic_store(&freeze_deadline, false);
    assert(!sem_destroy(&scan_reaped));
    assert(!unlink("hold-scan") && !unlink("reading"));
    /* Back while the helper is still late ends the request. Nothing scans
     * when it answers afterwards, and the reopened page starts clean. */
    select_row(5, 1, "maintenance.update_firmware");
    scan = lv_obj_get_child(root(), -1);
    INPUT_STEP(identity, LATE, EXPECT_CLICK(scan, atomic_load(&result) == CHECKING));
    int ended = lookups_ended;
    screen_mgr_pop();
    identity = USB_LOOKUP_READY;
    assert(atomic_load(&result) == -1 && !update_pending && lookups_ended == ended + 1);
    select_row(5, 1, "maintenance.update_firmware");
    scan = lv_obj_get_child(root(), -1);
    assert(page_message("update.hint") && !lv_obj_has_state(scan, LV_STATE_DISABLED));
    check_update_scan(scan, deneb_found(1));
    screen_mgr_pop();
    usb_present = false;
    assert(!unlink("usb/test.bin") && !rmdir("usb"));
    assert(!unlink("usign") && !unlink("update-key.pub"));
}

static void wait_for_storage(lv_obj_t *web, const char *message)
{
    long long deadline = test_ms() + 5000;
    POLL_SCREEN(deadline, &screen_admin, lv_obj_has_state(web, LV_STATE_DISABLED));
    assert(!lv_obj_has_state(web, LV_STATE_DISABLED));
    EXPECT_FLAG(has_text(root(), message), true, !page_message("admin.format_note"));
    assert(!page_message("admin.format"));
    /* The preview dashboard is read-only and takes no pairing code. */
    assert(!page_message("admin.pair"));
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
        INPUT_STEP(clock_set, false, send_click(web));
        wait_for_storage(web, locale_get("admin.card_missing"));
        assert(has_text(page, locale_get("admin.clock_unset")));
        assert(!has_text(page, locale_english("admin.clock_unset")));
        clock_set = true;
        for (int on = 0; on < 2; ++on) {
            lv_label_set_text(ssh_line, locale_get(on ? "preview.ssh_check" : "preview.ssh_off"));
            lv_label_set_text_fmt(web_line, "%s    %s", locale_get("admin.web_ui"),
                                  locale_get(on ? "admin.on" : "admin.off"));
            EXPECT_AFTER(lv_obj_update_layout(page), lv_obj_get_width(ssh_line) <= lv_obj_get_content_width(ssh));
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
        return CHECKED_VALUE(rc || live_checks == 2, rc);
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
    FOR_FIXTURE_ROWS(i, names, (const char *), "x\xc2\xa2", "x\xe2\x82\xac", "x\xf0\x9f\x8c\x9f") {
        FIXTURE_RESULT(size_t length, strlen(names[i]), valid_filename_encoding(names[i], length));
        EXPECT_RANGE(size_t, cut, 2, length, !valid_filename_encoding(names[i], cut));
    }
    assert(argc == 2);
    locale_dir = open(argv[1], O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    FIXTURE_OUTPUT(char tmp[] = "./preview-XXXXXX", mkdtemp(tmp) && !chdir(tmp) && !mkdir(DENEB_SETUP_DIR, 0700));
    EXPECT_AFTER(work_dir = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC), locale_dir >= 0 && work_dir >= 0);
    lv_init();
    deneb_fonts_init();
    EXPECT_RESULT(locale_init("en"), 0, !strcmp(locale_get("usb.waiting"), "USB timed out. Tap the refresh icon."));
    setup_test_display(lv_display_create(320, 240), finish_frame);
    EXPECT_AFTER(screen_mgr_init(), deneb_setup_begin());
    check_setup_text("preview.setup_intro");
    step("until reboot", -1);
    step("No microSD", -2);
    INPUT_STEP(media, DENEB_SD_FIRST_USE, step("disabled", -1));
    step("8192 MiB, 2 partition", -1);
    INPUT_STEP(media, DENEB_SD_READY, step("trusted network", -2));
    step("microSD ready on partition 2", -1);
    check_setup_text("preview.setup_trust");
    EXPECT_SCREEN(step("trusted network", -1), setup_complete() && !deneb_setup_active() && inspections == 3);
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
    OBSERVE_AFTER(select_row(7, 5, "menu.maintenance"), check_update_info());
    locked(2, "maintenance.move_buildplate");
    locked(3, "maintenance.level_buildplate");
    select_row(5, 4, "diagnostics");
    screen_mgr_pop();
    screen_mgr_pop();
    EXPECT_SCREEN(select_row(7, 6, "menu.settings"), !page_message("settings.touch_sound"));
    assert(!page_message("settings.startup_sound"));
    assert(!page_message("settings.job_warnings"));
    select_row(9, 2, "settings.network");
    assert(has_text(root(), "Connecting to Fixture...") && has_text(root(), "not connected"));
    const char *cert_title = locale_get("network.web_cert_label");
    assert(has_pair(root(), cert_title, "Not created yet"));
    INPUT_STEP(link_up, true, select_row(8, 2, "settings.network"));
    assert(has_text(root(), "Connected to Fixture (radio)") && has_text(root(), "192.0.2.42 (static)"));
    wired_dhcp = true;
    EXPECT_SCREEN(select_row(8, 2, "settings.network"), has_text(root(), "192.0.2.42 (DHCP)"));
    INPUT_STEP(link_up, false, select_row(8, 2, "settings.network"));
    assert(!has_text(root(), "192.0.2.42") && has_text(root(), "not connected"));
    EXPECT_AFTER(locked(3, "network.wifi_power"), !page_message("network.disconnect_wifi"));
    assert(!page_message("network.setup_wifi"));
    locked(4, "network.import_wifi");
    locked(5, "network.import_eth");
    locked(6, "network.reset_eth");
    check_certificate_card(cert_title);
    screen_mgr_pop();
    locked(4, "settings.digital_factory");
    locked(5, "settings.frame_lighting");
    locked(8, "release.check");
    EXPECT_SCREEN(select_row(9, 6, "settings.factory_reset"), page_message("reset.disabled"));
    lv_obj_t *buttons = lv_obj_get_child(root(), -1);
    assert(lv_obj_has_state(lv_obj_get_child(buttons, 1), LV_STATE_DISABLED));
    EXPECT_CLICK(lv_obj_get_child(buttons, 0), !strcmp(screen_mgr_current_name(), "menu.settings"));
    INPUT_STEP(media, DENEB_SD_FIRST_USE, select_row(9, 3, "settings.admin"));
    lv_obj_t *ssh = lv_obj_get_child(root(), 1);
    lv_obj_t *web = lv_obj_get_child(root(), 3);
    assert(lv_obj_has_state(ssh, LV_STATE_DISABLED));
    wait_for_storage(web, locale_get("admin.card_idle"));
    /* A failed refresh leaves the previous card result visible. */
    fail_worker = true;
    EXPECT_SCREEN(select_row(7, -1, "settings.admin"), page_message("settings.save_failed"));
    EXPECT_FLAG(page_message("admin.card_idle"), true, !lv_obj_has_state(web, LV_STATE_DISABLED));
    fail_worker = false;
    INPUT_STEP(media, DENEB_SD_READY, select_row(7, -1, "settings.admin"));
    wait_for_storage(web, "microSD ready on partition 2");
    media = DENEB_SD_CHANGED;
    EXPECT_SCREEN(select_row(7, -1, "settings.admin"), !has_text(root(), "microSD ready on partition 2"));
    EXPECT_AFTER(wait_for_storage(web, locale_get("storage.changed")), !page_message("admin.card_idle"));
    assert(!page_message("storage.replace"));
    INPUT_STEP(media, DENEB_SD_MISSING, select_row(7, -1, "settings.admin"));
    EXPECT_AFTER(wait_for_storage(web, locale_get("admin.card_missing")), lv_obj_has_state(ssh, LV_STATE_DISABLED));
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(ssh, 0)), "SSH disabled"));
    assert(has_text(root(), "RAM preview. No changes to network settings."));
    assert(has_text(root(), "HTTPS status only. Anyone on this network can view it while enabled."));
    assert(has_text(web, "Web UI    Off - tap to turn on"));
    /* A refused start names the clock only when the clock is the cause,
     * and the next refresh clears either message. */
    INPUT_STEP(clock_set, false, send_click(web));
    wait_for_storage(web, "The clock is not set. Connect a network that provides the time, then try again.");
    EXPECT_FLAG(page_message("admin.unknown"), false, has_text(web, "Web UI    Off - tap to turn on"));
    /* Network time that arrives during the refused start does not hide it. */
    INPUT_STEP(time_arrives, true, send_click(web));
    EXPECT_SCREEN(wait_for_storage(web, locale_get("admin.clock_unset")), clock_set);
    INPUT_STEP(time_arrives, false, send_click(web));
    EXPECT_AFTER(wait_for_storage(web, locale_get("admin.unknown")), !page_message("admin.clock_unset"));
    select_row(7, -1, "settings.admin");
    EXPECT_AFTER(wait_for_storage(web, locale_get("admin.card_missing")), !page_message("admin.unknown"));
    assert(!page_message("admin.clock_unset"));
    check_admin_text();
    assert(!close(locale_dir) && !close(work_dir));
    locale_deinit();
    lv_deinit();
    assert(!unlink(DENEB_SETUP_DIR "/" SETUP_MARKER) && !unlink(DENEB_SETUP_LOCK));
    return CHECKED_VALUE(!rmdir(DENEB_SETUP_DIR) && !chdir("..") && !rmdir(tmp), 0);
}
