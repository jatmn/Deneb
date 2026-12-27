/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "app_fonts.h"
#include "backend_comm.h"
#include "command_format.h"
#include "gcode_command.h"
#include "locale.h"
#include "manual_operation.h"
#include "pending_job_dispatch.h"
#include "print_controls.h"
#include "print_profile.h"
#include "print_state_rules.h"
#include "remote_activity.h"
#include "screen_mgr.h"
#include "sd_card.h"
#include "settings_store.h"
#include "usb_import.h"
#include "usb_media.h"

#include <assert.h>
#include <inttypes.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern const screen_ops_t screen_print;
extern const screen_ops_t screen_print_conflict;
bool print_conflict_close_if_answered(void);
int print_conflict_has_pending(void);
extern const screen_ops_t screen_material;
extern const screen_ops_t screen_material_workflow;
extern const screen_ops_t screen_language;
extern const screen_ops_t screen_temp;
extern const screen_ops_t screen_diagnostics;
/* A started print opens it. No print starts here. */
const screen_ops_t screen_status;

static printer_state_t observed;
static unsigned state_reads, saved_languages, cancel_requests;
static unsigned root_refreshes;
static deneb_sd_state_t card = DENEB_SD_READY;
static uint64_t card_token;
static unsigned card_accepts;
static unsigned warnings;
static bool compatible = true;

bool deneb_sd_format_supported(void) { return true; }
uint64_t deneb_sd_replacement_choices(uint64_t *reformat)
{
    *reformat = card_token;
    return compatible ? card_token : 0;
}

void sd_format_replacement(uint64_t replacement, const screen_ops_t *origin)
{
    assert(replacement == card_token && origin == &screen_print);
    ++warnings;
    screen_mgr_replace(origin); /* Cancel returns to a newly checked browser. */
}

deneb_sd_state_t deneb_sd_inspect(deneb_sd_info_t *info, bool check_empty)
{
    assert(!info && !check_empty);
    return card;
}
deneb_sd_state_t deneb_sd_prepare(void) { return card; }
uint64_t deneb_sd_offer_replacement(void) { return card_token; }
deneb_sd_state_t deneb_sd_accept_replacement(uint64_t token)
{
    ++card_accepts;
    if (token != card_token)
        return DENEB_SD_UNKNOWN;
    card = DENEB_SD_READY;
    return card;
}

const printer_state_t *backend_get_state(void) { state_reads++; return &observed; }
int backend_has_active_print_context(void) { return observed.is_printing || observed.is_paused; }
int backend_has_abort_print_context(void) { return 0; }
int backend_is_ready(void) { return 1; }
int backend_manual_action_allowed(void) { return !observed.is_printing; }
int backend_print_start_allowed(void) { return 0; }
void backend_poll(void) {}
int backend_has_stoppable_print_context(void) { return observed.is_printing; }
int backend_is_stop_print_inflight(void) { return 0; }
int backend_pause_print(void) { return -1; }
static int resume_result = -1;
int backend_resume_print(void) { return resume_result; }
int backend_stop_print(void) { return -1; }
int backend_send_reviewed_job(const char *path, const char *review)
{
    (void)path;
    (void)review;
    return -1;
}

static char heater_lines[64];
static int heater_result;
static uint64_t cooldown_id;
int backend_send_gcode(const char *gcode)
{
    snprintf(heater_lines, sizeof(heater_lines), "%s", gcode);
    return heater_result;
}

int backend_send_gcodes(const char *const *gcodes, size_t count)
{
    assert(count == 3);
    snprintf(heater_lines, sizeof(heater_lines), "%s|%s|%s", gcodes[0], gcodes[1], gcodes[2]);
    return heater_result;
}

int backend_send_tracked_gcodes(const char *const *gcodes, size_t count, uint64_t *operation)
{
    *operation = heater_result ? 0 : ++cooldown_id;
    return backend_send_gcodes(gcodes, count);
}

/* A worker can outlive the page that started it. This counts those that still
 * run, except the ones with an argument, which no test has to wait for. */
static atomic_uint workers;
int __real_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                          void *(*start)(void *), void *arg);

static void *run_worker(void *start)
{
    void *result = ((void *(*)(void *))start)(NULL);
    atomic_fetch_sub(&workers, 1);
    return result;
}

int __wrap_pthread_create(pthread_t *thread, const pthread_attr_t *attr,
                          void *(*start)(void *), void *arg)
{
    if (arg)
        return __real_pthread_create(thread, attr, start, arg);
    atomic_fetch_add(&workers, 1);
    int rc = __real_pthread_create(thread, attr, run_worker, (void *)start);
    if (rc)
        atomic_fetch_sub(&workers, 1);
    return rc;
}

static pthread_t display_thread;
static atomic_bool hold_selection;
static atomic_uint selections;

/* However long the machine takes. A held lookup ends only with its hold. */
static void finish_lookups(void)
{
    while (atomic_load(&workers) && !atomic_load(&hold_selection))
        usleep(500);
}

/* What the settings hold. Every page reads it again, also after a restart. */
static char selected_guid[40], nozzle_guid[40];
static atomic_bool settings_unreadable;

static void check_reader(void)
{
    /* Set Material saves on the display thread anyway. The page with the
     * temperature and the question about a waiting job may never wait there. */
    assert(!pthread_equal(display_thread, pthread_self()) ||
           !strcmp(screen_mgr_current_name(), "material.set"));
}

void __wrap_deneb_print_profile_read_loaded_material_guid(char *out, size_t size)
{
    check_reader();
    snprintf(out, size, "%s", selected_guid);
}

int __wrap_deneb_print_profile_read_materials(deneb_print_profile_materials_t *out)
{
    check_reader();
    snprintf(out->selected, sizeof(out->selected), "%s", selected_guid);
    snprintf(out->older, sizeof(out->older), "%s", nozzle_guid);
    snprintf(out->confirmed, sizeof(out->confirmed), "%s", *nozzle_guid ? "" : selected_guid);
    atomic_fetch_add(&selections, 1);
    while (atomic_load(&hold_selection))
        usleep(1000);
    return atomic_load(&settings_unreadable) ? deneb_print_profile_parse_materials(NULL, out) : 0;
}

static int nozzle_save_result;
static unsigned nozzle_saves;
int deneb_settings_confirm_load(void)
{
    if (!*nozzle_guid)
        return 0;
    ++nozzle_saves;
    if (!nozzle_save_result)
        *nozzle_guid = '\0';
    return nozzle_save_result;
}

int deneb_settings_unconfirm_material(void)
{
    assert(!strcmp(observed.current_req, DENEB_PRINT_REQ_MANUAL_HEATING));
    if (!nozzle_save_result && !*nozzle_guid)
        snprintf(nozzle_guid, sizeof(nozzle_guid), "%s", selected_guid);
    return nozzle_save_result;
}

int deneb_settings_save_planned(deneb_settings_plan_t plan, void *context, char *const assignments[])
{
    deneb_print_profile_materials_t now;
    assert(!deneb_print_profile_read_materials(&now) && plan(&now, context) == 1);
    for (; *assignments; ++assignments) {
        const char *guid = strchr(*assignments, '=') + 1;
        bool nozzle = !strncmp(*assignments, DENEB_PROFILE_NOZZLE_MATERIAL_KEY "=",
                               sizeof(DENEB_PROFILE_NOZZLE_MATERIAL_KEY));
        assert(nozzle || !strncmp(*assignments, DENEB_PROFILE_MATERIAL_KEY "=",
                                  sizeof(DENEB_PROFILE_MATERIAL_KEY)));
        snprintf(nozzle ? nozzle_guid : selected_guid, sizeof(selected_guid), "%s", guid);
    }
    return 0;
}

static char confirmed_guid[40];
void deneb_settings_confirm_material(const char *guid)
{
    snprintf(confirmed_guid, sizeof(confirmed_guid), "%s", guid);
}

/* Nothing here taps Import. */
usb_import_result_t usb_import_materials(usb_material_import_t *result) { (void)result; abort(); }
int deneb_sd_acquire(deneb_sd_lease_t *lease) { (void)lease; abort(); }

/* What the next steps have to send, in that order */
static struct { const char *action; int target, previous; } expected_moves[4];
static unsigned expected_count;
static void expect_move(const char *action, int target, int previous)
{
    assert(expected_count < 4);
    expected_moves[expected_count].action = action;
    expected_moves[expected_count].target = target;
    expected_moves[expected_count++].previous = previous;
}

/* An imported material: its name and temperature are on the card, which holds
 * no other. */
static const char imported_guid[] = "22222222-0000-0000-0000-000000000001";
static const char imported_name[] = "Imported brand with a long name, a type and at the end its color";
int __real_deneb_print_profile_material_full_name(const char *guid, char *out, size_t size);
int __wrap_deneb_print_profile_material_full_name(const char *guid, char *out, size_t size)
{
    if (strcmp(guid, imported_guid))
        return __real_deneb_print_profile_material_full_name(guid, out, size);
    assert((size_t)snprintf(out, size, "%s", imported_name) < size);
    return 0;
}

static int imported_temp;
static atomic_int card_busy; /* reads that will still find the card in use */
static atomic_int card_reads;
int __wrap_deneb_print_profile_material_print_temp(const char *guid)
{
    assert(!pthread_equal(display_thread, pthread_self()));
    const deneb_print_profile_material_choice_t *choice = deneb_print_profile_builtin_from_guid(guid);
    if (choice || strcmp(guid, imported_guid))
        return choice ? choice->print_temp_c : 0;
    int result = atomic_load(&card_busy) && atomic_fetch_sub(&card_busy, 1) ? -1 : imported_temp;
    atomic_fetch_add(&card_reads, 1);
    return result;
}

static unsigned material_requests;
uint64_t backend_new_manual_request(void)
{
    return (UINT64_C(1) << 63) + ++material_requests;
}
int backend_send_command(const char *verb, const char *payload)
{
    static const struct { const char *action; int target, previous; } moves[] = {
        {"set", 245, 0}, {"unload", 245, 245}, {"load", 245, 245},
        {"set", 230, 0}, {"feed", 230, 230}, {"retract", 230, 230}, {"set", 0, 230},
        {"set", 210, 0}, {"load", 210, 210}, {"set", 0, 210},
        {"set", 250, 0}, {"load", 250, 250}, {"finish", 250, 250},
        {"set", 250, 0}, {"load", 250, 250}, {"set", 250, 0}, {"load", 250, 250},
        {"set", 210, 0}, {"load", 210, 210}, {"finish", 210, 210}
    };
    unsigned i = material_requests - 1;
    uint64_t request = (UINT64_C(1) << 63) + material_requests;
    assert(!strcmp(verb, "MACRO"));
    const char *action = i < sizeof(moves) / sizeof(moves[0]) ? moves[i].action : NULL;
    int target = action ? moves[i].target : 0, previous = action ? moves[i].previous : 0;
    if (!action || expected_count) {
        assert(expected_count);
        assert(!action || (!strcmp(action, expected_moves[0].action) &&
                           target == expected_moves[0].target && previous == expected_moves[0].previous));
        action = expected_moves[0].action;
        target = expected_moves[0].target;
        previous = expected_moves[0].previous;
        memmove(expected_moves, expected_moves + 1, --expected_count * sizeof(expected_moves[0]));
    }
    char expected[144];
    snprintf(expected, sizeof(expected),
             "{\"macro\":\"deneb_material\",\"action\":\"%s\",\"target\":%d,"
             "\"previous\":%d,\"request\":\"%" PRIu64 "\"}",
             action, target, previous, request);
    assert(!strcmp(payload, expected));
    if (target && strcmp(action, "finish")) {
        observed.manual_id = request;
        observed.manual_state = DENEB_MANUAL_RUNNING;
    }
    return i == 2 ? DENEB_COMMAND_UNCONFIRMED : 0;
}

int backend_cancel_manual(uint64_t operation)
{
    assert(operation == observed.manual_id);
    cancel_requests++;
    observed.manual_state = DENEB_MANUAL_CANCELLING;
    return 0;
}

int __wrap_system(const char *command)
{
    assert(strstr(command, "deneb.system.language='nl'"));
    saved_languages++;
    return 0;
}

static lv_obj_t *root_create(void) { return lv_obj_create(lv_screen_active()); }
static void root_refresh(void) { root_refreshes++; }
static const screen_ops_t root_screen = {
    .name = "root",
    .create = root_create,
    .refresh = root_refresh,
    .refresh_period_ms = 250,
};

/* A page with a reading that only its own refresh updates. */
static lv_obj_t *reading;
static lv_obj_t *reading_create(void)
{
    lv_obj_t *page = lv_obj_create(lv_screen_active());
    reading = lv_label_create(page);
    return page;
}
static void reading_refresh(void)
{
    lv_label_set_text_fmt(reading, "%d seconds", backend_get_state()->time_left);
}
static const screen_ops_t reading_screen = {
    .name = "menu.temp",
    .create = reading_create,
    .refresh = reading_refresh,
    .refresh_period_ms = 500,
    .show_back = true,
};

static void flush_frame(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    (void)pixels;
    lv_display_flush_ready(display);
}

static lv_obj_t *find_label(lv_obj_t *object, const char *text)
{
    if (lv_obj_is_hidden(object))
        return NULL;
    if (lv_obj_check_type(object, &lv_label_class) &&
        strcmp(lv_label_get_text(object), text) == 0)
        return object;
    for (uint32_t index = 0; index < lv_obj_get_child_count(object); index++) {
        lv_obj_t *label = find_label(lv_obj_get_child(object, index), text);
        if (label)
            return label;
    }
    return NULL;
}

static lv_obj_t *visible_button(const char *text)
{
    lv_obj_t *label = find_label(lv_screen_active(), text);
    assert(label);
    lv_obj_t *button = lv_obj_get_parent(label);
    assert(lv_obj_check_type(button, &lv_button_class));
    return button;
}

static void click(const char *text)
{
    lv_obj_t *button = visible_button(text);
    assert(!lv_obj_has_state(button, LV_STATE_DISABLED));
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
}

static lv_obj_t *material_slider(void)
{
    lv_obj_t *panel = lv_obj_get_parent(visible_button(locale_get("temp.set")));
    lv_obj_t *slider = lv_obj_get_child_by_type(panel, 0, &lv_slider_class);
    assert(slider && lv_obj_is_visible(slider));
    return slider;
}

static int proposal(void)
{
    lv_obj_t *set = visible_button(locale_get("temp.set"));
    for (int i = 0; i < 300 && lv_obj_has_state(set, LV_STATE_DISABLED); ++i) {
        finish_lookups();
        lv_tick_inc(i < 5 ? 100 : 3);
        lv_timer_handler();
    }
    assert(!lv_obj_has_state(set, LV_STATE_DISABLED));
    int degrees = lv_slider_get_value(material_slider());
    char value[16];
    snprintf(value, sizeof(value), "%d\u00b0C", degrees);
    lv_obj_t *target = find_label(lv_obj_get_parent(set), value);
    lv_obj_update_layout(set);
    assert(target && lv_obj_is_visible(target));
    return degrees;
}

static void expect_proposal(int degrees)
{
    assert(proposal() == degrees);
}

/* The service has brought the head to the front and set the target. */
static void head_in_front(int target)
{
    assert(find_label(lv_screen_active(), locale_get("material.parking")));
    assert(!lv_obj_has_state(visible_button(locale_get("material.stop")), LV_STATE_DISABLED));
    observed.nozzle_temp_set = (float)target;
    observed.manual_state = DENEB_MANUAL_COMPLETE;
    strcpy(observed.current_req, DENEB_PRINT_REQ_MANUAL_HEATING);
}

/* The steps to do by hand come before the feeder moves, and a double tap
 * on the button must land on Back instead of starting it. */
static void show_steps(bool load)
{
    static const char *const keys[2][3] = {
        {"material.unload_feeder", "material.unload_lever", "material.unload_pull"},
        {"material.load_lever", "material.load_push", "material.load_close"}
    };
    const char *name = locale_get(load ? "material.load_short" : "material.unload_short");
    char steps[400];
    snprintf(steps, sizeof(steps), "%s\n%s\n%s", locale_get(keys[load][0]),
             locale_get(keys[load][1]), locale_get(keys[load][2]));
    unsigned sent = material_requests;
    lv_obj_t *button = visible_button(name);
    lv_obj_update_layout(button);
    int32_t x = lv_obj_get_x(button);
    for (int round = 0; round < 2; ++round) {
        assert(!find_label(lv_screen_active(), steps));
        click(name);
        /* A person can change the filament now, and then leave. */
        assert(*nozzle_guid);
        lv_obj_t *text = find_label(lv_screen_active(), steps);
        assert(text && !find_label(lv_screen_active(), locale_get("temp.set")));
        lv_obj_t *back = visible_button(locale_get("setup.back"));
        lv_obj_update_layout(back);
        assert(lv_obj_get_x(back) == x && lv_obj_get_x(visible_button(name)) != x);
        assert(lv_obj_get_height(text) <= lv_obj_get_content_height(lv_obj_get_parent(text)));
        assert(!lv_obj_has_state(visible_button(locale_get("material.stop")), LV_STATE_DISABLED));
        assert(material_requests == sent);
        if (!round) {
            click(locale_get("setup.back"));
            lv_obj_update_layout(button);
            assert(lv_obj_get_x(button) == x && lv_obj_is_visible(material_slider()));
        }
    }
}

static unsigned tick_count(unsigned steps)
{
    unsigned initial = state_reads;
    for (unsigned i = 0; i < steps; i++) {
        lv_tick_inc(500);
        lv_timer_handler();
    }
    return state_reads - initial;
}

/* The list reaches the bottom margin with any number of requests, and its
 * rows keep a readable height. */
static void check_lan_heights(void)
{
    for (unsigned n = 0; n <= 5; ++n) {
        if (n)
            deneb_remote_attempt("/api/v1/print_job", "POST", true);
        tick_count(3);
        lv_obj_t *item = find_label(lv_screen_active(), n ? "Job POST" : locale_get("lan.empty"));
        assert(item);
        lv_obj_t *list = lv_obj_get_parent(n ? lv_obj_get_parent(item) : item);
        lv_obj_update_layout(list);
        lv_area_t area;
        lv_obj_get_coords(list, &area);
        assert(area.y2 == 231 && lv_obj_get_scroll_bottom(list) <= 0);
        int row = n ? lv_obj_get_height(lv_obj_get_parent(item)) : 25;
        assert(row >= 25 && row <= 34);
    }
    assert(!unlink(DENEB_ACTIVITY_PATH));
}

/* The installed image mounts USB for the export itself. The host stub
 * reports no drive, so a click must start one export and then name it. */
static void check_diagnostics_usb_export(void)
{
    screen_mgr_push(&screen_diagnostics);
    unlink(DENEB_ACTIVITY_PATH);
    click(locale_get("lan.title"));
    assert(find_label(lv_screen_active(), locale_get("lan.empty")));
    deneb_remote_attempt("/cluster-api/v1/print_jobs/", "DELETE", false);
    deneb_remote_attempt("/api/v1/print_job", "POST", true);
    tick_count(3);
    assert(find_label(lv_screen_active(), "Cura API DELETE"));
    assert(find_label(lv_screen_active(), "Job POST"));
    assert(find_label(lv_screen_active(), locale_get("lan.denied")));
    assert(find_label(lv_screen_active(), locale_get("lan.routed")));
    assert(!unlink(DENEB_ACTIVITY_PATH));
    tick_count(3);
    assert(!find_label(lv_screen_active(), "Job POST"));
    check_lan_heights();
    screen_mgr_pop();
    assert(find_label(lv_screen_active(), locale_get("diagnostics.message")));
    assert(!find_label(lv_screen_active(), locale_get("diagnostics.web_only")));
    lv_obj_t *button = visible_button(locale_get("diagnostics.export_logs"));
    assert(!lv_obj_has_state(button, LV_STATE_DISABLED));
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
    for (int i = 0; i < 200 && !find_label(lv_screen_active(), locale_get("diagnostics.usb_required")); i++) {
        usleep(5000);
        tick_count(2);
    }
    assert(find_label(lv_screen_active(), locale_get("diagnostics.usb_required")));
    assert(!lv_obj_has_state(button, LV_STATE_DISABLED));
    screen_mgr_pop();
}

/* A model of the named print mount at /mnt/sda1. A held publish stands
 * for a mount child that is still running when the screen closes. It
 * lands even if cancelled, which is the worst case for the screen. */
static pthread_mutex_t mount_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t mount_moved = PTHREAD_COND_INITIALIZER;
static bool named, hold_publish, publishing, stale_mount;
static unsigned publishes;
static const atomic_bool *publish_cancel;

bool __wrap_usb_media_publish(const atomic_bool *cancel, usb_print_mount_t *receipt)
{
    *receipt = (usb_print_mount_t){0};
    pthread_mutex_lock(&mount_lock);
    publishes++;
    publish_cancel = cancel;
    publishing = true;
    pthread_cond_broadcast(&mount_moved);
    while (hold_publish)
        pthread_cond_wait(&mount_moved, &mount_lock);
    named = true;
    publishing = false;
    bool refreshed = !stale_mount;
    pthread_mutex_unlock(&mount_lock);
    return refreshed;
}

void __wrap_usb_media_unpublish(void)
{
    pthread_mutex_lock(&mount_lock);
    named = false;
    pthread_mutex_unlock(&mount_lock);
}

static bool mount_state(bool *busy)
{
    pthread_mutex_lock(&mount_lock);
    bool result = named;
    if (busy)
        *busy = publishing;
    pthread_mutex_unlock(&mount_lock);
    return result;
}

static void check_stale_mount(void)
{
    pthread_mutex_lock(&mount_lock);
    stale_mount = true;
    pthread_mutex_unlock(&mount_lock);
    screen_mgr_push(&screen_print);
    const char *warning = locale_get("update.incomplete");
    for (int i = 0; i < 400 && !find_label(lv_screen_active(), warning); ++i) {
        usleep(5000);
        tick_count(1);
    }
    lv_obj_t *notice = find_label(lv_screen_active(), warning);
    assert(notice);
    /* Only the warning and the explicit source switch, never stale rows. */
    lv_obj_t *list = lv_obj_get_parent(notice);
    assert(lv_obj_get_child_count(list) == 2 && find_label(list, locale_get("print.saved")));
    screen_mgr_pop();
    pthread_mutex_lock(&mount_lock);
    stale_mount = false;
    pthread_mutex_unlock(&mount_lock);
}

/* Closing Print while its publish is in flight must leave no name for
 * the drive, and nothing may publish it again after the screen is gone. */
static void check_print_mount_on_close(void)
{
    bool busy = false;
    for (int i = 0; i < 400 && (mount_state(&busy) || busy); i++)
        usleep(5000);
    assert(!mount_state(&busy) && !busy);

    pthread_mutex_lock(&mount_lock);
    hold_publish = true;
    unsigned before = publishes;
    pthread_mutex_unlock(&mount_lock);
    screen_mgr_push(&screen_print);
    for (int i = 0; i < 400 && !busy; i++) {
        mount_state(&busy);
        if (!busy) {
            usleep(5000);
            tick_count(1);
        }
    }
    assert(busy && publishes == before + 1);
    screen_mgr_pop();
    assert(atomic_load(publish_cancel));

    pthread_mutex_lock(&mount_lock);
    hold_publish = false;
    pthread_cond_broadcast(&mount_moved);
    pthread_mutex_unlock(&mount_lock);
    for (int i = 0; i < 400 && (mount_state(&busy) || busy); i++)
        usleep(5000);
    assert(!mount_state(&busy) && !busy);
    tick_count(8);
    usleep(50000);
    assert(!mount_state(NULL) && publishes == before + 1);
}

static void check_temperature_readings(void)
{
    observed = (printer_state_t){.connected = true, .nozzle_temp_cur = 23, .bed_temp_cur = 18};
    screen_mgr_push(&screen_temp);
    lv_obj_t *nozzle = find_label(lv_screen_active(), "23\u00b0C");
    lv_obj_t *bed = find_label(lv_screen_active(), "18\u00b0C");
    assert(nozzle && bed);
    lv_obj_t *target = lv_obj_get_child(lv_obj_get_parent(nozzle), -1);
    assert(target != nozzle && !strcmp(lv_label_get_text(target), "0\u00b0C"));
    lv_obj_t *limit = find_label(lv_screen_active(), locale_get("temp.auto_off"));
    lv_area_t area;
    assert(limit);
    lv_obj_update_layout(limit);
    lv_obj_get_coords(limit, &area);
    assert(area.x1 >= 8 && area.x2 <= 311 && area.y2 <= 235);

    observed.connected = false;
    tick_count(1);
    assert(!strcmp(lv_label_get_text(nozzle), "--"));
    assert(!strcmp(lv_label_get_text(bed), "--"));
    assert(!strcmp(lv_label_get_text(target), "0\u00b0C"));
    observed.connected = observed.has_error = true;
    observed.nozzle_temp_missing = observed.bed_temp_missing = true;
    observed.nozzle_temp_cur = observed.bed_temp_cur = 0;
    tick_count(1);
    assert(!strcmp(lv_label_get_text(nozzle), "--"));
    assert(!strcmp(lv_label_get_text(bed), "--"));
    observed.bed_temp_missing = false;
    tick_count(1);
    assert(!strcmp(lv_label_get_text(nozzle), "--"));
    assert(!strcmp(lv_label_get_text(bed), "0\u00b0C"));
    observed.bed_temp_missing = true;
    observed.nozzle_temp_missing = false;
    tick_count(1);
    assert(!strcmp(lv_label_get_text(nozzle), "0\u00b0C"));
    assert(!strcmp(lv_label_get_text(bed), "--"));
    observed.has_error = observed.bed_temp_missing = false;
    observed.bed_temp_cur = 20;
    tick_count(1);
    assert(!strcmp(lv_label_get_text(bed), "20\u00b0C"));
    screen_mgr_pop();
}

static bool heater_tap(lv_obj_t *button, const char *lines)
{
    heater_lines[0] = '\0';
    tick_count(1);
    bool enabled = !lv_obj_has_state(button, LV_STATE_DISABLED);
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
    assert(!strcmp(heater_lines, enabled ? lines : ""));
    return enabled;
}

/* Heating by hand must not lock the page that ends it. */
static void check_temperature_actions(void)
{
    observed = (printer_state_t){.nozzle_temp_cur = 158,
        .nozzle_temp_set = 160, .bed_temp_cur = 41, .bed_temp_set = 40,
        .current_req = DENEB_PRINT_REQ_MANUAL_HEATING};
    screen_mgr_push(&screen_temp);
    lv_obj_t *cards = lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(
        find_label(lv_screen_active(), "0\u00b0C"))));
    lv_obj_t *nozzle = lv_obj_get_child(lv_obj_get_child(cards, 0), -1);
    lv_obj_t *bed = lv_obj_get_child(lv_obj_get_child(cards, 1), -1);
    lv_obj_t *cooldown = lv_obj_get_child(cards, 3);
    const char *off = "M104 S0|M140 S0|M106 S0";

    /* Opened offline: Set must not send the 0 of a slider that was never moved. */
    assert(!heater_tap(nozzle, "") && !find_label(lv_screen_active(), "160\u00b0C"));
    lv_obj_t *slider = lv_obj_get_child(lv_obj_get_child(cards, 1), -2);
    lv_slider_set_value(slider, 55, LV_ANIM_OFF);
    lv_obj_send_event(slider, LV_EVENT_VALUE_CHANGED, NULL);
    observed.connected = true;
    assert(heater_tap(nozzle, "M104 S160") && heater_tap(bed, "M140 S55"));
    screen_mgr_pop();

    screen_mgr_push(&screen_temp);
    assert(find_label(lv_screen_active(), "160\u00b0C") && find_label(lv_screen_active(), "40\u00b0C"));
    cards = lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(
        find_label(lv_screen_active(), "160\u00b0C"))));
    nozzle = lv_obj_get_child(lv_obj_get_child(cards, 0), -1);
    bed = lv_obj_get_child(lv_obj_get_child(cards, 1), -1);
    cooldown = lv_obj_get_child(cards, 3);
    assert(heater_tap(nozzle, "M104 S160") && heater_tap(bed, "M140 S40"));
    lv_obj_t *titles[] = {find_label(cards, locale_get("temp.nozzle")),
                          find_label(cards, locale_get("temp.bed"))};
    lv_obj_t *caption = lv_obj_get_child(cooldown, 0);
    assert(titles[0] && titles[1] && caption);
    for (int i = 0; i < 2; i++) {
        heater_result = i ? DENEB_COMMAND_UNCONFIRMED : -1;
        const char *message = locale_get(i ? "print.unconfirmed" : "print.failed");
        assert(heater_tap(nozzle, "M104 S160") && heater_tap(bed, "M140 S40"));
        assert(heater_tap(cooldown, off));
        /* A status update still changes the reading, without resending
         * or erasing a warning or pretending the targets are zero. */
        heater_lines[0] = '\0';
        observed.nozzle_temp_cur--;
        tick_count(1);
        assert(!heater_lines[0] && find_label(cards, i ? "156\u00b0C" : "157\u00b0C"));
        assert(find_label(cards, "160\u00b0C") && find_label(cards, "40\u00b0C"));
        lv_obj_update_layout(cards);
        for (int j = 0; j < 2; j++) {
            lv_obj_t *title = titles[j];
            lv_obj_t *numbers = lv_obj_get_child(lv_obj_get_parent(title), 2);
            assert(strstr(lv_label_get_text(title), message));
            assert(lv_obj_get_x2(title) < lv_obj_get_x(numbers));
        }
        assert(strstr(lv_label_get_text(caption), message));
        assert(lv_obj_get_width(caption) <= lv_obj_get_content_width(cooldown));
    }
    heater_result = 0;
    assert(heater_tap(bed, "M140 S40"));
    assert(find_label(cards, locale_get("temp.bed")));
    assert(strstr(lv_label_get_text(titles[0]), locale_get("print.unconfirmed")));
    assert(strstr(lv_label_get_text(caption), locale_get("print.unconfirmed")));
    /* The queue publishes zero targets before sending any command. */
    assert(heater_tap(cooldown, off));
    observed.nozzle_temp_set = observed.bed_temp_set = 0;
    assert(find_label(cards, "160\u00b0C") && find_label(cards, "40\u00b0C"));
    assert(!heater_tap(cooldown, "") && !heater_tap(nozzle, ""));
    observed.manual_id = cooldown_id;
    observed.manual_state = DENEB_MANUAL_RUNNING;
    tick_count(1);
    assert(strstr(lv_label_get_text(caption), "..."));
    lv_obj_update_layout(cards);
    assert(lv_obj_get_width(caption) <= lv_obj_get_content_width(cooldown));
    assert(strstr(lv_label_get_text(titles[0]), locale_get("print.unconfirmed")));
    observed.manual_state = DENEB_MANUAL_ERROR;
    tick_count(1);
    assert(strstr(lv_label_get_text(caption), locale_get("print.failed")));
    assert(find_label(cards, "160\u00b0C") && !heater_lines[0]);

    /* Completion of a different operation cannot confirm this Cooldown. */
    assert(heater_tap(cooldown, off));
    observed.manual_state = DENEB_MANUAL_COMPLETE;
    tick_count(DENEB_STATUS_STALE_MS / 500 + 1);
    assert(strstr(lv_label_get_text(caption), locale_get("print.unconfirmed")));
    assert(find_label(cards, "160\u00b0C"));

    /* A lost status stream must not turn a timeout into success. */
    assert(heater_tap(cooldown, off));
    observed.connected = false;
    lv_tick_inc(DENEB_MANUAL_TIMEOUT_MS + 10000);
    tick_count(1);
    assert(strstr(lv_label_get_text(caption), locale_get("print.unconfirmed")));
    assert(find_label(cards, "160\u00b0C"));
    observed.connected = true;

    assert(heater_tap(cooldown, off));
    observed.manual_id = cooldown_id;
    tick_count(1);
    assert(!find_label(lv_screen_active(), "160\u00b0C"));
    assert(find_label(cards, locale_get("temp.nozzle")));
    assert(!strstr(lv_label_get_text(caption), locale_get("print.unconfirmed")));

    observed.manual_state = DENEB_MANUAL_RUNNING;
    assert(!heater_tap(nozzle, "") && !heater_tap(bed, "") && !heater_tap(cooldown, ""));
    observed.manual_state = DENEB_MANUAL_COMPLETE;
    snprintf(observed.current_req, sizeof(observed.current_req), "Printing");
    observed.is_printing = true;
    assert(!heater_tap(nozzle, "") && !heater_tap(bed, "") && !heater_tap(cooldown, ""));
    snprintf(observed.current_req, sizeof(observed.current_req), DENEB_PRINT_REQ_IDLE);
    observed.is_printing = false;
    /* A visit to Status while the queue already reports zero must not
     * erase a choice or make it look like an acknowledged command. */
    const int choices[] = {175, 45};
    for (int i = 0; i < 2; ++i) {
        slider = lv_obj_get_child(lv_obj_get_child(cards, i), -2);
        lv_slider_set_value(slider, choices[i], LV_ANIM_OFF);
        lv_obj_send_event(slider, LV_EVENT_VALUE_CHANGED, NULL);
    }
    assert(heater_tap(cooldown, off));
    screen_mgr_pop();
    observed.manual_id = cooldown_id;
    observed.manual_state = DENEB_MANUAL_RUNNING;
    screen_mgr_push(&screen_temp);
    assert(find_label(lv_screen_active(), "175\u00b0C"));
    assert(find_label(lv_screen_active(), "45\u00b0C"));
    cards = lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(
        find_label(lv_screen_active(), "175\u00b0C"))));
    assert(!heater_tap(lv_obj_get_child(cards, 3), ""));
    screen_mgr_pop();
    observed.manual_state = DENEB_MANUAL_ERROR;
    screen_mgr_push(&screen_temp);
    assert(find_label(lv_screen_active(), "175\u00b0C"));
    assert(find_label(lv_screen_active(), "45\u00b0C"));
    cards = lv_obj_get_parent(lv_obj_get_parent(lv_obj_get_parent(
        find_label(lv_screen_active(), "175\u00b0C"))));
    caption = lv_obj_get_child(lv_obj_get_child(cards, 3), 0);
    assert(strstr(lv_label_get_text(caption), locale_get("print.failed")));
    screen_mgr_pop();
}

static const char material[] =
    "{\"type_of_change\":\"material_change\",\"origin_name\":\"PLA\",\"target_name\":\"PETG\"}";
static const char nozzle[] =
    "{\"target_name\":\"0.6 mm\",\"origin_name\":\"0.4 mm\",\"type_of_change\":\"print_core_change\"}";
static unsigned starts, aborts;
static bool allow_start, replace_during_abort;

static void queue_fixture(int tracker, const char *first, const char *second)
{
    FILE *f = fopen(DENEB_PENDING_JOB_PATH, "w");
    assert(f);
    fprintf(f, "[{\"name\":\"Test.gcode\",\"path\":\"/fixture/Test.gcode\","
            "\"deneb_tracker\":%d,\"configuration_changes_required\": [%s%s%s]}]",
            tracker, first, second ? ", " : "", second ? second : "");
    assert(fclose(f) == 0);
}

static int permit_start(void *ctx) { (void)ctx; return allow_start; }

static bool lose_start_reply;

static int record_start(void *ctx, const deneb_print_job_start_plan_t *plan)
{
    (void)ctx;
    assert(!strcmp(plan->path, "/fixture/Test.gcode"));
    starts++;
    return lose_start_reply ? DENEB_COMMAND_UNCONFIRMED : 0;
}

static bool fail_cleanup;

int __real_deneb_pending_job_file_finish_locked(const char *path,
    const deneb_pending_job_file_t *job, const deneb_pending_job_action_plan_t *plan);
int __wrap_deneb_pending_job_file_finish_locked(const char *path,
    const deneb_pending_job_file_t *job, const deneb_pending_job_action_plan_t *plan)
{
    return fail_cleanup ? -1 : __real_deneb_pending_job_file_finish_locked(path, job, plan);
}

static int record_abort(void *ctx)
{
    (void)ctx;
    aborts++;
    if (replace_during_abort)
        queue_fixture(3, nozzle, NULL);
    return 0;
}

int backend_send_pending_instruction(const deneb_pending_job_file_t *shown,
                                     const char *instruction)
{
    deneb_pending_job_dispatch_ops_t ops = { NULL, permit_start, record_abort, record_start };
    return deneb_pending_job_dispatch_conflict(shown, instruction, &ops);
}

static void pump_timers(void)
{
    finish_lookups();
    lv_tick_inc(50);
    lv_timer_handler();
}

/* The page asks the settings for the installed material on its own thread. */
static void check_row(const char *type, const char *loaded, const char *target)
{
    lv_obj_t *label = find_label(lv_screen_active(), type);
    assert(label);
    lv_obj_t *line = lv_obj_get_parent(label);
    lv_obj_t *left = lv_obj_get_child(line, 1), *right = lv_obj_get_child(line, 2);
    for (int i = 0; i < 3000 && left && strcmp(lv_label_get_text(left), loaded); ++i)
        pump_timers();
    lv_obj_update_layout(line);
    assert(left && !strcmp(lv_label_get_text(left), loaded));
    assert(right && !strcmp(lv_label_get_text(right), target));
    assert(lv_obj_get_x(left) == lv_obj_get_x(find_label(lv_screen_active(), "Installed")));
    assert(lv_obj_get_x(right) == lv_obj_get_x(find_label(lv_screen_active(), "File requires")));
}

static void settings_hold(const char *selected, const char *nozzle)
{
    /* A lookup of an earlier page can still read them. A held one has already. */
    finish_lookups();
    snprintf(selected_guid, sizeof(selected_guid), "%s", selected);
    snprintf(nozzle_guid, sizeof(nozzle_guid), "%s", nozzle);
}

/* A network job for the selected material, which nobody has confirmed */
static void check_unconfirmed_conflict(void)
{
    static const char *const languages[] = {"de", "fr", "nl", "zh-Hans", "en-pirate", "en-1337", "en"};
    static const char change[] =
        "{\"type_of_change\":\"material_change\",\"index\":0,\"origin_id\":\"\",\"origin_name\":\"Unknown\","
        "\"target_id\":\"" DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID "\",\"target_name\":\"Generic PLA\"}";
    /* The question about it fits between the longest list and the buttons. */
    snprintf(nozzle_guid, sizeof(nozzle_guid), "%s", selected_guid);
    queue_fixture(5, nozzle, change);
    for (unsigned i = 0; i < sizeof(languages) / sizeof(*languages); ++i) {
        assert(!locale_set(languages[i]));
        screen_mgr_push(&screen_print_conflict);
        lv_obj_t *hint = find_label(lv_screen_active(), locale_get("print_conflict.check_loaded"));
        lv_obj_t *button = visible_button(locale_get("print_conflict.continue"));
        lv_obj_t *last = lv_obj_get_parent(find_label(lv_screen_active(), locale_get("status.nozzle")));
        assert(hint && button && find_label(lv_screen_active(), locale_get("material.current_unknown")));
        lv_obj_update_layout(hint);
        lv_area_t text, above, below;
        lv_obj_get_coords(hint, &text);
        lv_obj_get_coords(last, &above);
        lv_obj_get_coords(button, &below);
        assert(text.y1 > above.y2 && text.y2 < below.y1 && below.y2 < 240);
        assert(text.x1 >= 0 && text.x2 < 320);
        /* Each of the three buttons shows its whole text. */
        lv_obj_t *actions = lv_obj_get_parent(button);
        assert(lv_obj_get_child_count(actions) == 3 && visible_button(locale_get("material.change")));
        for (int n = 0; n < 3; ++n) {
            lv_obj_t *item = lv_obj_get_child(actions, n), *label = lv_obj_get_child(item, 0);
            const lv_font_t *font = lv_obj_get_style_text_font(label, 0);
            lv_point_t size, word;
            lv_text_get_size(&size, lv_label_get_text(label), font, 0, 0,
                             lv_obj_get_content_width(label), LV_TEXT_FLAG_NONE);
            assert(lv_obj_get_height(label) >= size.y && size.y <= 2 * lv_font_get_line_height(font));
            lv_obj_get_coords(item, &above);
            lv_obj_get_coords(label, &text);
            assert(text.x1 > above.x1 && text.x2 < above.x2 && text.y1 > above.y1 && text.y2 < above.y2);
            assert(!n || above.x1 > below.x2);
            below = above;
            /* No word is cut in two. */
            char words[64];
            snprintf(words, sizeof(words), "%s", lv_label_get_text(label));
            for (char *w = strtok(words, " "); w; w = strtok(NULL, " ")) {
                lv_text_get_size(&word, w, font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
                assert(word.x <= lv_obj_get_content_width(label));
            }
        }
        screen_mgr_pop();
    }
    /* The page shows the whole name of every built-in material at once. */
    const deneb_print_profile_material_choice_t *material;
    for (size_t i = 0; (material = deneb_print_profile_material_choice(i)); ++i) {
        char named[256];
        snprintf(named, sizeof(named), "{\"type_of_change\":\"material_change\",\"index\":0,\"origin_id\":\"%s\","
                 "\"origin_name\":\"%s\",\"target_id\":\"x\",\"target_name\":\"Imported\"}",
                 material->guid, material->label);
        settings_hold(material->guid, "");
        queue_fixture(5, nozzle, named);
        screen_mgr_push(&screen_print_conflict);
        check_row("Material", material->label, "Imported");
        lv_obj_t *name = find_label(lv_screen_active(), material->label);
        lv_obj_update_layout(name);
        assert(lv_label_get_long_mode(name) == LV_LABEL_LONG_MODE_WRAP);
        assert(lv_obj_get_height(name) <= lv_obj_get_height(lv_obj_get_parent(name)));
        screen_mgr_pop();
    }
    /* A longer one moves, on one line, also if the settings answer later. */
    static const char longest[] = "Another brand with a long name, a type and at the end its color";
    char named[256];
    snprintf(named, sizeof(named), "{\"type_of_change\":\"material_change\",\"index\":0,\"origin_id\":\"\","
             "\"origin_name\":\"Unknown\",\"target_id\":\"x\",\"target_name\":\"%s\"}", longest);
    settings_hold(imported_guid, "");
    queue_fixture(5, nozzle, named);
    screen_mgr_push(&screen_print_conflict);
    assert(find_label(lv_screen_active(), "Unknown"));
    check_row("Material", imported_name, longest);
    for (int side = 0; side < 2; ++side) {
        lv_obj_t *moving = find_label(lv_screen_active(), side ? longest : imported_name);
        assert(lv_label_get_long_mode(moving) == LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
        assert(lv_obj_get_height(moving) == lv_font_get_line_height(&deneb_font_12));
    }
    screen_mgr_pop();
    settings_hold(DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID, DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID);
    queue_fixture(5, change, NULL);
    unsigned previous = starts;
    screen_mgr_push(&screen_print_conflict);
    check_row("Material", "Unknown", "Generic PLA");
    allow_start = false;
    click("Continue Anyway");
    assert(starts == previous && !*confirmed_guid);
    allow_start = true;
    click("Continue Anyway");
    assert(starts == previous + 1 && !strcmp(confirmed_guid, DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID));
    starts = previous;
    *confirmed_guid = '\0';
}

static void queue_field(const char *field)
{
    FILE *f = fopen(DENEB_PENDING_JOB_PATH, "w");
    assert(f);
    fprintf(f, "[{\"path\":\"/fixture/Test.gcode\",\"deneb_tracker\":1,%s}]", field);
    assert(fclose(f) == 0);
}

static void check_invalid_conflict(void)
{
    deneb_pending_job_file_t job;
    deneb_pending_job_action_plan_t plan;
    unsigned previous_starts = starts, previous_aborts = aborts;
    assert(deneb_pending_job_file_has_conflict_default());
    assert(deneb_pending_job_file_load_conflict_default(&job) == 0 && job.invalid_changes);
    assert(!job.material.required && !job.material.loaded[0] && !job.material.target[0]);
    assert(!job.nozzle.required && !job.nozzle.loaded[0] && !job.nozzle.target[0]);
    assert(job.path[0]);
    assert(deneb_pending_job_file_plan_action(&job, DENEB_PRINT_REQ_PREPARE, &plan) < 0);
    assert(plan.kind == DENEB_PENDING_JOB_ACTION_NONE);

    screen_mgr_push(&screen_print_conflict);
    check_row("Nozzle", "Unknown", "Unknown");
    check_row("Material", "Unknown", "Unknown");
    lv_obj_t *button = visible_button("Continue Anyway");
    assert(lv_obj_has_state(button, LV_STATE_DISABLED));
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
    assert(find_label(lv_screen_active(), "Invalid job details. Cancel only."));
    assert(!print_conflict_close_if_answered());
    assert(starts == previous_starts && aborts == previous_aborts);
    click("Cancel");
    assert(aborts == previous_aborts + 1 && !deneb_pending_job_file_has_pending_default());
    assert(screen_mgr_depth() == 1);
}

/* Cura, the Web and Digital Factory can answer while the page is open. */
static void check_answered_elsewhere(void)
{
    static const char uuid[] = "11111111-2222-4333-8aaa-bbbbbbbbbbbb";
    char other[256];
    unsigned previous_starts = starts, previous_aborts = aborts;
    assert(!print_conflict_close_if_answered());
    for (int i = 0; i < 4; ++i) {
        snprintf(other, sizeof(other), "\"status\":\"wait_user_action\",\"uuid\":\"%s\",\"name\":\"Test.gcode\","
                 "\"configuration_changes_required\":[%s]", uuid, nozzle);
        queue_field(other);
        screen_mgr_push(&screen_print_conflict);
        assert(!print_conflict_close_if_answered() && screen_mgr_depth() == 2);
        deneb_pending_job_dispatch_ops_t ops = { NULL, permit_start, record_abort, record_start };
        if (i < 2)
            assert(!deneb_pending_job_dispatch_uuid(uuid, i ? DENEB_COMMAND_VERB_ABORT : DENEB_PRINT_REQ_PREPARE, &ops));
        else if (i == 2)
            assert(!deneb_pending_job_file_clear_default());
        else
            queue_fixture(7, material, NULL);
        assert(print_conflict_close_if_answered() && screen_mgr_depth() == 1);
        assert(!print_conflict_close_if_answered());
        /* A new job gets its own page. */
        assert(print_conflict_has_pending() == (i == 3));
    }
    assert(starts == previous_starts + 1 && aborts == previous_aborts + 1);
    starts = previous_starts;
    aborts = previous_aborts;
    /* The answer came just before the page opened, or before a tap on it. */
    for (int i = 0; i < 2; ++i) {
        queue_fixture(7, nozzle, NULL);
        if (!i)
            assert(!deneb_pending_job_file_clear_default());
        screen_mgr_push(&screen_print_conflict);
        if (i) {
            assert(!deneb_pending_job_file_clear_default());
            click("Continue Anyway");
        }
        assert(find_label(lv_screen_active(), "Job changed. Close to refresh."));
        assert(print_conflict_close_if_answered() && screen_mgr_depth() == 1);
    }
    /* The record of the job that prints could not be cleared. */
    queue_field(other);
    screen_mgr_push(&screen_print_conflict);
    printer_state_t idle = observed;
    snprintf(observed.uuid, sizeof(observed.uuid), "%s", "22222222-2222-4333-8aaa-bbbbbbbbbbbb");
    observed.is_printing = true;
    assert(!print_conflict_close_if_answered() && print_conflict_has_pending());
    snprintf(observed.uuid, sizeof(observed.uuid), "%s", uuid);
    assert(print_conflict_close_if_answered() && screen_mgr_depth() == 1 && !print_conflict_has_pending());
    observed = idle;
    assert(print_conflict_has_pending());
    /* What became of the person's own answer stays. */
    screen_mgr_push(&screen_print_conflict);
    fail_cleanup = true;
    click("Cancel");
    fail_cleanup = false;
    assert(!deneb_pending_job_file_clear_default());
    assert(!print_conflict_close_if_answered());
    assert(find_label(lv_screen_active(), "Sent. Check job status."));
    click("Close");
    aborts = previous_aborts;
}

static void test_print_conflict(void)
{
    assert(deneb_pending_job_file_clear_default() == 0);
    assert(screen_print_conflict.destroy);
    settings_hold(DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID, "");
    queue_fixture(1, nozzle, NULL);
    screen_mgr_push(&screen_print_conflict);
    check_row("Nozzle", "0.4 mm", "0.6 mm");
    assert(!find_label(lv_screen_active(), "Material"));
    click("Continue Anyway");
    assert(!starts && find_label(lv_screen_active(), "Unable to update print. Try again."));
    allow_start = true;
    click("Continue Anyway");
    assert(starts == 1 && !deneb_pending_job_file_has_conflict_default());
    assert(!*confirmed_guid); /* only the nozzle was in question */
    check_unconfirmed_conflict();
    check_answered_elsewhere();

    settings_hold(DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID, "");
    queue_fixture(1, material, NULL);
    screen_mgr_push(&screen_print_conflict);
    check_row("Material", "Generic PLA", "PETG");
    assert(!find_label(lv_screen_active(), "Nozzle"));
    assert(!find_label(lv_screen_active(), locale_get("print_conflict.check_loaded")));
    queue_fixture(2, material, NULL);
    click("Cancel");
    assert(!aborts && lv_obj_has_state(visible_button("Continue Anyway"), LV_STATE_DISABLED));
    click("Close");

    queue_fixture(2, nozzle, material);
    screen_mgr_push(&screen_print_conflict);
    check_row("Material", "Generic PLA", "PETG");
    check_row("Nozzle", "0.4 mm", "0.6 mm");
    assert(find_label(lv_screen_active(), "Test.gcode"));
    lv_area_t bounds;
    lv_obj_get_coords(visible_button("Continue Anyway"), &bounds);
    assert(bounds.y2 < 240 && bounds.x2 < 320 && bounds.y1 > 160);
    queue_fixture(2, material, NULL);
    click("Continue Anyway");
    assert(starts == 1 && find_label(lv_screen_active(), "Job changed. Close to refresh."));
    click("Close");

    screen_mgr_push(&screen_print_conflict);
    replace_during_abort = true;
    click("Cancel");
    assert(aborts == 1 && deneb_pending_job_file_has_conflict_default());
    screen_mgr_push(&screen_print_conflict);
    check_row("Nozzle", "0.4 mm", "0.6 mm");
    replace_during_abort = false;
    click("Cancel");
    assert(aborts == 2 && !deneb_pending_job_file_has_pending_default());

    queue_fixture(4, material, NULL);
    screen_mgr_push(&screen_print_conflict);
    fail_cleanup = true;
    click("Cancel");
    assert(aborts == 3 && find_label(lv_screen_active(), "Sent. Check job status."));
    assert(deneb_pending_job_file_has_conflict_default());
    fail_cleanup = false;
    click("Close");
    screen_mgr_push(&screen_print_conflict);
    click("Continue Anyway");
    assert(starts == 1 && find_label(lv_screen_active(), "Unconfirmed. Check job status."));
    click("Close");
    screen_mgr_push(&screen_print_conflict);
    click("Cancel");
    assert(aborts == 3 && find_label(lv_screen_active(), "Unconfirmed. Check job status."));
    click("Close");
    assert(deneb_pending_job_file_clear_default() == 0);

    queue_fixture(1, nozzle, nozzle);
    check_invalid_conflict();
    queue_fixture(1, material, "{\"type_of_change\":\"print_core_change\"}");
    check_invalid_conflict();
    queue_fixture(1, "", NULL);
    check_invalid_conflict();
    queue_fixture(1, material, NULL);
    assert(deneb_pending_job_file_has_conflict_default());
    FILE *f = fopen(DENEB_PENDING_JOB_PATH, "r+");
    assert(f && fseek(f, -2, SEEK_END) == 0);
    assert(ftruncate(fileno(f), ftell(f)) == 0);
    assert(fclose(f) == 0);
    check_invalid_conflict();
    queue_fixture(1, nozzle, NULL);
    f = fopen(DENEB_PENDING_JOB_PATH, "a");
    assert(f && fputc('\0', f) == 0 && fputs("[]", f) >= 0);
    assert(fclose(f) == 0);
    check_invalid_conflict();
    queue_field("\"configuration_changes_required\":false");
    check_invalid_conflict();
    queue_field("\"configuration_changes_required\" []");
    check_invalid_conflict();
    queue_field("\"status\":\"wait_user_action\"");
    check_invalid_conflict();
    queue_field("\"name\":\"configuration_changes_required\"");
    assert(!deneb_pending_job_file_has_conflict_default());
    unsigned cancelled = aborts;
    queue_fixture(1, "{\"type_of_change\":\"material_change\","
                  "\"origin_name\":\"print_core_change\",\"target_name\":\"\"}", NULL);
    deneb_pending_job_file_t job;
    assert(!deneb_pending_job_file_load_conflict_default(&job));
    assert(!strcmp(job.material.loaded, "print_core_change") && !job.nozzle.required);
    screen_mgr_push(&screen_print_conflict);
    check_row("Material", "Generic PLA", "Unknown");
    assert(!find_label(lv_screen_active(), "Nozzle"));
    assert(unlink(DENEB_PENDING_JOB_PATH) == 0);
    click("Continue Anyway");
    assert(starts == 1 && aborts == cancelled);
    click("Close");

    queue_fixture(9, material, NULL);
    lose_start_reply = true;
    for (int attempt = 0; attempt < 2; ++attempt) {
        screen_mgr_push(&screen_print_conflict);
        click("Continue Anyway");
        assert(starts == 2 && find_label(lv_screen_active(), "Unconfirmed. Check job status."));
        assert(lv_obj_has_state(visible_button("Continue Anyway"), LV_STATE_DISABLED));
        click("Close");
        lose_start_reply = false;
    }
    assert(deneb_pending_job_file_clear_default() == 0);
    assert(screen_mgr_depth() == 1);
}

/* Heats at the suggested value. */
static void heat_nozzle(int target)
{
    observed.connected = true;
    observed.nozzle_temp_set = observed.bed_temp_set = 0;
    observed.material_sample_ms = 0;
    observed.manual_state = DENEB_MANUAL_NONE;
    observed.current_req[0] = 0;
    expect_proposal(target);
    expect_move("set", target, 0);
    click(locale_get("temp.set"));
    head_in_front(target);
    observed.nozzle_temp_cur = (float)target;
    tick_count(1);
    observed.material_sample_ms = lv_tick_get();
    tick_count(1);
}

/* Heats and starts a load, up to the moving feeder. */
static void start_load(int target)
{
    heat_nozzle(target);
    show_steps(true);
    expect_move("load", target, target);
    click(locale_get("material.load_short"));
    /* From the first moment, a print has to ask what is loaded. */
    assert(*nozzle_guid);
    /* The service can still be on its way to the front: nothing to end yet. */
    lv_obj_t *done = visible_button(locale_get("material.done"));
    assert(lv_obj_has_state(done, LV_STATE_DISABLED));
    observed.material_phase = DENEB_MATERIAL_PHASE_PARK;
    tick_count(1);
    assert(lv_obj_has_state(done, LV_STATE_DISABLED));
    assert(find_label(lv_screen_active(), locale_get("material.parking")));
    assert(!find_label(lv_screen_active(), locale_get("material.load_running")));
    unsigned sent = material_requests;
    lv_obj_send_event(done, LV_EVENT_CLICKED, NULL);
    assert(material_requests == sent);
    observed.material_phase = DENEB_MATERIAL_PHASE_FEED;
    tick_count(1);
    assert(!lv_obj_has_state(done, LV_STATE_DISABLED));
    assert(find_label(lv_screen_active(), locale_get("material.load_running")));
    assert(lv_obj_has_state(visible_button(locale_get("material.unload_short")), LV_STATE_DISABLED));
}

static void end_load(void)
{
    observed.manual_state = DENEB_MANUAL_COMPLETE;
    observed.material_phase = DENEB_MATERIAL_PHASE_NONE;
    observed.nozzle_temp_set = 0;
    observed.current_req[0] = 0;
    tick_count(1);
    assert(lv_obj_has_state(visible_button(locale_get("material.stop")), LV_STATE_DISABLED));
}

static void look_up_again(void)
{
    tick_count(1);
    finish_lookups();
    tick_count(1);
}

static bool question_names(const char *name)
{
    lv_obj_t *question = find_label(lv_screen_active(), locale_get("material.loaded_name"));
    lv_obj_t *label = question ? find_label(lv_obj_get_parent(question), name) : NULL;
    if (label) {
        /* The name above the question, and both inside the border of the card */
        lv_area_t outer, first, second;
        lv_obj_update_layout(lv_screen_active());
        lv_obj_get_coords(lv_obj_get_parent(question), &outer);
        lv_obj_get_coords(label, &first);
        lv_obj_get_coords(question, &second);
        assert(outer.y1 < first.y1 && first.y2 < second.y1 && second.y2 < outer.y2);
    }
    return label != NULL;
}

/* The page does not know what went in, and asks for the selected material. */
static bool asks_for(const char *name)
{
    return question_names(name) &&
           !lv_obj_has_state(visible_button(locale_get("material.done")), LV_STATE_DISABLED);
}

/* A new material after another one: hot enough for both until the person has
 * seen it come out, and the end of the load switches the nozzle off. */
static void check_material_change(void)
{
    static const char abs_guid[] = "60636bb4-518f-42e7-8237-fe77b194ebe0";
    static const char pla_guid[] = DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID;
    observed.nozzle_temp_set = observed.bed_temp_set = 0;
    observed.manual_state = DENEB_MANUAL_NONE;
    observed.current_req[0] = 0;

    /* The menu asks for the new material first. */
    screen_mgr_push(&screen_material);
    assert(find_label(lv_screen_active(), locale_get("material.insert_material")));
    lv_obj_t *set_row = visible_button(locale_get("material.set"));
    lv_obj_update_layout(set_row);
    assert(lv_obj_get_y(set_row) < lv_obj_get_y(visible_button(locale_get("material.load_change"))));

    /* So does the page while nothing else has been selected. */
    settings_hold(pla_guid, "");
    click(locale_get("material.load_change"));
    expect_proposal(210);
    assert(find_label(lv_screen_active(), locale_get("material.choose_first")));
    click(LV_SYMBOL_LEFT);
    /* The temperature of an imported profile is not known. The page starts
     * from what it knows, and says that this can be too low. */
    static const char imported[] = "00000007-0000-0000-0000-00000000000b";
    static const struct { const char *selected, *older; int target; } unknown[] = {
        {pla_guid, imported, 210}, {abs_guid, imported, 250}, {imported, imported, 210},
        {imported, pla_guid, 210}, {imported, abs_guid, 250}, {imported, "", 210},
    };
    for (unsigned i = 0; i < sizeof(unknown) / sizeof(*unknown); ++i) {
        settings_hold(unknown[i].selected, unknown[i].older);
        click(locale_get("material.load_change"));
        expect_proposal(unknown[i].target);
        assert(find_label(lv_screen_active(), locale_get("material.temp_unknown")));
        lv_slider_set_value(material_slider(), 260, LV_ANIM_OFF);
        lv_obj_send_event(material_slider(), LV_EVENT_VALUE_CHANGED, NULL);
        assert(find_label(lv_screen_active(), locale_get("material.temp_unknown")));
        click(LV_SYMBOL_LEFT);
    }
    /* From a cooler to a hotter material, and the other way round */
    settings_hold(abs_guid, pla_guid);
    click(locale_get("material.load_change"));
    expect_proposal(250);
    assert(find_label(lv_screen_active(), locale_get("material.set_target")));
    click(LV_SYMBOL_LEFT);
    settings_hold(pla_guid, abs_guid);
    click(locale_get("material.load_change"));
    expect_proposal(250);
    assert(find_label(lv_screen_active(), locale_get("material.old_hotter")));
    lv_slider_set_value(material_slider(), 230, LV_ANIM_OFF);
    lv_obj_send_event(material_slider(), LV_EVENT_VALUE_CHANGED, NULL);
    assert(find_label(lv_screen_active(), locale_get("material.set_target")));
    lv_slider_set_value(material_slider(), 250, LV_ANIM_OFF);
    lv_obj_send_event(material_slider(), LV_EVENT_VALUE_CHANGED, NULL);

    /* A print that somebody continued meanwhile has settled the material. */
    *nozzle_guid = '\0';
    observed.is_printing = true;
    tick_count(1);
    assert(find_label(lv_screen_active(), locale_get("material.busy")));
    observed.is_printing = false;
    observed.plate_id = 7;
    tick_count(1);
    assert(find_label(lv_screen_active(), locale_get("level.plate")));
    assert(lv_obj_has_state(visible_button(locale_get("temp.set")), LV_STATE_DISABLED));
    observed.plate_id = 0;
    expect_proposal(210);
    assert(find_label(lv_screen_active(), locale_get("material.choose_first")));
    click(LV_SYMBOL_LEFT);
    settings_hold(pla_guid, abs_guid);
    click(locale_get("material.load_change"));

    /* Done says that the new material has come out. */
    start_load(250);
    click(locale_get("material.done"));
    lv_obj_t *done = visible_button(locale_get("material.done"));
    assert(lv_obj_has_state(done, LV_STATE_DISABLED) && material_requests == 13 && !nozzle_saves);
    end_load();
    assert(nozzle_saves == 1 && !*nozzle_guid);
    assert(find_label(lv_screen_active(), locale_get("material.loaded")));
    assert(lv_obj_has_state(visible_button(locale_get("material.load_short")), LV_STATE_DISABLED));
    expect_proposal(210); /* the next one needs the new material's value only */
    assert(find_label(lv_screen_active(), locale_get("material.loaded")));
    click(LV_SYMBOL_LEFT);

    /* The end of the planned time does not. Each retry stays hot enough. */
    settings_hold(pla_guid, abs_guid);
    for (int retry = 0; retry < 2; ++retry) {
        click(locale_get("material.load_change"));
        start_load(250);
        end_load();
        assert(nozzle_saves == 1 && find_label(lv_screen_active(), locale_get("material.loaded_check")));
        expect_proposal(250);
        assert(!lv_obj_has_state(visible_button(locale_get("material.done")), LV_STATE_DISABLED));
        if (!retry)
            click(LV_SYMBOL_LEFT);
    }
    /* The person can still confirm it then, also after a failed save. */
    nozzle_save_result = -1;
    click(locale_get("material.done"));
    assert(nozzle_saves == 2 && find_label(lv_screen_active(), locale_get("settings.save_failed")));
    expect_proposal(250);
    nozzle_save_result = 0;
    click(locale_get("material.done"));
    assert(nozzle_saves == 3 && !*nozzle_guid);
    assert(find_label(lv_screen_active(), locale_get("material.loaded")));
    assert(lv_obj_has_state(visible_button(locale_get("material.load_short")), LV_STATE_DISABLED));
    expect_proposal(210);
    assert(material_requests == 17);

    /* Nothing else was selected before this load. Done during it only says
     * that something came out: no print starts until a second one, which names
     * the material. */
    start_load(210);
    click(locale_get("material.done"));
    end_load();
    static const char *const languages[] = {"en", "de", "fr", "zh-Hans", "en-pirate", "en-1337", "nl"};
    for (unsigned i = 0; i < sizeof(languages) / sizeof(languages[0]); ++i) {
        assert(!locale_set(languages[i]));
        tick_count(1);
        assert(question_names("Generic PLA"));
    }
    assert(nozzle_saves == 3 && *nozzle_guid && asks_for("Generic PLA"));
    click(locale_get("material.done"));
    assert(nozzle_saves == 4 && !*nozzle_guid);
    assert(find_label(lv_screen_active(), locale_get("material.loaded")));
    expect_proposal(210);
    /* The person leaves to select what it was. */
    start_load(210);
    end_load();
    assert(asks_for("Generic PLA"));
    click(LV_SYMBOL_LEFT);
    assert(material_requests == 22 && nozzle_saves == 4 && *nozzle_guid);

    /* The longest name of a built-in material fits above the question, too.
     * A longer one moves there. */
    const deneb_print_profile_material_choice_t *material, *longest = NULL;
    int32_t width = 0;
    for (size_t i = 0; (material = deneb_print_profile_material_choice(i)); ++i) {
        lv_point_t size;
        lv_text_get_size(&size, material->label, &deneb_font_12, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        if (size.x > width) {
            width = size.x;
            longest = material;
        }
    }
    assert(!strcmp(longest->brand, "Ultimaker"));
    imported_temp = 240;
    for (int imported = 0; imported < 2; ++imported) {
        const char *name = imported ? imported_name : longest->label;
        settings_hold(imported ? imported_guid : longest->guid, "");
        click(locale_get("material.load_change"));
        start_load(imported ? imported_temp : longest->print_temp_c);
        end_load();
        look_up_again();
        assert(asks_for(name));
        lv_obj_t *label = find_label(lv_screen_active(), name);
        assert(lv_label_get_long_mode(label) == LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
        assert(lv_obj_get_height(label) == lv_font_get_line_height(&deneb_font_12));
        assert(imported || width <= lv_obj_get_content_width(label));
        click(LV_SYMBOL_LEFT);
    }
    assert(material_requests == 26 && nozzle_saves == 4);

    /* The page could not read the settings when it opened. It asks them again
     * after the load, and Done ends what they hold, or says that it did not. */
    for (int another = 0; another < 2; ++another) {
        settings_hold(pla_guid, another ? abs_guid : "");
        atomic_store(&settings_unreadable, true);
        click(locale_get("material.load_change"));
        expect_proposal(210);
        assert(find_label(lv_screen_active(), locale_get("material.temp_unknown")));
        lv_slider_set_value(material_slider(), 250, LV_ANIM_OFF);
        lv_obj_send_event(material_slider(), LV_EVENT_VALUE_CHANGED, NULL);
        start_load(250);
        end_load();
        look_up_again();
        assert(asks_for(locale_get("material.current_unknown")));
        atomic_store(&settings_unreadable, false);
        if (another) {
            /* The heat that the person chose stays for another try. */
            start_load(250);
            end_load();
            look_up_again();
            assert(find_label(lv_screen_active(), locale_get("material.loaded_check")));
        }
        nozzle_save_result = -1;
        click(locale_get("material.done"));
        assert(find_label(lv_screen_active(), locale_get("settings.save_failed")));
        nozzle_save_result = 0;
        click(locale_get("material.done"));
        assert(nozzle_saves == 6U + 2 * another && !*nozzle_guid);
        expect_proposal(210);
        click(LV_SYMBOL_LEFT);
    }
    click(LV_SYMBOL_LEFT);
    assert(material_requests == 32 && screen_mgr_depth() == 1);
}

/* Through the pages, from the brand to Confirm */
static void select_material(const char *type, bool in_nozzle)
{
    click(locale_get("material.set"));
    click("Generic");
    click(type);
    click("Generic");
    lv_obj_t *row = lv_obj_get_parent(find_label(lv_screen_active(), locale_get("material.in_nozzle")));
    lv_obj_t *answer = lv_obj_get_child_by_type(row, 0, &lv_switch_class);
    assert(!lv_obj_has_state(answer, LV_STATE_CHECKED)); /* never assumed */
    if (in_nozzle)
        lv_obj_add_state(answer, LV_STATE_CHECKED);
    lv_obj_t *confirm = lv_obj_get_child(lv_obj_get_parent(row), -1);
    assert(find_label(confirm, locale_get("confirm.title")));
    lv_obj_send_event(confirm, LV_EVENT_CLICKED, NULL);
    assert(!strcmp(screen_mgr_current_name(), "material.set"));
    click(LV_SYMBOL_LEFT);
}

/* One visit to Load / Change Material */
static void change_material(char action, int target)
{
    click(locale_get("material.load_change"));
    if (action == 'U') {
        heat_nozzle(target);
        show_steps(false);
        expect_move("unload", target, target);
        click(locale_get("material.unload_short"));
        /* From the first moment, a print has to ask what is loaded. */
        assert(*nozzle_guid);
        observed.manual_state = DENEB_MANUAL_COMPLETE;
        tick_count(1);
        assert(find_label(lv_screen_active(), locale_get("material.replace")));
        expect_move("set", 0, target);
        click(locale_get("material.stop"));
        observed.nozzle_temp_set = 0;
        observed.current_req[0] = 0;
    } else {
        bool chosen = *nozzle_guid && strcmp(nozzle_guid, selected_guid);
        start_load(target);
        if (action == 'X') {
            click(locale_get("material.stop"));
            observed.manual_state = DENEB_MANUAL_CANCELLED;
            observed.material_phase = DENEB_MATERIAL_PHASE_NONE;
            observed.nozzle_temp_set = 0;
            observed.current_req[0] = 0;
            tick_count(1);
        } else {
            if (action == 'D') {
                expect_move("finish", target, target);
                click(locale_get("material.done"));
            }
            end_load();
            if (action == 't' || (action == 'D' && !chosen))
                click(locale_get("material.done"));
            /* Done leaves nothing that a later print has to ask about. */
            assert(action == 'T' || !*nozzle_guid);
        }
    }
    click(LV_SYMBOL_LEFT);
    assert(!expected_count);
}

/* What the nozzle holds follows only from what a person has said: a selection
 * leaves the material before it in there, Done and "Already in the nozzle"
 * end that. Whatever the order, the next change is hot enough for each
 * material that can still be in there.
 *   a g l  select ABS (250), PETG (245) or PLA (210) for the next load
 *   A G L  the same with "Already in the nozzle"
 *   D      load, with Done while the feeder moves, and once more if nothing
 *          else was selected before
 *   t T    load for the full time, with Done after it or without
 *   X      Stop during the load
 *   U      only unload
 * Each number is what the page has to suggest after the step. */
/* Resume waits for somebody to say what a change has loaded. It opens the
 * question that was left without an answer, as often as it takes. */
static void check_resume_question(void)
{
    static const char abs_guid[] = "60636bb4-518f-42e7-8237-fe77b194ebe0";
    static const char pla_guid[] = DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID;
    printer_state_t before = observed;
    unsigned sent = material_requests;
    observed.connected = observed.is_paused = true;
    observed.nozzle_temp_set = 0;
    observed.bed_temp_set = 60;
    observed.plate_id = 7;
    observed.change_target = 210;
    observed.manual_state = DENEB_MANUAL_NONE;
    strcpy(observed.current_req, "Paused");
    resume_result = DENEB_COMMAND_MATERIAL;
    for (int visit = 0; visit < 3; ++visit) {
        /* Twice the selected material, then one selected after another */
        settings_hold(visit < 2 ? pla_guid : abs_guid, pla_guid);
        assert(print_controls_read(&observed).enabled[PRINT_RESUME]);
        print_controls_request(PRINT_RESUME);
        assert(!strcmp(screen_mgr_current_name(), screen_material_workflow.name));
        look_up_again();
        assert(asks_for("Generic PLA") == (visit < 2));
        assert(!find_label(lv_screen_active(), locale_get("material.loaded_check")) == (visit != 2));
        if (visit) {
            click(locale_get("material.done"));
            assert(!*nozzle_guid && find_label(lv_screen_active(), locale_get("material.loaded")));
            look_up_again();
            assert(find_label(lv_screen_active(), locale_get("material.loaded")));
        }
        click(LV_SYMBOL_LEFT);
        assert(screen_mgr_depth() == 1);
    }
    /* From the menu the same page begins a new change. Nothing is loaded yet. */
    screen_mgr_push(&screen_material_workflow);
    look_up_again();
    assert(!find_label(lv_screen_active(), locale_get("material.loaded_check")));
    click(LV_SYMBOL_LEFT);
    assert(material_requests == sent);
    resume_result = -1;
    observed = before;
}

/* The touchscreen has just started, and a print waits with an open change. */
static void open_change(deneb_manual_state_t state, deneb_material_phase_t phase, int target)
{
    observed.is_paused = true;
    observed.manual_id++;
    observed.manual_state = state;
    observed.material_phase = phase;
    observed.nozzle_temp_set = observed.nozzle_temp_cur = (float)target;
    screen_mgr_push(&screen_material_workflow);
    look_up_again();
}

static void end_move(void)
{
    observed.manual_state = DENEB_MANUAL_COMPLETE;
    observed.material_phase = DENEB_MATERIAL_PHASE_NONE;
    observed.nozzle_temp_set = 230;
    tick_count(1);
}

/* The page owns the hot nozzle, so leaving it turns the nozzle off. */
static void leave_hot(void)
{
    observed.nozzle_temp_cur = 230;
    tick_count(1);
    observed.material_sample_ms = lv_tick_get();
    tick_count(1);
    assert(find_label(lv_screen_active(), locale_get("material.ready_to_move")));
    assert(lv_slider_get_value(material_slider()) == 230);
    look_up_again();
    assert(lv_slider_get_value(material_slider()) == 230);
    expect_move("set", 0, 230);
    click(LV_SYMBOL_LEFT);
    assert(!expected_count && screen_mgr_depth() == 1);
}

/* Nothing else could end a change that a restart of the touchscreen has left. */
static void check_change_taken_over(void)
{
    static const char pla_guid[] = DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID;
    printer_state_t before = observed;
    unsigned sent = material_requests, cancelled = cancel_requests;
    settings_hold(pla_guid, pla_guid);
    observed.connected = true;
    observed.bed_temp_set = 60;
    observed.plate_id = 7;
    observed.change_target = 210;
    strcpy(observed.current_req, "Paused");

    /* An unload: until it has settled, then left, and stopped. The status names
     * the same phase as for a load, but there is nothing to end with Done. */
    open_change(DENEB_MANUAL_RUNNING, DENEB_MATERIAL_PHASE_FEED, 230);
    assert(find_label(lv_screen_active(), locale_get("material.moving")));
    assert(lv_obj_has_state(visible_button(locale_get("material.load_short")), LV_STATE_DISABLED));
    end_move();
    assert(cancel_requests == cancelled && material_requests == sent);
    leave_hot();
    open_change(DENEB_MANUAL_RUNNING, DENEB_MATERIAL_PHASE_FEED, 230);
    click(LV_SYMBOL_LEFT);
    assert(cancel_requests == ++cancelled && screen_mgr_depth() == 1);
    open_change(DENEB_MANUAL_RUNNING, DENEB_MATERIAL_PHASE_FEED, 230);
    click(locale_get("material.stop"));
    assert(cancel_requests == ++cancelled);
    assert(find_label(lv_screen_active(), locale_get("material.cancelling")));
    observed.manual_state = DENEB_MANUAL_CANCELLED;
    observed.nozzle_temp_set = 0;
    tick_count(1);
    assert(!lv_obj_has_state(visible_button(locale_get("temp.set")), LV_STATE_DISABLED));
    click(LV_SYMBOL_LEFT);

    /* The way to the front, where the nozzle has no target yet */
    open_change(DENEB_MANUAL_RUNNING, DENEB_MATERIAL_PHASE_PARK, 0);
    assert(find_label(lv_screen_active(), locale_get("material.parking")));
    end_move();
    leave_hot();
    open_change(DENEB_MANUAL_RUNNING, DENEB_MATERIAL_PHASE_PARK, 0);
    observed.manual_state = DENEB_MANUAL_ERROR; /* it never got there, so Set can try again */
    tick_count(1);
    assert(find_label(lv_screen_active(), locale_get("material.heat_unconfirmed")));
    assert(!lv_obj_has_state(visible_button(locale_get("temp.set")), LV_STATE_DISABLED));
    click(LV_SYMBOL_LEFT);
    open_change(DENEB_MANUAL_RUNNING, DENEB_MATERIAL_PHASE_PARK, 0);
    click(LV_SYMBOL_LEFT);
    assert(cancel_requests == ++cancelled);

    /* A load turns the nozzle off at its end, and so does a cancelled move. */
    sent = material_requests;
    open_change(DENEB_MANUAL_RUNNING, DENEB_MATERIAL_PHASE_FEED, 230);
    end_load();
    assert(!lv_obj_has_state(visible_button(locale_get("temp.set")), LV_STATE_DISABLED));
    click(LV_SYMBOL_LEFT);
    open_change(DENEB_MANUAL_CANCELLING, DENEB_MATERIAL_PHASE_NONE, 230);
    click(LV_SYMBOL_LEFT);
    assert(material_requests == sent && cancel_requests == cancelled);

    /* The page was open before the first status, and the settings answer late. */
    observed.is_paused = false;
    observed.manual_state = DENEB_MANUAL_NONE;
    atomic_store(&hold_selection, true);
    screen_mgr_push(&screen_material_workflow);
    observed.is_paused = true;
    end_move();
    atomic_store(&hold_selection, false);
    finish_lookups();
    leave_hot();

    /* After Stop here, an older status does not bring the heat back. */
    open_change(DENEB_MANUAL_COMPLETE, DENEB_MATERIAL_PHASE_NONE, 230);
    expect_move("set", 0, 230);
    click(locale_get("material.stop"));
    tick_count(2);
    assert(lv_obj_has_state(visible_button(locale_get("material.stop")), LV_STATE_DISABLED));
    observed.nozzle_temp_set = 0;
    tick_count(1);
    observed.nozzle_temp_set = 230; /* a change that is new to this page */
    tick_count(1);
    leave_hot();
    observed = before;
}

static void check_material_orders(void)
{
    static const struct {
        const char *name, *steps;
        int suggested[6];
    } orders[] = {
        {"reload the same, then select the next one", "aDlDg", {250, 250, 250, 210, 245}},
        {"select first, to a cooler one", "alDg", {250, 250, 210, 245}},
        {"select first, to a hotter one", "laDl", {210, 250, 250, 250}},
        {"select a cooler one after its load", "aDlg", {250, 250, 250, 250}},
        {"select a hotter one after its load", "lDagD", {210, 210, 250, 250, 245}},
        {"say that the cooler one is in the nozzle", "aDLg", {250, 250, 210, 245}},
        {"say that the hotter one is in the nozzle", "lDAg", {210, 210, 250, 250}},
        {"full time without Done, then another one", "alTgTD", {250, 250, 250, 250, 250, 245}},
        {"full time without Done, from a cooler one", "laTlD", {210, 250, 250, 250, 210}},
        {"full time, then Done", "altg", {250, 250, 210, 245}},
        {"Stop, then try again", "alXD", {250, 250, 250, 210}},
        {"Stop, then another one", "laXgD", {210, 250, 250, 250, 245}},
        {"only unload", "aUlUD", {250, 250, 250, 250, 210}},
        {"unload, then load the same", "aUDl", {250, 250, 250, 250}},
        {"unload, then a cooler one", "aUlD", {250, 250, 250, 210}},
        {"unload, then a hotter one", "lUaD", {210, 210, 250, 250}},
        {"select twice without a load", "algD", {250, 250, 250, 245}},
        {"take a mistaken selection back", "lalL", {210, 250, 250, 210}},
        {"take it back, then load again", "alaD", {250, 250, 250, 250}},
    };
    static const char *const types[] = {['a'] = "ABS", ['g'] = "PETG", ['l'] = "PLA"};
    /* First without leaving the Material menu. Then with a quarter of an hour
     * and all pages closed between the steps. Only the settings outlive the
     * pages, so that also stands for a restart. */
    for (unsigned i = 0; i < 2 * sizeof(orders) / sizeof(*orders); ++i) {
        const char *steps = orders[i / 2].steps;
        bool leave = i % 2;
        settings_hold(DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID, "");
        screen_mgr_push(&screen_material);
        for (int n = 0; steps[n]; ++n) {
            char step = steps[n], type = step | 0x20;
            if (type == 'a' || type == 'g' || type == 'l') {
                bool in_nozzle = step != type;
                /* The first step says what the printer starts with. */
                select_material(types[(unsigned char)type], in_nozzle || !n);
            } else {
                change_material(step, orders[i / 2].suggested[n - 1]);
            }
            observed.manual_state = DENEB_MANUAL_NONE;
            if (leave) {
                click(LV_SYMBOL_LEFT);
                assert(screen_mgr_depth() == 1);
                lv_tick_inc(15 * 60 * 1000);
                screen_mgr_push(&screen_material);
            }
            click(locale_get("material.load_change"));
            int expected = orders[i / 2].suggested[n], shown = proposal();
            if (shown != expected) {
                fprintf(stderr, "%s: %d instead of %d after \"%.*s\"\n",
                        orders[i / 2].name, shown, expected, n + 1, steps);
                abort();
            }
            click(LV_SYMBOL_LEFT);
        }
        click(LV_SYMBOL_LEFT);
    }
}

/* A job from Cura or the Web UI waits because nobody has confirmed its
 * material. The person changes the filament first and starts it after that. */
static void check_change_before_start(void)
{
    static const char abs_guid[] = "60636bb4-518f-42e7-8237-fe77b194ebe0";
    static const char change[] =
        "{\"type_of_change\":\"material_change\",\"index\":0,\"origin_id\":\"\",\"origin_name\":\"Unknown\","
        "\"target_id\":\"" DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID "\",\"target_name\":\"Generic PLA\"}";
    unsigned started = starts, stopped = aborts;
    allow_start = true;

    settings_hold(DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID, abs_guid);
    queue_fixture(6, change, NULL);
    assert(print_conflict_has_pending());
    screen_mgr_push(&screen_print_conflict);
    check_row("Material", "Unknown", "Generic PLA");
    click(locale_get("material.change"));
    assert(!strcmp(screen_mgr_current_name(), screen_material.name) && screen_mgr_depth() == 2);
    assert(!print_conflict_has_pending());
    change_material('D', 250);
    assert(!print_conflict_has_pending() && deneb_pending_job_file_has_conflict_default());
    click(LV_SYMBOL_LEFT);
    assert(screen_mgr_depth() == 1 && starts == started && print_conflict_has_pending());
    screen_mgr_push(&screen_print_conflict);
    check_row("Material", "Generic PLA", "Generic PLA");
    assert(!find_label(lv_screen_active(), locale_get("print_conflict.check_loaded")));
    click(locale_get("print_conflict.continue"));
    assert(starts == started + 1 && aborts == stopped && !print_conflict_has_pending());

    /* The same job arrives while the nozzle is hot for a change. */
    settings_hold(DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID, abs_guid);
    screen_mgr_push(&screen_material);
    click(locale_get("material.load_change"));
    heat_nozzle(250);
    queue_fixture(7, change, NULL);
    assert(print_conflict_has_pending());
    screen_mgr_push(&screen_print_conflict);
    click(locale_get("material.change"));
    assert(!strcmp(screen_mgr_current_name(), screen_material_workflow.name) && screen_mgr_depth() == 3);
    assert(!print_conflict_has_pending());
    assert(find_label(lv_screen_active(), locale_get("material.ready_to_move")));
    expect_move("set", 0, 250);
    click(LV_SYMBOL_LEFT); /* also ends the heating */
    assert(!expected_count && !print_conflict_has_pending());
    observed.nozzle_temp_set = 0;
    observed.current_req[0] = 0;
    click(LV_SYMBOL_LEFT);
    assert(print_conflict_has_pending());
    /* Nothing was loaded, so the question is the same. */
    screen_mgr_push(&screen_print_conflict);
    check_row("Material", "Unknown", "Generic PLA");
    assert(find_label(lv_screen_active(), locale_get("print_conflict.check_loaded")));
    /* A job that ended meanwhile offers nothing but Close. */
    queue_fixture(8, change, NULL);
    click(locale_get("print_conflict.cancel"));
    assert(aborts == stopped && lv_obj_has_state(visible_button(locale_get("material.change")), LV_STATE_DISABLED));
    click(locale_get("print_conflict.close"));
    assert(deneb_pending_job_file_clear_default() == 0 && !print_conflict_has_pending());

    /* Settings that answer late hold up nothing, and an answer from before
     * the change is not shown after it. */
    settings_hold(DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID, "");
    queue_fixture(8, change, NULL);
    unsigned reads = atomic_load(&selections);
    atomic_store(&hold_selection, true);
    screen_mgr_push(&screen_print_conflict);
    while (atomic_load(&selections) == reads)
        pump_timers();
    pump_timers();
    check_row("Material", "Unknown", "Generic PLA");
    assert(find_label(lv_screen_active(), locale_get("print_conflict.check_loaded")));
    click(locale_get("material.change"));
    assert(!strcmp(screen_mgr_current_name(), screen_material.name));
    settings_hold(abs_guid, "");
    click(LV_SYMBOL_LEFT);
    assert(print_conflict_has_pending());
    screen_mgr_push(&screen_print_conflict);
    for (int i = 0; i < 5; ++i)
        pump_timers();
    check_row("Material", "Unknown", "Generic PLA");
    atomic_store(&hold_selection, false);
    check_row("Material", "Generic ABS", "Generic PLA");
    assert(!find_label(lv_screen_active(), locale_get("print_conflict.check_loaded")));
    assert(atomic_load(&selections) == reads + 2);
    screen_mgr_pop();
    assert(deneb_pending_job_file_clear_default() == 0);

    /* A later visit of the Material menu does not hold back a new job. */
    screen_mgr_push(&screen_material);
    queue_fixture(9, change, NULL);
    assert(print_conflict_has_pending());
    assert(deneb_pending_job_file_clear_default() == 0);
    click(LV_SYMBOL_LEFT);
    assert(screen_mgr_depth() == 1);
    starts = started;
    allow_start = false;
    *confirmed_guid = '\0';
}

/* While the settings cannot be saved, the material would still count as
 * loaded. So the steps do not open, and the person can try again. */
static void check_unload_without_save(void)
{
    settings_hold(DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID, "");
    screen_mgr_push(&screen_material);
    click(locale_get("material.load_change"));
    heat_nozzle(210);
    unsigned sent = material_requests;
    static const struct { int result; const char *text; } failures[] = {
        {-1, "settings.save_failed"}, {DENEB_SAVE_UNCONFIRMED, "settings.save_unconfirmed"}
    };
    for (unsigned i = 0; i < 2; ++i) {
        nozzle_save_result = failures[i].result;
        for (int load = 0; load < 2; ++load) {
            click(locale_get(load ? "material.load_short" : "material.unload_short"));
            assert(material_requests == sent && !*nozzle_guid);
            assert(find_label(lv_screen_active(), locale_get(failures[i].text)));
            tick_count(1);
            assert(find_label(lv_screen_active(), locale_get(failures[i].text)));
            assert(lv_obj_is_visible(material_slider()));
        }
    }
    nozzle_save_result = 0;
    show_steps(false);
    assert(find_label(lv_screen_active(), locale_get("material.ready_to_move")));
    expect_move("unload", 210, 210);
    click(locale_get("material.unload_short"));
    assert(material_requests == sent + 1 && *nozzle_guid);
    observed.manual_state = DENEB_MANUAL_COMPLETE;
    tick_count(1);
    assert(find_label(lv_screen_active(), locale_get("material.replace")));
    expect_move("set", 0, 210);
    click(LV_SYMBOL_LEFT);
    observed.nozzle_temp_set = 0;
    observed.current_req[0] = 0;
    click(LV_SYMBOL_LEFT);
    assert(!expected_count && screen_mgr_depth() == 1);
}

int main(int argc, char **argv)
{
    bool measure_only = argc == 3 && strcmp(argv[2], "--measure") == 0;
    assert((argc == 2 || measure_only) && chdir(argv[1]) == 0);
    static uint16_t draw_buffer[320 * 40];
    lv_init();
    deneb_fonts_init();
    lv_display_t *display = lv_display_create(320, 240);
    assert(display && locale_init("en") == 0);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, draw_buffer, NULL, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_frame);
    screen_mgr_init();
    screen_mgr_push(&root_screen);
    assert(root_refreshes == 1);
    lv_tick_inc(250);
    lv_timer_handler();
    assert(root_refreshes == 2);

    observed.connected = true;
    observed.time_left = 23;
    screen_mgr_push(&reading_screen);
    unsigned reads_on_reveal = state_reads;
    lv_tick_inc(250);
    lv_timer_handler();
    assert(state_reads == reads_on_reveal);
    lv_tick_inc(250);
    lv_timer_handler();
    assert(state_reads == reads_on_reveal + 1 && root_refreshes == 2);
    unsigned visible = tick_count(8);
    assert(find_label(lv_screen_active(), "23 seconds"));

    screen_mgr_push(&screen_material);
    observed.time_left = 24;
    unsigned covered = tick_count(8);
    observed.time_left = 25;
    click(LV_SYMBOL_LEFT);
    bool immediate = find_label(lv_screen_active(), "25 seconds") != NULL;
    if (!measure_only) {
        assert(visible == 8 && covered == 0 && immediate);
        assert(tick_count(1) == 1);
    }

    screen_mgr_push(&screen_language);
    unsigned before = state_reads;
    click(locale_get("language.nl"));
    unsigned rebuild = state_reads - before;
    assert(saved_languages == 1 && strcmp(locale_current(), "nl") == 0);
    observed.time_left = 26;
    unsigned rebuilt_covered = tick_count(8);
    observed.time_left = 27;
    click(LV_SYMBOL_LEFT);
    bool rebuilt_immediate = find_label(lv_screen_active(), "27 seconds") != NULL;
    if (!measure_only) {
        assert(rebuild == 0 && rebuilt_covered == 0 && rebuilt_immediate);
        assert(find_label(lv_screen_active(), locale_get(reading_screen.name)));
        assert(tick_count(1) == 1);
    }
    printf("State reads in 4 simulated seconds: visible=%u covered=%u rebuilt_covered=%u; "
           "rebuild_reads=%u immediate=%d rebuilt_immediate=%d\n",
           visible, covered, rebuilt_covered, rebuild, immediate, rebuilt_immediate);

    screen_mgr_pop();
    card = DENEB_SD_CHANGED;
    card_token = 123;
    compatible = false;
    screen_mgr_push(&screen_print);
    assert(!find_label(lv_screen_active(), locale_get("storage.use")));
    assert(find_label(lv_screen_active(), locale_get("storage.reformat")));
    compatible = true;
    click(locale_get("admin.format"));
    assert(warnings == 1 && !card_accepts);
    click(locale_get("admin.format"));
    assert(warnings == 2 && !card_accepts);
    assert(!card_accepts);
    lv_obj_t *use = visible_button(locale_get("storage.use"));
    lv_obj_update_layout(use);
    lv_obj_t *row = lv_obj_get_parent(use);
    lv_obj_t *format = visible_button(locale_get("admin.format"));
    assert(lv_obj_get_y2(row) < lv_obj_get_content_height(lv_obj_get_parent(row)));
    assert(lv_obj_get_y2(use) <= lv_obj_get_content_height(row));
    assert(lv_obj_get_y2(format) <= lv_obj_get_content_height(row));
    assert(lv_obj_get_x2(format) < lv_obj_get_x(use));
    assert(lv_obj_get_width(lv_obj_get_child(format, 0)) <= lv_obj_get_width(format));
    card_token++;
    click(locale_get("storage.use"));
    assert(card_accepts == 1 && card == DENEB_SD_CHANGED);
    assert(find_label(lv_screen_active(), locale_get("storage.failed")));
    assert(!find_label(lv_screen_active(), locale_get("admin.format")));
    assert(!find_label(lv_screen_active(), locale_get("storage.use")));
    click(LV_SYMBOL_REFRESH);
    click(locale_get("storage.use"));
    assert(card_accepts == 2 && card == DENEB_SD_READY);
    assert(!find_label(lv_screen_active(), locale_get("storage.use")));

    display_thread = pthread_self();
    observed.nozzle_temp_cur = 100.0f;
    screen_mgr_push(&screen_material);

    /* A read may outlive its page. Pending Set cannot heat, even if a
     * click is delivered directly. An operator edit beats a late result. */
    settings_hold("60636bb4-518f-42e7-8237-fe77b194ebe0", "");
    atomic_store(&hold_selection, true);
    click(locale_get("material.move"));
    while (!atomic_load(&selections))
        usleep(1000);
    lv_obj_t *set = visible_button(locale_get("temp.set"));
    assert(lv_obj_has_state(set, LV_STATE_DISABLED));
    lv_obj_send_event(set, LV_EVENT_CLICKED, NULL);
    lv_obj_t *manual = material_slider();
    lv_slider_set_value(manual, 205, LV_ANIM_OFF);
    lv_obj_send_event(manual, LV_EVENT_VALUE_CHANGED, NULL);
    tick_count(1);
    expect_proposal(205);
    click(LV_SYMBOL_LEFT);
    settings_hold("1CBFAEB3-1906-4B26-B2E7-6F777A8C197A", "");
    click(locale_get("material.load_change"));
    atomic_store(&hold_selection, false);
    expect_proposal(245);
    assert(atomic_load(&selections) == 2 && !material_requests);
    observed.nozzle_temp_cur = 245.0f;
    assert(lv_obj_has_state(visible_button(locale_get("material.load_short")), LV_STATE_DISABLED));
    click(locale_get("temp.set"));
    head_in_front(245);
    tick_count(1);
    assert(strcmp(screen_mgr_current_name(), screen_material_workflow.name) == 0);
    lv_obj_t *load = visible_button(locale_get("material.load_short"));
    /* Residual heat and the commanded setpoint alone cannot confirm a probe. */
    assert(lv_obj_has_state(load, LV_STATE_DISABLED));
    assert(lv_obj_has_state(visible_button(locale_get("material.unload_short")), LV_STATE_DISABLED));
    assert(!lv_obj_has_state(visible_button(locale_get("material.stop")), LV_STATE_DISABLED));
    assert(find_label(lv_screen_active(), locale_get("status.wait")));
    observed.material_sample_ms = lv_tick_get();
    tick_count(1);
    show_steps(false);
    click(locale_get("material.unload_short"));
    assert(lv_obj_has_state(load, LV_STATE_DISABLED));
    screen_mgr_push(&screen_language);
    observed.manual_state = DENEB_MANUAL_COMPLETE;
    lv_tick_inc(DENEB_STATUS_STALE_MS);
    tick_count(1);
    assert(lv_obj_has_state(load, LV_STATE_DISABLED));
    observed.material_sample_ms = lv_tick_get();
    tick_count(1);
    assert(!lv_obj_has_state(load, LV_STATE_DISABLED));
    click(LV_SYMBOL_LEFT);

    show_steps(true);
    click(locale_get("material.load_short"));
    click(locale_get("material.stop"));
    assert(cancel_requests == 1 && lv_obj_has_state(load, LV_STATE_DISABLED));
    screen_mgr_push(&screen_language);
    observed.manual_state = DENEB_MANUAL_CANCELLED;
    observed.nozzle_temp_cur = 100.0f;
    observed.nozzle_temp_set = 0;
    observed.material_sample_ms = 0;
    observed.current_req[0] = 0;
    tick_count(1);
    click(LV_SYMBOL_LEFT);
    assert(find_label(lv_screen_active(), locale_get("material.set_target")));
    assert(cancel_requests == 1);
    click(LV_SYMBOL_LEFT);

    /* The short-move page shares the heater and operation guards. */
    settings_hold("98c05714-bf4e-4455-ba27-57d74fe331e4", "");
    click(locale_get("material.move"));
    expect_proposal(260);
    assert(material_requests == 3);
    manual = material_slider();
    lv_slider_set_value(manual, 230, LV_ANIM_OFF);
    lv_obj_send_event(manual, LV_EVENT_VALUE_CHANGED, NULL);
    expect_proposal(230);
    observed.nozzle_temp_cur = 230.0f;
    lv_obj_t *feed = visible_button(locale_get("material.feed"));
    lv_obj_t *retract = visible_button(locale_get("material.retract"));
    assert(lv_obj_has_state(feed, LV_STATE_DISABLED));
    click(locale_get("temp.set"));
    head_in_front(230);
    tick_count(1);
    assert(lv_obj_has_state(retract, LV_STATE_DISABLED));
    observed.material_sample_ms = lv_tick_get();
    tick_count(1);
    click(locale_get("material.feed"));
    assert(lv_obj_has_state(feed, LV_STATE_DISABLED));
    assert(lv_obj_has_state(retract, LV_STATE_DISABLED));
    observed.manual_state = DENEB_MANUAL_COMPLETE;
    observed.material_sample_ms = lv_tick_get();
    tick_count(1);
    assert(find_label(lv_screen_active(), locale_get("material.step_ready")));
    click(locale_get("material.retract"));
    observed.manual_state = DENEB_MANUAL_COMPLETE;
    tick_count(1);
    click(LV_SYMBOL_LEFT);
    assert(material_requests == 7); /* Includes exit cooldown. */
    observed.nozzle_temp_set = 0;
    observed.material_sample_ms = 0;
    observed.current_req[0] = 0;
    /* A stalled settings read must eventually leave the original
     * manual target available. It cannot heat or revise the fallback. */
    atomic_store(&hold_selection, true);
    click(locale_get("material.move"));
    while (atomic_load(&selections) < 4)
        usleep(1000);
    tick_count(3);
    expect_proposal(210);
    atomic_store(&hold_selection, false);
    tick_count(1);
    expect_proposal(210);
    assert(material_requests == 7);
    click(LV_SYMBOL_LEFT);

    /* An imported material has its own temperature, within what this page can
     * heat to. While Cura saves a profile, the card is only briefly in use. */
    static const char pla[] = DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID;
    static const char abs_guid[] = "60636bb4-518f-42e7-8237-fe77b194ebe0";
    static const struct {
        const char *selected, *in_nozzle;
        int temp, busy, reads, shown;
    } imported[] = {
        {imported_guid, "", 240, 0, 1, 240}, {imported_guid, "", 285, 0, 1, DENEB_GCODE_MAX_NOZZLE_TEMP_C},
        {imported_guid, "", 150, 0, 1, DENEB_PRINT_MATERIAL_MIN_MOVE_TEMP_C},
        {imported_guid, "", 240, 2, 3, 240}, {imported_guid, "", 240, 9, 5, 210},
        /* It can also be the one that is still in the nozzle. */
        {pla, imported_guid, 240, 0, 1, 240}, {pla, imported_guid, 200, 0, 1, 210},
        {pla, imported_guid, 240, 2, 3, 240}, {pla, imported_guid, 240, 9, 5, 210},
        {imported_guid, abs_guid, 240, 0, 1, 250},
    };
    for (size_t i = 0; i < sizeof(imported) / sizeof(imported[0]); ++i) {
        settings_hold(imported[i].selected, imported[i].in_nozzle);
        imported_temp = imported[i].temp;
        atomic_store(&card_busy, imported[i].busy);
        atomic_store(&card_reads, 0);
        click(locale_get("material.load_change"));
        expect_proposal(imported[i].shown);
        assert(atomic_load(&card_reads) == imported[i].reads && material_requests == 7);
        assert(!find_label(lv_screen_active(), locale_get("material.old_hotter")) ==
               (imported[i].in_nozzle == NULL || !*imported[i].in_nozzle || imported[i].shown == 210));
        click(LV_SYMBOL_LEFT);
    }

    /* Neither a missing selection, a free-form type nor an imported
     * identity with no stored temperature can pick a built-in preset. */
    const char *unknown[] = {"", "PETG", "11111111-0000-0000-0000-000000000001"};
    for (size_t i = 0; i < sizeof(unknown) / sizeof(unknown[0]); ++i) {
        settings_hold(unknown[i], "");
        click(locale_get("material.load_change"));
        expect_proposal(210);
        assert(material_requests == 7);
        if (i + 1 < sizeof(unknown) / sizeof(unknown[0]))
            click(LV_SYMBOL_LEFT);
    }
    observed.nozzle_temp_cur = 210.0f;
    assert(lv_obj_has_state(visible_button(locale_get("material.load_short")), LV_STATE_DISABLED));
    click(locale_get("temp.set"));
    head_in_front(210);
    tick_count(1);
    observed.material_sample_ms = lv_tick_get();
    tick_count(1);
    load = visible_button(locale_get("material.load_short"));
    show_steps(true);
    click(locale_get("material.load_short"));
    screen_mgr_push(&screen_language);
    lv_tick_inc(DENEB_MANUAL_TIMEOUT_MS + 9500U);
    lv_timer_handler();
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(load, 0)), locale_get("material.done")));
    tick_count(1);
    assert(lv_obj_has_state(load, LV_STATE_DISABLED));
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(load, 0)), locale_get("material.load_short")));
    click(LV_SYMBOL_LEFT);
    assert(find_label(lv_screen_active(), locale_get("material.move_unconfirmed")));
    assert(cancel_requests == 1);
    puts("Covered Material workflow: completion, timeout and cancellation verified");

    screen_mgr_pop();
    screen_mgr_pop();
    screen_mgr_pop();
    assert(screen_mgr_depth() == 1);
    assert(material_requests == 10);
    check_material_change();
    check_material_orders();
    check_resume_question();
    check_change_taken_over();
    assert(locale_set("en") == 0);
    check_change_before_start();
    check_unload_without_save();
    test_print_conflict();
    check_temperature_readings();
    const char *const languages[] = {"de", "fr", "nl", "zh-Hans", "en-pirate", "en-1337", "en"};
    for (size_t i = 0; i < sizeof(languages) / sizeof(*languages); ++i) {
        assert(!locale_set(languages[i]));
        check_temperature_actions();
    }
    check_diagnostics_usb_export();
    check_stale_mount();
    check_print_mount_on_close();
    lv_display_delete(display);
    locale_deinit();
    lv_deinit();
    return 0;
}
