/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Network print configuration conflict prompt.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "ui_theme.h"
#include "lvgl.h"
#include "backend_comm.h"
#include "command_format.h"
#include "pending_job_dispatch.h"
#include "print_conflict_card.h"
#include "print_profile.h"
#include "print_state_rules.h"

#include <pthread.h>
#include <stdatomic.h>
#include <string.h>

extern const screen_ops_t screen_material;

static deneb_pending_job_file_t shown;
static lv_obj_t *status_label;
static lv_obj_t *loaded_label;
static lv_obj_t *cancel_label;
static lv_obj_t *material_button;
static lv_obj_t *continue_button;
static bool expired;
static bool unsettled; /* the page tells what became of the person's own answer */
static bool changing_material; /* the person left this page for that */
static lv_timer_t *lookup_timer;
static bool lookup_due;
static atomic_bool looking_up;
static char confirmed_name[sizeof(((deneb_pending_change_t *)0)->loaded)];

/* The worker owns confirmed_name until looking_up is false again. */
static void *look_up_confirmed(void *unused)
{
    (void)unused;
    deneb_print_profile_materials_t now;
    deneb_print_profile_read_materials(&now);
    (void)deneb_print_profile_material_full_name(now.confirmed, confirmed_name, sizeof(confirmed_name));
    atomic_store(&looking_up, false);
    return NULL;
}

/* Together as wide as the card. NAME_WIDTH takes the longest color names. */
enum { KEY_WIDTH = 56, NAME_WIDTH = 113 };

/* The name of a material can end in the only word that differs, its color.
 * Show it whole on two lines, and move only a longer one. */
static void show_name(lv_obj_t *label, const char *name)
{
    const char *text = *name ? name : locale_get("material.current_unknown");
    lv_point_t size;
    lv_text_get_size(&size, text, &deneb_font_12, 0, 0, NAME_WIDTH, LV_TEXT_FLAG_NONE);
    lv_label_set_long_mode(label, size.y <= 2 * lv_font_get_line_height(&deneb_font_12) ?
                                  LV_LABEL_LONG_MODE_WRAP : LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    lv_label_set_text(label, text);
}

/* The job only knows what was loaded when it arrived. Settings that take
 * long to read hold up neither this page nor the material change below it:
 * until the answer, the installed material is unknown. */
static void poll_confirmed(lv_timer_t *timer)
{
    if (atomic_load(&looking_up))
        return;
    if (lookup_due) {
        /* An answer for an earlier page can be old by now. Ask again. */
        pthread_t worker;
        lookup_due = false;
        atomic_store(&looking_up, true);
        if (!pthread_create(&worker, NULL, look_up_confirmed, NULL)) {
            pthread_detach(worker);
            return;
        }
        atomic_store(&looking_up, false);
        confirmed_name[0] = '\0';
    }
    lookup_timer = NULL;
    lv_timer_delete(timer);
    if (!confirmed_name[0])
        return;
    show_name(loaded_label, confirmed_name);
    if (!strcmp(lv_label_get_text(status_label), locale_get("print_conflict.check_loaded")))
        lv_label_set_text(status_label, "");
}

/* The record of a started job can outlive the start when it could not be
 * cleared. The print service names the job that it prints. */
static bool load_waiting(deneb_pending_job_file_t *job)
{
    const printer_state_t *s = backend_get_state();
    return deneb_pending_job_file_load_conflict_default(job) == 0 &&
           !(s && backend_has_active_print_context() &&
             deneb_print_is_job_uuid(job->uuid) && !strcmp(s->uuid, job->uuid));
}

int print_conflict_has_pending(void)
{
    deneb_pending_job_file_t job;

    /* The job waits until the person leaves the Material pages. */
    if (changing_material && screen_mgr_contains(&screen_material))
        return 0;
    changing_material = false;
    return deneb_pending_job_file_has_conflict_default() && load_waiting(&job);
}

/* Cura, the Web or Digital Factory can answer first, and a new upload can take
 * the place of this job. The page must not cover the print then. It stays
 * only to tell that the person's own answer is not settled. */
bool print_conflict_close_if_answered(void)
{
    deneb_pending_job_file_t job;
    if (!continue_button || unsettled ||
        (load_waiting(&job) && deneb_pending_job_file_matches(&job, &shown)))
        return false;
    screen_mgr_pop();
    return true;
}

static void material_cb(lv_event_t *e)
{
    (void)e;
    changing_material = true;
    /* The job can arrive during a filament change. That page is still open
     * below this one then, and it alone can end its heating. */
    if (screen_mgr_contains(&screen_material))
        screen_mgr_pop();
    else
        screen_mgr_replace(&screen_material);
}

static void expire_prompt(void)
{
    expired = true;
    if (material_button)
        lv_obj_add_state(material_button, LV_STATE_DISABLED);
    lv_obj_add_state(continue_button, LV_STATE_DISABLED);
    lv_label_set_text(cancel_label, locale_get("print_conflict.close"));
    lv_label_set_text(status_label, locale_get("print_conflict.expired"));
}

static void decision_cb(lv_event_t *e)
{
    if (expired) {
        screen_mgr_pop();
        return;
    }

    const char *instruction = lv_event_get_user_data(e);
    if (shown.invalid_changes && strcmp(instruction, DENEB_COMMAND_VERB_ABORT) != 0)
        return;
    int rc = backend_send_pending_instruction(&shown, instruction);
    if (rc == 0)
        screen_mgr_pop();
    else if (rc == DENEB_PENDING_CONFLICT_CLEANUP_FAILED || rc == DENEB_COMMAND_UNCONFIRMED) {
        expire_prompt();
        unsettled = true;
        lv_label_set_text(status_label, locale_get(rc == DENEB_COMMAND_UNCONFIRMED ?
            "print_conflict.unconfirmed" : "print_conflict.cleanup_failed"));
    } else if (rc == DENEB_PENDING_CONFLICT_STALE)
        expire_prompt();
    else
        lv_label_set_text(status_label, locale_get("print_conflict.action_failed"));
}

static lv_obj_t *cell(lv_obj_t *parent, int width, const char *text, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_width(label, width);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_obj_set_style_text_font(label, &deneb_font_12, 0);
    lv_label_set_text(label, text);
    return label;
}

static lv_obj_t *row(lv_obj_t *card, int height)
{
    lv_obj_t *line = ui_create_transparent_box(card, KEY_WIDTH + 2 * NAME_WIDTH, height);
    lv_obj_set_style_pad_gap(line, 0, 0);
    lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(line, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return line;
}

static lv_obj_t *show_change(lv_obj_t *card, const char *key, int height,
                             const deneb_pending_change_t *change)
{
    if (!change->required)
        return NULL;

    lv_obj_t *line = row(card, height);
    lv_obj_set_style_bg_color(line, lv_color_hex(UI_COLOR_CARD_ALT), 0);
    lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
    cell(line, KEY_WIDTH, locale_get(key), UI_COLOR_TEXT_DIM);
    lv_obj_t *loaded = cell(line, NAME_WIDTH, "", UI_COLOR_TEXT);
    show_name(loaded, change->loaded);
    show_name(cell(line, NAME_WIDTH, "", UI_COLOR_WARN), change->target);
    return loaded;
}

lv_obj_t *print_conflict_card(lv_obj_t *screen, const char *name,
                              const deneb_pending_change_t *material,
                              const deneb_pending_change_t *nozzle,
                              lv_obj_t **status, lv_obj_t **loaded)
{
    lv_obj_set_flex_flow(screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(screen, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *card = ui_create_card(screen, 304, 192, 10);
    lv_obj_set_style_border_color(card, lv_color_hex(UI_COLOR_WARN), 0);
    lv_obj_set_style_pad_gap(card, 0, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    cell(card, 280, name, UI_COLOR_TEXT);
    lv_obj_t *heading = row(card, 20);
    cell(heading, KEY_WIDTH, LV_SYMBOL_WARNING, UI_COLOR_WARN);
    cell(heading, NAME_WIDTH, locale_get("print_conflict.loaded"), UI_COLOR_TEXT_DIM);
    cell(heading, NAME_WIDTH, locale_get("print_conflict.required"), UI_COLOR_WARN);
    lv_obj_t *installed = show_change(card, "menu.material", 34, material);
    if (loaded)
        *loaded = installed;
    show_change(card, "status.nozzle", 24, nozzle);

    *status = cell(card, 280, "", UI_COLOR_WARN);
    /* Continue also confirms a selected material that nobody has loaded yet
     * as far as the printer knows. */
    if (material->required && !material->loaded[0]) {
        lv_label_set_long_mode(*status, LV_LABEL_LONG_MODE_WRAP);
        lv_label_set_text(*status, locale_get("print_conflict.check_loaded"));
    }
    return row(card, 38);
}

/* Three buttons share the row when the material can be changed first. */
static lv_obj_t *action_button(lv_obj_t *actions, int width, const char *key,
                               ui_btn_variant_t variant, lv_event_cb_t cb, void *data,
                               lv_obj_t **label_out)
{
    lv_obj_t *label;
    lv_obj_t *button = ui_create_btn(actions, width, 38, locale_get(key), &deneb_font_12,
                                     variant, cb, data, &label);
    lv_obj_set_style_pad_hor(button, 2, 0);
    lv_obj_set_width(label, width - 6);
    lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    if (label_out)
        *label_out = label;
    return button;
}

static lv_obj_t *render_prompt(const deneb_pending_job_conflict_prompt_t *prompt)
{
    bool change = prompt->material.required && !prompt->invalid_changes;
    expired = unsettled = false;

    lv_obj_t *screen = ui_create_screen(8, 0, false);
    lv_obj_t *actions = print_conflict_card(screen, prompt->job_name, &prompt->material,
                                            &prompt->nozzle, &status_label, &loaded_label);
    action_button(actions, change ? 84 : 132, "print_conflict.cancel", UI_BTN_DEFAULT,
                  decision_cb, DENEB_COMMAND_VERB_ABORT, &cancel_label);
    material_button = !change ? NULL :
        action_button(actions, 94, "material.change", UI_BTN_DEFAULT, material_cb, NULL, NULL);
    continue_button = action_button(actions, change ? 94 : 140, "print_conflict.continue",
                                    UI_BTN_PRIMARY, decision_cb, DENEB_PRINT_REQ_PREPARE, NULL);
    if (!prompt->has_conflict)
        expire_prompt();
    else if (prompt->invalid_changes) {
        lv_obj_add_state(continue_button, LV_STATE_DISABLED);
        lv_label_set_text(status_label, locale_get("print_conflict.invalid"));
    }
    return screen;
}

static lv_obj_t *conflict_create(void)
{
    deneb_pending_job_conflict_prompt_t prompt;
    deneb_pending_job_file_load_default(&shown);
    deneb_pending_job_file_conflict_prompt(&shown, &prompt);
    lookup_due = prompt.material.required && !prompt.invalid_changes;
    if (lookup_due)
        prompt.material.loaded[0] = '\0';
    lv_obj_t *screen = render_prompt(&prompt);
    if (lookup_due && (lookup_timer = lv_timer_create(poll_confirmed, 50, NULL)))
        poll_confirmed(lookup_timer);
    return screen;
}

static void conflict_destroy(void)
{
    if (lookup_timer)
        lv_timer_delete(lookup_timer);
    lookup_timer = NULL;
    loaded_label = NULL;
    status_label = NULL;
    cancel_label = NULL;
    material_button = NULL;
    continue_button = NULL;
    expired = unsettled = false;
    deneb_pending_job_file_init(&shown);
}

const screen_ops_t screen_print_conflict = {
    .name = "print_conflict.title",
    .create = conflict_create,
    .destroy = conflict_destroy,
    .show_back = false,
};

#ifdef BACKEND_COMM_STUB
/* Keep real queued filenames out of the public screenshot catalog. */
static lv_obj_t *example_create(void)
{
    shown = (deneb_pending_job_file_t){
        .name = "Bracket.gcode",
        .material = { .loaded = "Ultimaker PLA Black", .target = "Generic PETG", .required = 1 },
        .nozzle = { .loaded = "0.4 mm", .target = "0.6 mm", .required = 1 },
    };
    deneb_pending_job_conflict_prompt_t prompt;
    deneb_pending_job_file_conflict_prompt(&shown, &prompt);
    return render_prompt(&prompt);
}

const screen_ops_t screen_print_conflict_example = {
    .name = "print_conflict.title",
    .create = example_create,
    .destroy = conflict_destroy,
};
#endif
