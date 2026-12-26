/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
/* Exercise the installed UI entry point on respawn, including the startup
 * branches that the screenshot backend omits. Drivers and IPC stay local. */
#undef BACKEND_COMM_STUB
#define main deneb_main
#include "../src/main.c"
#undef main
#include "../src/screens/screen_setup.c"
#include "../src/screens/screen_sd_format.c"
#include "print_profile.h"
#include "system_language.h"
#include "frame_light.h"
#include "command_format.h"
#include "settings_store.h"

#include <assert.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/wait.h>

void test_image_maintenance(void);

static unsigned flush_count;
static deneb_sd_state_t media = DENEB_SD_MISSING;

deneb_sd_state_t deneb_sd_prepare(void) { return media; }
static uint64_t inserted;
static unsigned confirmations;
static bool supported;
bool deneb_sd_format_supported(void) { return supported; }
uint64_t deneb_sd_replacement_choices(uint64_t *reformat)
{
    return *reformat = inserted;
}
uint64_t deneb_sd_format_offer(deneb_sd_layout_t *layout)
{
    *layout = (deneb_sd_layout_t){.log_sectors = 2097152, .data_sectors = 5713300};
    return 42;
}
bool deneb_sd_replacement_matches(uint64_t replacement, uint64_t format)
{
    return replacement == inserted && format == 42;
}
int deneb_sd_format_lock(void) { assert(0); return -1; }
deneb_sd_state_t deneb_sd_format(uint64_t token, int lock)
{
    (void)token;
    (void)lock;
    assert(0);
    return DENEB_SD_UNKNOWN;
}
uint64_t deneb_sd_offer_replacement(void) { return inserted; }
deneb_sd_state_t deneb_sd_accept_replacement(uint64_t token)
{
    ++confirmations;
    if (!token || token != inserted)
        return DENEB_SD_UNKNOWN;
    media = DENEB_SD_READY;
    return media;
}

static unsigned light_calls;
static unsigned reject_light_call;
static unsigned lost_light_call;
static char light_command[2][32];
int backend_send_gcode(const char *gcode)
{
    assert(light_calls < 2 && gcode && strlen(gcode) < sizeof(light_command[0]));
    memcpy(light_command[light_calls], gcode, strlen(gcode) + 1);
    ++light_calls;
    if (light_calls == lost_light_call)
        return DENEB_COMMAND_UNCONFIRMED;
    return light_calls == reject_light_call ? -1 : 0;
}

static mode_t fail_sync;
static bool skip_first_sync;
static mode_t interrupt_sync;
static bool delay_exit;
static pid_t delayed;
static int lose_status;
pid_t __real_waitpid(pid_t, int *, int);
pid_t __wrap_waitpid(pid_t pid, int *status, int options)
{
    pid_t result = __real_waitpid(pid, status, options);
    if (lose_status && result > 0 && !--lose_status) {
        /* Only a normal reply carries a status. A save that reaps without
         * one has timed out and killed the child it was meant to lose. */
        assert(status && WIFEXITED(*status) && !WEXITSTATUS(*status));
        errno = ECHILD;
        return -1;
    }
    return result;
}

int __real_kill(pid_t pid, int sig);
int __wrap_kill(pid_t pid, int sig)
{
    /* Model an outstanding commit still in kernel I/O after SIGKILL. */
    if (delay_exit && sig == SIGKILL) {
        if (pid > 0)
            delayed = pid;
        return 0;
    }
    return __real_kill(pid, sig);
}

int __real_fsync(int fd);
int __wrap_fsync(int fd)
{
    struct stat st;
    assert(!fstat(fd, &st));
    if (interrupt_sync && (st.st_mode & S_IFMT) == interrupt_sync)
        _exit(0); /* Lose the UI process before it can roll back the marker. */
    if (fail_sync && (st.st_mode & S_IFMT) == fail_sync) {
        if (skip_first_sync) {
            skip_first_sync = false;
            return __real_fsync(fd);
        }
        fail_sync = 0;
        errno = EIO;
        return -1;
    }
    return __real_fsync(fd);
}

int __wrap_system(const char *command)
{
    (void)command;
    assert(0 && "image settings must not call system()");
    return -1;
}

/* Stage and commit into separate files so a fresh process only sees
 * settings that really reached commit. No system UCI or flash access. */
static void create_uci(void)
{
    FILE *f = fopen("uci", "wx");
    assert(f);
    fputs("#!/bin/sh\nset -eu\n"
          "if [ \"$1\" = -q ]; then shift; fi\n"
          "if [ \"$1\" = -t ]; then\n"
          "    case $2 in ./deneb-settings-?????? ) ;; *) exit 2 ;; esac\n"
          "    test -d \"$2\"\n"
          /* Only commit inherits the guard. A separate flock below
           * tests the lock itself, which the parent also holds. */
          "    guard=no\n"
          "    for fd in /proc/$$/fd/*; do\n"
          "        if [ \"$fd\" -ef .uci/deneb ]; then guard=yes; fi\n"
          "    done\n"
          "    case $3:$guard in set:no|commit:yes) ;; *) exit 4 ;; esac\n"
          /* Match libuci's shared read and then try to stage another
           * writer's change during both set and commit. */
          "    flock -sn .uci/deneb /bin/true\n"
          "    if flock -xn -E 88 .uci/deneb /bin/true; then exit 3; else test \"$?\" = 88; fi\n"
          "    delta=\"$2/deneb\"\n"
          "    shift 2\n"
          "fi\n"
          "test \"$#\" = 2\n"
          "case $1:$2 in\n"
          "  set:deneb.system.language=nl|set:deneb.system.nozzle_size=0.6|"
          "set:deneb.frame_light=frame_light|set:deneb.frame_light.enabled=?|"
          "set:deneb.frame_light.brightness=*)\n"
          "    echo \"$2\" >> \"$delta\"\n"
          "    if [ -e stall-set ]; then exec /bin/sleep 20; fi\n"
          "    test ! -e fail-set\n"
          "    case $2 in deneb.frame_light.brightness=*) test ! -e fail-light ;; esac ;;\n"
          "  set:deneb.system.material_guid=*|set:deneb.system.nozzle_material_guid=*)\n"
          "    echo \"$2\" >> \"$delta\" ;;\n"
          "  show:deneb.system)\n"
          "    if [ -e stall-show ]; then exec /bin/sleep 20; fi\n"
          "    echo \"$2=system\"\n"
          "    for key in deneb.system.*_guid; do\n"
          "        read -r value < \"$key\" || value=\n"
          "        test -z \"$value\" || echo \"$key='$value'\"\n"
          "    done\n"
          /* The panel selects a material before the reader can act. */
          "    if [ -e select ]; then ./select --select; fi ;;\n"
          "  commit:deneb)\n"
          "    if [ -e stall-commit ]; then exec /bin/sleep 20; fi\n"
          "    test ! -e fail-commit\n"
          "    while IFS='=' read -r key value; do\n"
          "        i=0\n"
          "        while [ -e delay ] && [ \"$i\" -lt 250 ]; do\n"
          "            /bin/sleep 0.02; i=$((i+1))\n"
          "        done\n"
          "        echo \"$value\" > \"$key\"\n"
          "    done < \"$delta\"\n"
          "    if [ -e stall-after-commit ]; then exec /bin/sleep 20; fi ;;\n"
          "  get:deneb.system.*|get:deneb.frame_light.*) /bin/cat \"$2\" ;;\n"
          "  *) exit 2 ;;\nesac\n", f);
    assert(!fclose(f) && !chmod("uci", 0700) && !setenv("PATH", ".", 1));
}

static void fresh_process(const char *mode)
{
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        execl("/proc/self/exe", "deneb-setup-tests", mode, (char *)NULL);
        _exit(1);
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

static void test_delayed_commit(void)
{
    FILE *flag = fopen("delay", "wx");
    assert(flag && !fclose(flag));
    delay_exit = true;
    alarm(8);
    assert(deneb_settings_save("deneb.system.language", "deneb.system.language=nl") ==
           DENEB_SAVE_UNCONFIRMED);
    delay_exit = false;
    assert(delayed > 0 && waitpid(delayed, NULL, WNOHANG) == 0);
    assert(deneb_background_action_exclusive(DENEB_SETUP_LOCK) < 0);
    /* A plain UCI writer does not know about Deneb's maintenance lock. */
    int delta = open(".uci/deneb", O_RDWR | O_CLOEXEC);
    assert(delta >= 0 && flock(delta, LOCK_EX | LOCK_NB) == -1 && errno == EWOULDBLOCK);
    fresh_process("--busy");
    assert(access("deneb.system.language", F_OK) < 0 && errno == ENOENT);
    assert(!unlink("delay"));
    int status;
    assert(waitpid(delayed, &status, 0) == delayed && WIFEXITED(status) && !WEXITSTATUS(status));
    alarm(0);
    assert(!flock(delta, LOCK_EX | LOCK_NB) && !close(delta));
    assert(!unlink("deneb.system.language"));
    int idle = deneb_background_action_exclusive(DENEB_SETUP_LOCK);
    assert(idle >= 0 && !close(idle));
    fresh_process("--available");
    assert(!unlink("deneb.system.nozzle_size"));
}

#define PETG_GUID "1cbfaeb3-1906-4b26-b2e7-6f777a8c197a"

/* The Web answers for PLA while the panel selects PETG. Only one of them can
 * save, and the answer never confirms PETG. */
static void test_confirmation_race(void)
{
    static char *const pla_after_petg[] = {
        DENEB_PROFILE_MATERIAL_KEY "=" DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID,
        DENEB_PROFILE_NOZZLE_MATERIAL_KEY "=" PETG_GUID, NULL
    };
    char self[PATH_MAX];
    ssize_t length = readlink("/proc/self/exe", self, sizeof(self) - 1);
    assert(length > 0);
    self[length] = '\0';
    deneb_print_profile_materials_t now;
    assert(!deneb_settings_save_group(pla_after_petg) && !deneb_print_profile_read_materials(&now));
    assert(!strcmp(now.older, PETG_GUID) && !*now.confirmed);
    /* The read of a save has its time limit too: it holds the locks. */
    FILE *stall = fopen("stall-show", "wx");
    assert(stall && !fclose(stall));
    alarm(5);
    deneb_settings_confirm_material(DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID);
    alarm(0);
    assert(waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD && !unlink("stall-show"));
    assert(!deneb_print_profile_read_materials(&now) && !strcmp(now.older, PETG_GUID));
    assert(!symlink(self, "select"));
    deneb_settings_confirm_material(DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID);
    assert(!unlink("select") && !deneb_print_profile_read_materials(&now));
    assert(!strcmp(now.confirmed, DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID));
    /* The panel can save again at once. */
    fresh_process("--select-later");
    assert(!deneb_print_profile_read_materials(&now) && !strcmp(now.selected, PETG_GUID));
    assert(!strcmp(now.older, DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID) && !*now.confirmed);
    /* An answer for the material before that selection comes too late. */
    deneb_settings_confirm_material(DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID);
    assert(!deneb_print_profile_read_materials(&now) && !*now.confirmed);
    assert(!unlink(DENEB_PROFILE_MATERIAL_KEY) && !unlink(DENEB_PROFILE_NOZZLE_MATERIAL_KEY));
}

static lv_obj_t *blank(void)
{
    return ui_create_screen(0, 0, false);
}

const screen_ops_t screen_home = {.name = "home", .create = blank};
const screen_ops_t screen_status = {.name = "status", .create = blank, .show_back = true};
const screen_ops_t screen_print_conflict = {0};
int print_conflict_has_pending(void) { return 0; }
bool print_conflict_close_if_answered(void) { return false; }
const screen_ops_t screen_notice = {0};
bool notice_screen_pending(void) { return false; }
bool fault_screen_poll(const char *current) { (void)current; return false; }
bool stop_screen_close_if_over(void) { return false; }
bool plate_screen_poll(const char *current) { (void)current; return false; }
bool notice_screen_close_if_cleared(void) { return false; }
void notice_screen_check_update(void) {}

void idle_display_start(void) { assert(0); } /* No touch device in this fixture. */
int touch_driver_init(void) { return 0; }
void touch_driver_deinit(void) {}
int touch_driver_get_fd(void) { return -1; }
void touch_driver_service_events(void) { assert(0); }
int backend_init(void) { return 0; }
void backend_deinit(void) {}
int backend_get_status_fd(void) { return -1; }
bool backend_status_readable(void) { return false; }
uint32_t backend_status_expiry_wait_ms(uint32_t now) { (void)now; return 0; }
int backend_print_start_allowed(void) { return 0; }
const printer_state_t *backend_get_state(void) { static const printer_state_t offline; return &offline; }
int backend_has_stoppable_print_context(void) { return 0; }
int backend_has_abort_print_context(void) { return 0; }
void fb_driver_present(void) {}
void fb_driver_deinit(void) {}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    assert(area && pixels);
    ++flush_count;
    lv_display_flush_ready(display);
}

int fb_driver_init(void)
{
    /* Replace main's monotonic clock with manual ticks so the child can
     * advance the production startup timers without sleeping. */
    lv_tick_set_cb(NULL);
    static uint16_t buffer[320 * 40];
    lv_display_t *display = lv_display_create(320, 240);
    assert(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, buffer, NULL, sizeof(buffer), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush);
    return 0;
}

/* The page is a column: title, text, storage choices if any, buttons. */
static lv_obj_t *setup_page(void)
{
    assert(!strcmp(screen_mgr_current_name(), "setup.title"));
    lv_obj_t *root = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_update_layout(root);
    int parts = lv_obj_get_child_count(root);
    assert(parts == 3 || parts == 4);
    int above = -1;
    for (int i = 0; i < parts; ++i) {
        lv_obj_t *part = lv_obj_get_child(root, i);
        if (lv_obj_has_flag(part, LV_OBJ_FLAG_HIDDEN))
            continue; /* A used storage choice */
        assert(above < lv_obj_get_y(part));
        above = lv_obj_get_y2(part);
    }
    lv_obj_t *buttons = lv_obj_get_child(root, -1), *text = lv_obj_get_child(root, 1);
    /* Without the 8 px at the edges, the parts fill the page. */
    assert(!lv_obj_get_y(lv_obj_get_child(root, 0)) && lv_obj_get_y2(buttons) == UI_SCREEN_H - 16);
    assert(!lv_obj_get_scroll_bottom(text));
    lv_obj_t *left = lv_obj_get_child(buttons, 0);
    lv_obj_t *right = lv_obj_get_child(buttons, 1);
    assert(lv_obj_get_x2(left) < lv_obj_get_x(right));
    assert(lv_obj_get_width(lv_obj_get_child(left, 0)) <= lv_obj_get_width(left));
    assert(lv_obj_get_width(lv_obj_get_child(right, 0)) <= lv_obj_get_width(right));
    return root;
}

/* -2 and -1 are the lower buttons, -3 is the storage choice. */
static void click(int index, const char *text)
{
    lv_obj_t *root = setup_page();
    lv_obj_t *button = index == -3 ? lv_obj_get_child(root, 2) :
                                     lv_obj_get_child(lv_obj_get_child(root, -1), index);
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(button, 0)), text));
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
}

static void check_message(const char *text)
{
    lv_obj_t *root = setup_page();
    lv_obj_t *body = lv_obj_get_child(lv_obj_get_child(lv_obj_get_child(root, 1), 0), 0);
    assert(strstr(lv_label_get_text(body), text));
}

static void test_boot(void)
{
    assert(!setup_complete());
    screen_mgr_init();
    assert(deneb_setup_begin() && deneb_setup_active());
    assert(flush_count > 0 && screen_mgr_depth() == 1);
}

static void check_setup_reformat(bool swap)
{
    lv_obj_t *row = lv_obj_get_child(setup_page(), 2);
    lv_obj_t *format = lv_obj_get_child(row, 0);
    lv_obj_t *use = lv_obj_get_child(row, 1);
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(format, 0)), locale_get("admin.format")));
    assert(lv_obj_get_width(lv_obj_get_child(format, 0)) <= lv_obj_get_width(format));
    assert(lv_obj_get_x2(format) < lv_obj_get_x(use));
    if (swap)
        ++inserted;
    lv_obj_send_event(format, LV_EVENT_CLICKED, NULL);
    assert(deneb_setup_active() && !setup_complete() && screen_mgr_depth() == 1);
    assert(!strcmp(screen_mgr_current_name(), "admin.format") && !prompt_allowed("admin.format"));
    for (int i = 0; i < 2000 && dialog.awaiting_offer; ++i) {
        usleep(1000);
        refresh();
    }
    assert(!dialog.awaiting_offer && lv_obj_has_state(dialog.confirm, LV_STATE_DISABLED) == swap);
    if (swap)
        lv_obj_send_event(dialog.confirm, LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(dialog.cancel, LV_EVENT_CLICKED, NULL);
    check_message("keep its files");
    assert(card_offer.use == inserted && !confirmations && !setup_complete() && deneb_setup_active());
}

static void choose_light(bool success)
{
    screen_mgr_push(&screen_frame_lighting);
    lv_obj_t *page_root = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_t *slider = lv_obj_get_child(lv_obj_get_child(page_root, 0), 1);
    lv_obj_t *on_button = lv_obj_get_child(lv_obj_get_child(page_root, 1), 0);
    lv_obj_t *label = lv_obj_get_child(lv_obj_get_child(page_root, 2), 0);
    light_calls = 0;
    lv_slider_set_value(slider, 63, LV_ANIM_OFF);
    lv_obj_send_event(slider, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_send_event(on_button, LV_EVENT_CLICKED, NULL);
    assert(light_calls == (success ? 1u : 2u));
    assert(!strcmp(light_command[0], "M142 w161")); /* 63% of 255, rounded */
    if (!success)
        assert(!strcmp(light_command[1], "M142 w255")); /* on until it is saved off */
    assert(lv_slider_get_value(slider) == (success ? 63 : DENEB_FRAME_LIGHT_DEFAULT_BRIGHTNESS));
    assert(!strcmp(lv_label_get_text(label), success ? "Saved: on at 63%" : "Save failed"));
    screen_mgr_pop();
}

static void check_light_warning(lv_obj_t *page, const char *text)
{
    lv_obj_t *actions = lv_obj_get_child(page, 1);
    for (int i = 0; i < 2; ++i)
        assert(lv_color_eq(lv_obj_get_style_bg_color(lv_obj_get_child(actions, i), 0),
                           lv_color_hex(UI_COLOR_BTN)));
    lv_obj_t *label = lv_obj_get_child(lv_obj_get_child(page, 2), 0);
    assert(!strcmp(lv_label_get_text(label), text));
}

static void advance_light_startup(void)
{
    for (int i = 0; i < 7; ++i) {
        lv_tick_inc(1000);
        lv_timer_handler();
    }
}

static void check_restored_settings(const char *nozzle_size, const char *command,
                                    int brightness, const char *status)
{
    assert(!deneb_setup_active() && screen_mgr_depth() == 2);
    assert(!strcmp(screen_mgr_current_name(), "status"));
    assert(!light_calls);
    advance_light_startup();
    assert(light_calls == 1 && !strcmp(light_command[0], command));

    screen_mgr_push(&screen_nozzle_size);
    lv_obj_t *nozzle = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_t *label = lv_obj_get_child(lv_obj_get_child(nozzle, -1), 0);
    assert(!strcmp(lv_label_get_text(label), nozzle_size));
    screen_mgr_pop();
    screen_mgr_push(&screen_frame_lighting);
    lv_obj_t *light = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_t *slider = lv_obj_get_child(lv_obj_get_child(light, 0), 1);
    assert(lv_slider_get_value(slider) == brightness);
    label = lv_obj_get_child(lv_obj_get_child(light, 2), 0);
    assert(!strcmp(lv_label_get_text(label), status));
    screen_mgr_pop();
}

/* Inspect the first screen before any user action. The child has no copy of
 * the parent's locale, navigation stack or last confirmed light setting. */
static const char *restart_mode;
void backend_poll(void)
{
    bool defaults = !strcmp(restart_mode, "--defaults");
    assert(!strcmp(locale_current(), defaults ? "en" : "nl"));
    if (defaults || !strcmp(restart_mode, "--unfinished")) {
        assert(deneb_setup_active() && screen_mgr_depth() == 1);
        check_message(locale_get("setup.intro"));
    } else if (!strcmp(restart_mode, "--finished")) {
        check_restored_settings("0.4 mm", "M142 w255", 100, "Setting: on at 100%");
    } else if (!strcmp(restart_mode, "--restart")) {
        check_restored_settings("0.6 mm", "M142 w161", 63, "Setting: on at 63%");
    } else {
        assert(!strcmp(restart_mode, "--restart-off"));
        check_restored_settings("0.6 mm", "M142 w0", 47, "Setting: off at 47%");
    }
    restart_mode = NULL;
    signal_handler(SIGTERM);
}

static void test_lost_light_command(void)
{
    screen_mgr_push(&screen_frame_lighting);
    lv_obj_t *page = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_t *off = lv_obj_get_child(lv_obj_get_child(page, 1), 1);
    light_calls = 0;
    lost_light_call = 1;
    frame_lighting_schedule_saved_apply();
    lv_obj_send_event(off, LV_EVENT_CLICKED, NULL);
    advance_light_startup();
    assert(light_calls == 1 && !strcmp(light_command[0], "M142 w0"));
    check_light_warning(page, "Light unknown. Choose On or Off.");
    screen_mgr_pop();
    screen_mgr_push(&screen_frame_lighting);
    page = lv_obj_get_child(lv_screen_active(), -1);
    check_light_warning(page, "Light unknown. Choose On or Off.");
    lv_obj_t *slider = lv_obj_get_child(lv_obj_get_child(page, 0), 1);
    lv_slider_set_value(slider, 40, LV_ANIM_OFF);
    lv_obj_send_event(slider, LV_EVENT_RELEASED, NULL);
    deneb_frame_light_state_t saved;
    assert(light_calls == 1 && !deneb_frame_light_read_saved_state(&saved));
    assert(saved.enabled && saved.brightness == 63);
    lost_light_call = 0;
    lv_slider_set_value(slider, 63, LV_ANIM_OFF);
    lv_obj_t *on = lv_obj_get_child(lv_obj_get_child(page, 1), 0);
    lv_obj_send_event(on, LV_EVENT_CLICKED, NULL);
    assert(light_calls == 2 && !strcmp(light_command[1], "M142 w161"));
    assert(lv_color_eq(lv_obj_get_style_bg_color(on, 0), lv_color_hex(UI_COLOR_PRIMARY)));

    /* A missing reply to startup restoration must also end its timer. */
    light_calls = 0;
    lost_light_call = 1;
    frame_lighting_schedule_saved_apply();
    advance_light_startup();
    assert(light_calls == 1 && !strcmp(light_command[0], "M142 w161"));
    check_light_warning(page, "Light unknown. Choose On or Off.");
    lost_light_call = 0;
    lv_obj_send_event(on, LV_EVENT_CLICKED, NULL);
    assert(light_calls == 2 && !strcmp(light_command[1], "M142 w161"));
    assert(lv_color_eq(lv_obj_get_style_bg_color(on, 0), lv_color_hex(UI_COLOR_PRIMARY)));
    screen_mgr_pop();
}

static void test_light_recovery(void)
{
    screen_mgr_push(&screen_frame_lighting);
    lv_obj_t *page_root = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_t *slider_card = lv_obj_get_child(page_root, 0);
    lv_obj_t *slider = lv_obj_get_child(slider_card, 1);
    lv_obj_t *off = lv_obj_get_child(lv_obj_get_child(page_root, 1), 1);
    lv_obj_t *label = lv_obj_get_child(lv_obj_get_child(page_root, 2), 0);
    assert(lv_slider_get_value(slider) == 63);
    FILE *fail = fopen("fail-commit", "wx");
    assert(fail && !fclose(fail));
    light_calls = 0;
    lv_slider_set_value(slider, 40, LV_ANIM_OFF);
    lv_obj_send_event(slider, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_send_event(slider, LV_EVENT_RELEASED, NULL);
    assert(light_calls == 2 && !strcmp(light_command[0], "M142 w102"));
    assert(!strcmp(light_command[1], "M142 w161") && lv_slider_get_value(slider) == 63);
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(slider_card, 0)), "Brightness: 63%"));
    assert(!strcmp(lv_label_get_text(label), "Save failed"));
    light_calls = 0;
    reject_light_call = 2;
    lv_obj_send_event(off, LV_EVENT_CLICKED, NULL);
    assert(light_calls == 2 && !strcmp(light_command[0], "M142 w0"));
    assert(!strcmp(light_command[1], "M142 w161"));
    check_light_warning(page_root, "Light unknown. Choose On or Off.");
    reject_light_call = 0;
    assert(!unlink("fail-commit"));
    light_calls = 0;
    lv_obj_send_event(lv_obj_get_child(lv_obj_get_child(page_root, 1), 0), LV_EVENT_CLICKED, NULL);
    assert(light_calls == 1 && !strcmp(light_command[0], "M142 w161"));
    assert(!strcmp(lv_label_get_text(label), "Saved: on at 63%"));
    screen_mgr_pop();

    /* A real commit whose exit status was lost must not be rolled back. */
    screen_mgr_push(&screen_frame_lighting);
    page_root = lv_obj_get_child(lv_screen_active(), -1);
    slider = lv_obj_get_child(lv_obj_get_child(page_root, 0), 1);
    off = lv_obj_get_child(lv_obj_get_child(page_root, 1), 1);
    lv_slider_set_value(slider, 47, LV_ANIM_OFF);
    light_calls = 0;
    lose_status = 4; /* section, enabled, brightness, commit */
    lv_obj_send_event(off, LV_EVENT_CLICKED, NULL);
    assert(!lose_status && light_calls == 1 && !strcmp(light_command[0], "M142 w0"));
    check_light_warning(page_root, "Save unconfirmed. Choose On or Off.");
    assert(lv_slider_get_value(slider) == 63);
    deneb_frame_light_state_t saved;
    assert(!deneb_frame_light_read_saved_state(&saved) && !saved.enabled && saved.brightness == 47);
    screen_mgr_pop();
}

static void interrupt_retry(mode_t type)
{
    pid_t child = fork();
    assert(child >= 0);
    if (!child) {
        interrupt_sync = type;
        click(-1, "Try again");
        _exit(1); /* Did not reach the requested sync. */
    }
    int status;
    assert(waitpid(child, &status, 0) == child && WIFEXITED(status) && !WEXITSTATUS(status));
    fresh_process("--unfinished");
    struct stat st;
    assert(!lstat(DENEB_SETUP_DIR "/" SETUP_MARKER, &st));
    assert(S_ISREG(st.st_mode) && !(st.st_mode & 07777) && !setup_complete());
}

static void review_nozzle(lv_obj_t *button, bool confirm)
{
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
    assert(!strcmp(screen_mgr_current_name(), "confirm.title"));
    lv_obj_t *page = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_t *details = lv_obj_get_child(lv_obj_get_child(page, 1), 0);
    assert(!strcmp(lv_label_get_text(details), "0.6 mm"));
    assert(access("deneb.system.nozzle_size", F_OK) < 0 && errno == ENOENT);
    lv_obj_send_event(lv_obj_get_child(page, confirm ? -1 : -2), LV_EVENT_CLICKED, NULL);
    assert(!strcmp(screen_mgr_current_name(), "settings.nozzle_size"));
}

static void test_setup(void)
{
    check_message("microSD");
    click(-2, "Language");
    assert(deneb_setup_active() && !strcmp(screen_mgr_current_name(), "settings.language"));
    lv_obj_t *languages = lv_obj_get_child(lv_screen_active(), -1);
    int locked = open(DENEB_SETUP_LOCK, O_CREAT | O_RDWR, 0600);
    assert(locked >= 0 && !flock(locked, LOCK_EX | LOCK_NB));
    lv_obj_send_event(lv_obj_get_child(languages, 1), LV_EVENT_CLICKED, NULL);
    assert(!strcmp(locale_current(), "en") && !close(locked));
    const char *failures[] = {"fail-set", "fail-commit", "stall-set", "stall-commit"};
    for (size_t i = 0; i < sizeof(failures) / sizeof(*failures); ++i) {
        FILE *fail = fopen(failures[i], "wx");
        assert(fail && !fclose(fail));
        alarm(6);
        lv_obj_send_event(lv_obj_get_child(languages, 1), LV_EVENT_CLICKED, NULL);
        alarm(0);
        assert(!strcmp(locale_current(), "en"));
        const char *message = !strcmp(failures[i], "stall-commit") ? "Save unconfirmed" : "Save failed";
        assert(!strcmp(lv_label_get_text(lv_obj_get_child(languages, -1)), message));
        assert(waitpid(-1, NULL, WNOHANG) < 0 && errno == ECHILD);
        assert(access("deneb.system.language", F_OK) < 0 && errno == ENOENT);
        assert(!unlink(failures[i]));
    }
    /* Commit can reach storage before the command stops responding. */
    FILE *late = fopen("stall-after-commit", "wx");
    assert(late && !fclose(late));
    alarm(6);
    lv_obj_send_event(lv_obj_get_child(languages, 1), LV_EVENT_CLICKED, NULL);
    alarm(0);
    assert(!strcmp(locale_current(), "en") && !access("deneb.system.language", F_OK));
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(languages, -1)), "Save unconfirmed"));
    assert(!unlink("stall-after-commit"));
    lv_obj_send_event(lv_obj_get_child(languages, 1), LV_EVENT_CLICKED, NULL);
    assert(!strcmp(locale_current(), "nl"));
    screen_mgr_pop();
    click(-1, "Next");
    check_message("4 GB minimum");
    click(-2, "Back");
    media = DENEB_SD_READ_ONLY;
    click(-1, "Next");
    check_message("another microSD card");
    click(-2, "Back");
    media = DENEB_SD_CHANGED;
    click(-1, "Next");
    check_message("Card changed");
    click(-2, "Back");
    media = DENEB_SD_EMPTY;
    click(-1, "Next");
    check_message("cannot prepare");
    click(-2, "Back");
    media = DENEB_SD_CHANGED;
    inserted = 100;
    click(-1, "Next");
    check_message("keep its files");
    click(-2, "Back");
    assert(!confirmations);
    supported = true;
    click(-1, "Next");
    check_setup_reformat(true);
    check_setup_reformat(false);
    click(-2, "Back");
    supported = false;
    click(-1, "Next");
    inserted++;
    click(-3, "Use as is");
    check_message("Card not accepted");
    assert(confirmations == 1 && !setup_complete());
    click(-2, "Back");
    click(-1, "Next");
    click(-3, "Use as is");
    assert(confirmations == 2 && !setup_complete());
    check_message("ready");
    click(-1, "Next");
    check_message("local network");
    check_message("Open Web access lets them enable SSH");
    check_message("Change the default root password (deneb)");
    assert(!setup_complete());

    int lock = open(DENEB_SETUP_LOCK, O_CREAT | O_RDWR, 0600);
    assert(lock >= 0 && !flock(lock, LOCK_EX | LOCK_NB));
    click(-1, "Finish");
    assert(!setup_complete() && deneb_setup_active());
    check_message("Try again");
    assert(!close(lock));
    fail_sync = S_IFREG;
    click(-1, "Try again");
    assert(!fail_sync && !setup_complete() && deneb_setup_active());
    interrupt_retry(S_IFREG);
    interrupt_retry(S_IFDIR); /* Interrupted again while repairing the first attempt. */
    fail_sync = S_IFDIR;
    click(-1, "Try again");
    assert(!fail_sync && !setup_complete() && deneb_setup_active());
    check_message("Try again");
    fresh_process("--unfinished"); /* Keep the language, repeat setup. */
    fail_sync = S_IFREG;
    skip_first_sync = true; /* Fail the sync of the final permissions. */
    click(-1, "Try again");
    assert(!fail_sync && !setup_complete() && deneb_setup_active());
    fresh_process("--unfinished");
    click(-1, "Try again");
    assert(setup_complete() && !deneb_setup_active());
    assert(screen_mgr_depth() == 2 && !strcmp(screen_mgr_current_name(), "status"));
    fresh_process("--finished"); /* No nozzle or frame-light preference yet. */
    assert(save_setup()); /* idempotent */

    /* Fail after staging both frame-light options, then commit a different
     * preference. Neither operation may publish the failed transaction. */
    FILE *partial = fopen("fail-light", "wx");
    assert(partial && !fclose(partial));
    choose_light(false);
    assert(!unlink("fail-light"));
    FILE *fail = fopen("fail-commit", "wx");
    assert(fail && !fclose(fail));
    choose_light(false);
    screen_mgr_push(&screen_nozzle_size);
    lv_obj_t *nozzle = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_t *button = lv_obj_get_child(lv_obj_get_child(nozzle, 1), 2);
    lv_obj_t *label = lv_obj_get_child(lv_obj_get_child(nozzle, -1), 0);
    review_nozzle(button, false);
    assert(!strcmp(lv_label_get_text(label), "0.4 mm"));
    review_nozzle(button, true);
    assert(!strcmp(lv_label_get_text(label), "Save failed"));
    assert(access("deneb.system.nozzle_size", F_OK) < 0 && errno == ENOENT);
    assert(!unlink("fail-commit"));
    int writer = open(".uci/deneb", O_RDWR | O_CLOEXEC);
    assert(writer >= 0 && !flock(writer, LOCK_EX | LOCK_NB));
    review_nozzle(button, true);
    assert(!strcmp(lv_label_get_text(label), "Save failed"));
    assert(access("deneb.system.nozzle_size", F_OK) < 0 && errno == ENOENT);
    assert(!close(writer));
    FILE *shared = fopen(".uci/deneb", "w");
    assert(shared && fputs("another writer", shared) >= 0 && !fclose(shared));
    review_nozzle(button, true);
    assert(!strcmp(lv_label_get_text(label), "Save failed"));
    assert(!unlink(".uci/deneb") && !rmdir(".uci"));
    review_nozzle(button, true);
    assert(!strcmp(lv_label_get_text(label), "0.6 mm"));
    /* Another writer changed the setting during review. Do not overwrite it. */
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
    FILE *changed = fopen("deneb.system.nozzle_size", "w");
    assert(changed && fputs("0.8\n", changed) >= 0 && !fclose(changed));
    lv_obj_send_event(lv_obj_get_child(lv_obj_get_child(lv_screen_active(), -1), -1),
                      LV_EVENT_CLICKED, NULL);
    char live[8];
    deneb_print_profile_read_loaded_nozzle_size(live, sizeof(live));
    assert(!strcmp(live, "0.8") && !strcmp(lv_label_get_text(label), "Save failed"));
    assert(!unlink("deneb.system.nozzle_size"));
    screen_mgr_pop();
    screen_mgr_push(&screen_nozzle_size);
    nozzle = lv_obj_get_child(lv_screen_active(), -1);
    review_nozzle(lv_obj_get_child(lv_obj_get_child(nozzle, 1), 2), true);
    screen_mgr_pop();
    assert(access("deneb.frame_light", F_OK) < 0 && errno == ENOENT);
    assert(access(DENEB_FRAME_LIGHT_ENABLED_UCI_KEY, F_OK) < 0 && errno == ENOENT);
    assert(access(DENEB_FRAME_LIGHT_BRIGHTNESS_UCI_KEY, F_OK) < 0 && errno == ENOENT);
    choose_light(true);
    fresh_process("--restart");
    test_lost_light_command();
    test_light_recovery();
    fresh_process("--restart-off"); /* The commit succeeded but its reply was lost. */
    assert(!unlink(".uci/deneb") && !rmdir(".uci"));
    assert(!unlink("deneb.frame_light") && !unlink(DENEB_FRAME_LIGHT_ENABLED_UCI_KEY));
    assert(!unlink(DENEB_FRAME_LIGHT_BRIGHTNESS_UCI_KEY));
    assert(!unlink("deneb.system.nozzle_size") && !unlink("deneb.system.language"));
    test_image_maintenance();
    assert(!setup_complete());
    fresh_process("--defaults");
    assert(deneb_setup_begin() && deneb_setup_active());
    check_message("microSD");
    click(-1, "Next");
    click(-1, "Next");
    click(-1, "Finish");
    assert(setup_complete() && !deneb_setup_active() && deneb_setup_ready());
    assert(!unlink(DENEB_SETUP_DIR "/" SETUP_MARKER));
}

static void test_continue_once(void)
{
    assert(deneb_setup_begin());
    click(-1, "Next");
    click(-1, "Next");
    assert(!chmod(DENEB_SETUP_DIR, 0777));
    click(-1, "Finish");
    click(-2, "Continue once");
    assert(!chmod(DENEB_SETUP_DIR, 0700));
    assert(!deneb_setup_active() && !setup_complete() && !deneb_setup_ready());
    assert(!strcmp(screen_mgr_current_name(), "status"));
    fresh_process("--defaults");
}

static void test_invalid_marker(void)
{
    const char *path = DENEB_SETUP_DIR "/" SETUP_MARKER;
    assert(!symlink("../maintenance.lock", path));
    assert(!setup_complete() && !save_setup());
    assert(!unlink(path));
    int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0600);
    assert(fd >= 0 && write(fd, "?", 1) == 1 && !close(fd));
    struct stat st;
    assert(!stat(path, &st) && st.st_size == 1);
    struct stat foreign = st;
    foreign.st_uid ^= 1;
    assert(classify_marker(&foreign) == MARKER_UNSAFE);
    assert(!link(path, "second-name"));
    assert(!setup_complete() && !save_setup());
    assert(!stat(path, &st) && st.st_size == 1 && st.st_nlink == 2);
    assert(!unlink("second-name"));
    assert(!chmod(path, 0666));
    assert(!setup_complete() && !save_setup());
    assert(!stat(path, &st) && st.st_size == 1);
    assert(!chmod(path, 0600));

    /* A malformed marker triggers setup. Finish must repair it so the next
     * startup can skip the wizard. Reading alone must leave it untouched. */
    assert(deneb_setup_begin());
    assert(!stat(path, &st) && st.st_size == 1);
    click(-1, "Next");
    click(-1, "Next");
    click(-1, "Finish");
    assert(setup_complete() && !deneb_setup_active() && !deneb_setup_begin());
    assert(!stat(path, &st) && !st.st_size && (st.st_mode & 07777) == 0600);
    assert(!chmod(path, 0644));
    assert(!setup_complete() && save_setup() && setup_complete());
    assert(!unlink(path));
    assert(!mkfifo(path, 0600));
    assert(!setup_complete() && !save_setup());
    assert(!unlink(path));
    assert(!chmod(DENEB_SETUP_DIR, 0777));
    assert(!save_setup());
    assert(!chmod(DENEB_SETUP_DIR, 0700));
}

int main(int argc, char **argv)
{
    if (argc == 2 && (!strcmp(argv[1], "--busy") || !strcmp(argv[1], "--available"))) {
        int rc = deneb_settings_save("deneb.system.nozzle_size", "deneb.system.nozzle_size=0.6");
        assert(rc == (!strcmp(argv[1], "--busy") ? -1 : 0));
        return 0;
    }
    if (argc == 2 && !strncmp(argv[1], "--select", 8)) {
        static char *const petg[] = {
            DENEB_PROFILE_MATERIAL_KEY "=" PETG_GUID,
            DENEB_PROFILE_NOZZLE_MATERIAL_KEY "=" DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID, NULL
        };
        assert(deneb_settings_save_group(petg) == (argv[1][8] ? 0 : -1));
        return 0;
    }
    if (argc > 1) {
        assert(argc == 2);
        restart_mode = argv[1];
        char *args[] = {"deneb-ui", NULL}; /* procd respawns without --lang. */
        alarm(3);
        assert(!deneb_main(1, args) && !restart_mode);
        return 0;
    }
    char tmp[] = "./setup-XXXXXX";
    assert(mkdtemp(tmp) && !chdir(tmp) && !mkdir(DENEB_SETUP_DIR, 0700));
    create_uci();
    /* Collect the commit elsewhere after a successful set and commit. */
    lose_status = 2;
    assert(deneb_settings_save("deneb.system.language", "deneb.system.language=nl") ==
           DENEB_SAVE_UNCONFIRMED);
    assert(!lose_status && !unlink("deneb.system.language"));
    test_delayed_commit();
    test_confirmation_race();
    lv_init();
    deneb_fonts_init();
    assert(!locale_init("en"));
    assert(!fb_driver_init());
    test_boot();
    test_setup();
    test_invalid_marker();
    test_continue_once();
    assert(!unlink("uci"));
    locale_deinit();
    lv_deinit();
    assert(!unlink("deneb-settings.lock") && !unlink(DENEB_SETUP_LOCK) && !rmdir(DENEB_SETUP_DIR));
    assert(!chdir("..") && !rmdir(tmp));
    return 0;
}
