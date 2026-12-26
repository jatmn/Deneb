/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Material screen - load/change workflow. LVGL v9.
 * Stock-driver command details are owned by common/print helpers.
 */

#include "screen_mgr.h"
#include "locale.h"
#include "backend_comm.h"
#include "gcode_command.h"
#include "command_format.h"
#include "material_workflow.h"
#include "print_profile.h"
#include "print_state_rules.h"
#include "settings_store.h"
#include "ui_theme.h"
#include "preview_menu.h"
#include "lvgl.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static lv_obj_t *material_screen = NULL;
extern const screen_ops_t screen_set_material;
#ifndef DENEB_RAM_PREVIEW
static const screen_ops_t screen_material_move;
static bool single_step;
static lv_obj_t *workflow_screen = NULL;
static lv_obj_t *workflow_status_label = NULL;
static lv_obj_t *workflow_name_label; /* the profile that Done would confirm */
static lv_obj_t *workflow_temp_label = NULL;
static lv_obj_t *workflow_target_label = NULL;
static lv_obj_t *workflow_slider = NULL;
static lv_obj_t *workflow_load_btn = NULL;
static lv_obj_t *workflow_unload_btn = NULL;
static lv_obj_t *workflow_stop_btn = NULL;
static lv_obj_t *workflow_set_btn;
static lv_obj_t *workflow_panel, *workflow_status_card;
static lv_obj_t *workflow_steps_card, *workflow_steps_label;
static lv_obj_t *workflow_back_btn, *workflow_load_label;
/* The move that waits until the person has done the steps by hand */
static deneb_material_workflow_op_t hand_steps;
static int workflow_finishing;
/* A load has ended, but nobody has said that the new material came out. */
static bool load_unconfirmed;
static int nozzle_save_error;
static int workflow_heat_unconfirmed;
static uint32_t workflow_heat_set_ms;
static uint64_t workflow_heat_off_id; /* already reported at the last Set */
static deneb_material_workflow_op_t last_move;
static lv_timer_t *workflow_timer = NULL;
static deneb_material_workflow_t workflow_state;
static uint64_t workflow_operation_id = 0;
static uint32_t workflow_operation_started;
static int workflow_cancelling = 0;
static int workflow_move_unconfirmed = 0;
static int workflow_stop_unconfirmed = 0;

extern const screen_ops_t screen_material_workflow;

/* Only the display thread owns the page. A single detached UCI reader
 * publishes a number and a name, never a widget or a command. */
#define LOADED_NAME_KEY "material.loaded_name"
enum {
    NOZZLE_HOLDS_OTHER = 1 << 10, NOZZLE_NEEDS_MORE = 1 << 11, PROFILE_TEMP_UNKNOWN = 1 << 12,
    PROFILE_TEMP_MASK = NOZZLE_HOLDS_OTHER - 1
};
static atomic_int profile_result;
/* The reader's, until it publishes the number. Empty if it is not known. */
static char read_name[DENEB_PRINT_PROFILE_FULL_NAME];
static char selected_name[DENEB_PRINT_PROFILE_FULL_NAME];
static bool nozzle_holds_other; /* material from before the last selection */
static int hotter_target;       /* chosen for that material, or zero */
static bool temp_unknown;       /* of the selected material or of that one */
static enum { PROFILE_DONE, PROFILE_START, PROFILE_WAIT } profile_state;
static uint32_t profile_started;
static bool proposal_open; /* the target still follows the lookup */
static bool print_seen;    /* can have settled what the nozzle holds */
static bool set_in_pause;  /* the heat of a paused print is this page's, until it is off */
static bool resume_waits;  /* for a person to confirm what a change has loaded */

/* What a built-in or imported material asks for, or 0. The card can be in use
 * for a moment, for example while Cura saves a profile. */
static int profile_temperature(const char *guid, int *retries)
{
    int target = deneb_print_profile_material_print_temp(guid);
    for (; target < 0 && *retries; --*retries) {
        nanosleep(&(struct timespec){.tv_nsec = 200 * 1000 * 1000}, NULL);
        target = deneb_print_profile_material_print_temp(guid);
    }
    if (target <= 0)
        return 0;
    /* A profile can ask for more or less than this printer can load with. */
    return target > DENEB_GCODE_MAX_NOZZLE_TEMP_C ? (int)DENEB_GCODE_MAX_NOZZLE_TEMP_C :
           target < DENEB_PRINT_MATERIAL_MIN_MOVE_TEMP_C ? (int)DENEB_PRINT_MATERIAL_MIN_MOVE_TEMP_C :
           target;
}

static void *read_material_temperature(void *unused)
{
    (void)unused;
    deneb_print_profile_materials_t materials;
    bool read = !deneb_print_profile_read_materials(&materials);
    int retries = 4; /* shared, so that the answer comes before the page stops waiting */
    int target = profile_temperature(materials.selected, &retries);
    int result = target ? target : DENEB_MATERIAL_WORKFLOW_DEFAULT_TEMP_C;
    int flags = read && target ? 0 : PROFILE_TEMP_UNKNOWN;
    if (materials.older[0] &&
        !deneb_print_profile_same_material(materials.older, materials.selected)) {
        /* What is left of it has to melt before the new material can push it out. */
        flags |= NOZZLE_HOLDS_OTHER;
        target = profile_temperature(materials.older, &retries);
        if (!target)
            flags |= PROFILE_TEMP_UNKNOWN;
        else if (target > result) {
            result = target;
            flags |= NOZZLE_NEEDS_MORE;
        }
    }
    (void)deneb_print_profile_material_full_name(read ? materials.selected : "",
                                                 read_name, sizeof(read_name));
    atomic_store(&profile_result, result | flags);
    return NULL;
}

static void poll_material_temperature(void)
{
    /* Leave the target of the slider available if UCI stalls. */
    if (lv_tick_get() - profile_started >= 1500)
        proposal_open = false;
    if (profile_state == PROFILE_DONE)
        return;

    int target = atomic_load(&profile_result);
    if (target < 0)
        return;
    if (profile_state == PROFILE_START) {
        /* A previous page's read may have just finished. Always read the
         * selection again for this page instead of reusing its result. */
        pthread_t worker;
        atomic_store(&profile_result, -1);
        if (pthread_create(&worker, NULL, read_material_temperature, NULL)) {
            atomic_store(&profile_result, 0);
            profile_state = PROFILE_DONE;
            proposal_open = false;
            return;
        }
        pthread_detach(worker);
        profile_state = PROFILE_WAIT;
        return;
    }

    profile_state = PROFILE_DONE;
    memcpy(selected_name, read_name, sizeof(selected_name));
    nozzle_holds_other = target & NOZZLE_HOLDS_OTHER;
    hotter_target = target & NOZZLE_NEEDS_MORE ? target & PROFILE_TEMP_MASK : 0;
    temp_unknown = target & PROFILE_TEMP_UNKNOWN;
    target &= PROFILE_TEMP_MASK;
    if (proposal_open &&
        target >= DENEB_PRINT_MATERIAL_MIN_MOVE_TEMP_C && target <= DENEB_GCODE_MAX_NOZZLE_TEMP_C) {
        deneb_material_workflow_edit_target(&workflow_state, target);
        lv_slider_set_value(workflow_slider, target, LV_ANIM_OFF);
    }
    proposal_open = false;
    /* Somebody has left without an answer after the load. */
    if (resume_waits && !workflow_state.target_sent) {
        last_move = DENEB_MATERIAL_WORKFLOW_OP_LOAD;
        load_unconfirmed = true;
    }
    resume_waits = false;
}

static void propose_temperature(void)
{
    profile_started = lv_tick_get();
    profile_state = PROFILE_START;
    proposal_open = true;
    poll_material_temperature();
}

static int material_backend_ready(void)
{
    return backend_is_ready();
}

/* The service has parked the head, so a paused print takes a change. The bed
 * stays warm then, and the part is on the plate. */
static bool pause_takes_change(const printer_state_t *s)
{
    return s->is_paused && s->change_target > 0 && !single_step;
}

/* Ordinary manual actions stay locked during standalone heating. Only the
 * material screen that set this target may request the next material step. */
static int material_controls_allowed(const printer_state_t *s)
{
    if ((workflow_screen && !workflow_timer) || !s || !material_backend_ready() ||
        s->nozzle_temp_missing ||
        (!pause_takes_change(s) && (s->is_printing || s->is_paused ||
                                    s->native_active || s->plate_id || s->bed_temp_set != 0)) ||
        s->manual_state == DENEB_MANUAL_RUNNING ||
        s->manual_state == DENEB_MANUAL_CANCELLING ||
        workflow_state.moving || workflow_stop_unconfirmed || workflow_move_unconfirmed)
        return 0;
    if (!workflow_state.target_sent)
        return !s->nozzle_temp_set && (s->is_paused || backend_manual_action_allowed());
    return (s->is_paused || !strcmp(s->current_req, DENEB_PRINT_REQ_MANUAL_HEATING)) &&
           s->nozzle_temp_set == workflow_state.accepted_target_temp_c;
}

static int material_probe_ready(const printer_state_t *s)
{
    /* Both clocks use CLOCK_MONOTONIC. Compare ages so a tick wrap is safe.
     * A repeated Set also invalidates queued samples at the same target. */
    uint32_t now = lv_tick_get();
    uint32_t age = now - (uint32_t)s->material_sample_ms;
    return s->material_sample_ms && age < DENEB_STATUS_STALE_MS &&
           age < now - workflow_heat_set_ms;
}

static int material_temp_ready(const printer_state_t *s)
{
    return material_controls_allowed(s) && workflow_state.target_sent &&
           !workflow_heat_unconfirmed &&
           workflow_state.target_temp_c == workflow_state.accepted_target_temp_c &&
           material_probe_ready(s) &&
           deneb_material_temperature_ready(s->nozzle_temp_cur, s->nozzle_temp_set);
}

static int material_request(const char *action, int target, uint64_t request)
{
    char payload[128];
    if (deneb_material_payload(payload, sizeof(payload), action, target,
                               workflow_state.accepted_target_temp_c, request))
        return -1;
    return backend_send_command(DENEB_COMMAND_VERB_MACRO, payload);
}

static void set_label_if_changed(lv_obj_t *label, const char *text)
{
    const char *current = lv_label_get_text(label);
    if (!current || strcmp(current, text) != 0)
        lv_label_set_text(label, text);
}

static void set_btn_enabled(lv_obj_t *btn, int enabled)
{
    if (!btn || lv_obj_has_state(btn, LV_STATE_DISABLED) == !enabled)
        return;

    if (enabled)
        lv_obj_remove_state(btn, LV_STATE_DISABLED);
    else
        lv_obj_add_state(btn, LV_STATE_DISABLED);
}

static void set_celsius_label(lv_obj_t *label, float temp)
{
    char text[16];
    snprintf(text, sizeof(text), "%.0f\u00b0C", temp);
    set_label_if_changed(label, text);
}

static const char *workflow_status_locale_key(
    deneb_material_workflow_status_t status)
{
    switch (status) {
        case DENEB_MATERIAL_WORKFLOW_STATUS_BUSY:
            return "material.busy";
        case DENEB_MATERIAL_WORKFLOW_STATUS_MOVING:
            return "material.moving";
        case DENEB_MATERIAL_WORKFLOW_STATUS_SET_TARGET:
            return "material.set_target";
        case DENEB_MATERIAL_WORKFLOW_STATUS_COOLING:
            return "material.cooling";
        case DENEB_MATERIAL_WORKFLOW_STATUS_TARGET_TOO_LOW:
            return "material.target_too_low";
        case DENEB_MATERIAL_WORKFLOW_STATUS_READY_TO_MOVE:
            return single_step ? "material.step_ready" : "material.ready_to_move";
        case DENEB_MATERIAL_WORKFLOW_STATUS_HEATING:
        default:
            return "material.heating";
    }
}

/* Only now can the service end the load early. */
static bool load_feeding(const printer_state_t *s)
{
    return workflow_state.moving && workflow_state.operation == DENEB_MATERIAL_WORKFLOW_OP_LOAD &&
           !workflow_cancelling && !workflow_finishing && s->manual_id == workflow_operation_id &&
           s->material_phase == DENEB_MATERIAL_PHASE_FEED;
}

/* The person has seen the new material come out, so nothing is left of the
 * one before it. A load that only ran its time does not prove that. */
static void confirm_load(void)
{
    nozzle_save_error = deneb_settings_confirm_load();
    if (nozzle_save_error)
        return;
    load_unconfirmed = nozzle_holds_other = false;
    hotter_target = 0;
    if (!workflow_state.target_sent)
        propose_temperature();
}

static const char *workflow_message(const printer_state_t *s, int backend_ready, int allowed, int ready)
{
    if (workflow_stop_unconfirmed) return "material.stop_unconfirmed";
    if (workflow_move_unconfirmed) return "material.move_unconfirmed";
    if (workflow_heat_unconfirmed) return "material.heat_unconfirmed";
    if (workflow_cancelling) return "material.cancelling";
    /* The head moves before the nozzle gets this target. An earlier target can
     * still be on then, and until the service reports this request. */
    if (workflow_state.moving && (s->manual_id == workflow_operation_id ?
        s->material_phase == DENEB_MATERIAL_PHASE_PARK :
        workflow_state.operation == DENEB_MATERIAL_WORKFLOW_OP_HEAT))
        return "material.parking";
    if (workflow_state.moving && workflow_state.operation == DENEB_MATERIAL_WORKFLOW_OP_HEAT)
        return s->nozzle_temp_set > 0 ? "material.heating" : "material.parking";
    if (load_feeding(s)) return "material.load_running";
    if (!workflow_state.moving && backend_ready && s->is_paused && !pause_takes_change(s))
        return single_step ? "material.busy" :
               s->resume_needs_stop ? "print.resume_blocked" : "material.not_parked";
    if (!workflow_state.moving && backend_ready && s->plate_id && !s->is_paused)
        return "level.plate";
    if (!workflow_state.moving && !allowed) return "material.busy";
    if (ready && nozzle_save_error)
        return deneb_save_error_key(nozzle_save_error);
    if (ready && !hand_steps && last_move == DENEB_MATERIAL_WORKFLOW_OP_UNLOAD)
        return "material.replace";
    if (!workflow_state.target_sent) {
        if (last_move == DENEB_MATERIAL_WORKFLOW_OP_LOAD)
            return nozzle_save_error ? deneb_save_error_key(nozzle_save_error) :
                   !load_unconfirmed ? "material.loaded" :
                   nozzle_holds_other ? "material.loaded_check" : LOADED_NAME_KEY;
        if (temp_unknown)
            return "material.temp_unknown";
        if (hotter_target && workflow_state.target_temp_c == hotter_target)
            return "material.old_hotter";
        /* The suggestion fits only when the new material is known. */
        if (!single_step && !nozzle_holds_other && profile_state == PROFILE_DONE &&
            workflow_state.target_temp_c >= DENEB_PRINT_MATERIAL_MIN_MOVE_TEMP_C)
            return "material.choose_first";
    }
    if (workflow_state.target_sent &&
        workflow_state.target_temp_c != workflow_state.accepted_target_temp_c)
        return "material.set_target";
    if (allowed && workflow_state.target_sent && !ready &&
        deneb_material_temperature_ready(s->nozzle_temp_cur, s->nozzle_temp_set))
        return "status.wait";
    if (allowed && workflow_state.target_sent && !ready &&
        s->nozzle_temp_set >= DENEB_PRINT_MATERIAL_MIN_MOVE_TEMP_C &&
        s->nozzle_temp_cur > s->nozzle_temp_set)
        return "status.cooling";
    return workflow_status_locale_key(deneb_material_workflow_status_for_state(
        &workflow_state, backend_ready, ready));
}

/* What the feeder cannot do is the person's part. Show it in place of the
 * temperature before the feeder moves. Back takes the place of the button
 * just tapped, so that a double tap cannot start the feeder. */
static void show_hand_steps(deneb_material_workflow_op_t op)
{
    if (hand_steps == op)
        return;
    hand_steps = op;
    if (!workflow_panel)
        return;
    bool load = op == DENEB_MATERIAL_WORKFLOW_OP_LOAD;
    bool unload = op == DENEB_MATERIAL_WORKFLOW_OP_UNLOAD;
    bool steps = load || unload;
    if (steps)
        lv_label_set_text_fmt(workflow_steps_label, "%s\n%s\n%s",
                              locale_get(load ? "material.load_lever" : "material.unload_feeder"),
                              locale_get(load ? "material.load_push" : "material.unload_lever"),
                              locale_get(load ? "material.load_close" : "material.unload_pull"));
    lv_obj_set_hidden(workflow_panel, steps);
    lv_obj_set_hidden(workflow_steps_card, !steps);
    lv_obj_set_height(workflow_status_card, steps ? 38 : 48);
    lv_obj_set_hidden(workflow_back_btn, !steps);
    lv_obj_set_hidden(workflow_load_btn, unload);
    lv_obj_set_hidden(workflow_unload_btn, load);
    lv_obj_move_to_index(workflow_back_btn, unload ? 2 : 0);
}

/* Keep ownership even when the reply never arrives. Status and Stop
 * use the request ID chosen here, never an unrelated publication. */
static void workflow_begin(deneb_material_workflow_op_t op, uint64_t operation)
{
    deneb_material_workflow_begin_move(&workflow_state, op);
    workflow_operation_id = operation;
    workflow_operation_started = lv_tick_get();
    workflow_cancelling = workflow_finishing = 0;
    show_hand_steps(DENEB_MATERIAL_WORKFLOW_OP_NONE);
}

/* A restart of the touchscreen can leave a change open. Take over its move and
 * its hot nozzle, or nothing here could end them. After Stop, the status can
 * still show the heat that this page has just given up. */
static void take_over_change(const printer_state_t *s)
{
    int target = (int)s->nozzle_temp_set;
    if (!pause_takes_change(s) || set_in_pause || workflow_state.moving || workflow_state.target_sent ||
        s->manual_state == DENEB_MANUAL_CANCELLING)
        return;
    if (target > 0) {
        proposal_open = false;
        deneb_material_workflow_set_target(&workflow_state, target, 1);
        lv_slider_set_value(workflow_slider, target, LV_ANIM_OFF);
        workflow_heat_set_ms = lv_tick_get();
        set_in_pause = true;
    }
    /* Without a target, the head is still on its way to the front. With one, the
     * status does not tell a load from an unload, so Done is not offered. */
    if (s->manual_state == DENEB_MANUAL_RUNNING)
        workflow_begin(target > 0 ? DENEB_MATERIAL_WORKFLOW_OP_CHANGE : DENEB_MATERIAL_WORKFLOW_OP_HEAT,
                       s->manual_id);
}

static void workflow_update(void)
{
    const printer_state_t *s = backend_get_state();
    int backend_ready = material_backend_ready();

    if (workflow_state.moving) {
        deneb_manual_state_t result = deneb_status_state_manual_result(
            s, workflow_operation_id, lv_tick_get() - workflow_operation_started);
        if (result == DENEB_MANUAL_COMPLETE) {
            /* A Stop that lost the race to completion was rejected, so its
             * heater cleanup never ran. Keep the accepted target: Stop retry
             * and exit cooldown still own it. */
            if (workflow_cancelling)
                workflow_stop_unconfirmed = 1;
            last_move = workflow_state.operation;
            deneb_material_workflow_complete_move(&workflow_state);
            workflow_operation_id = 0;
            workflow_cancelling = 0;
            if (last_move == DENEB_MATERIAL_WORKFLOW_OP_LOAD) {
                if (!s->nozzle_temp_set) {
                    /* The service has switched the nozzle off at the end. */
                    workflow_stop_unconfirmed = 0;
                    deneb_material_workflow_set_target(&workflow_state,
                                                       workflow_state.target_temp_c, 0);
                }
                load_unconfirmed = true;
                nozzle_save_error = 0;
                /* Without another selection before the load, nobody has said
                 * what went in. Ask that by name, and read the name again in
                 * case the settings did not answer before. */
                if (workflow_finishing && nozzle_holds_other)
                    confirm_load();
                else
                    profile_state = PROFILE_START;
            }
            workflow_finishing = 0;
        } else if (result == DENEB_MANUAL_CANCELLED || result == DENEB_MANUAL_ERROR) {
            /* Only a confirmed cancellation ran the backend heater cleanup.
             * A backend error retires the move, not the accepted target:
             * Stop and exit cooldown still own it. */
            bool heating = workflow_state.operation == DENEB_MATERIAL_WORKFLOW_OP_HEAT;
            int owned_target = result == DENEB_MANUAL_ERROR && workflow_state.target_sent ?
                                   workflow_state.accepted_target_temp_c : 0;
            /* The nozzle heats only after the homing. Before that, the old
             * target still counts. */
            if (owned_target && heating && s->connected)
                owned_target = (int)s->nozzle_temp_set;
            if (result == DENEB_MANUAL_CANCELLED)
                workflow_stop_unconfirmed = 0;
            else if (heating)
                workflow_heat_unconfirmed = 1;
            else
                workflow_move_unconfirmed = 1;
            deneb_material_workflow_cancel(&workflow_state);
            deneb_material_workflow_finalize(&workflow_state);
            deneb_material_workflow_prepare(&workflow_state, DENEB_MATERIAL_WORKFLOW_OP_CHANGE);
            deneb_material_workflow_set_target(&workflow_state, owned_target, owned_target > 0);
            if (workflow_slider)
                lv_slider_set_value(workflow_slider, owned_target, LV_ANIM_OFF);
            last_move = DENEB_MATERIAL_WORKFLOW_OP_NONE;
            workflow_operation_id = 0;
            workflow_cancelling = 0;
        }
    }

    /* The service turned the unused nozzle off, or ended a change in a pause.
     * This page has no target to end any more, and Set can start again. */
    bool ended = set_in_pause && !workflow_state.moving && s && s->connected && !s->nozzle_temp_set;
    if (s && (ended || (s->heat_off_id && s->heat_off_id != workflow_heat_off_id)) &&
        !workflow_state.moving && workflow_state.target_sent) {
        deneb_material_workflow_set_target(&workflow_state, workflow_state.target_temp_c, 0);
        /* A move that failed in a pause has lost its heat. */
        workflow_heat_unconfirmed = ended && workflow_move_unconfirmed;
        workflow_stop_unconfirmed = workflow_move_unconfirmed = 0;
    }
    if (ended)
        set_in_pause = false;
    if (s)
        take_over_change(s);

    /* The nozzle still holds what the print has melted at its own target. */
    int least = s && pause_takes_change(s) ? s->change_target : 0;
    if (!workflow_state.target_sent && !proposal_open && workflow_state.target_temp_c < least)
        deneb_material_workflow_edit_target(&workflow_state, least);
    if (workflow_slider && lv_slider_get_min_value(workflow_slider) != least) {
        lv_slider_set_range(workflow_slider, least, (int)DENEB_GCODE_MAX_NOZZLE_TEMP_C);
        lv_slider_set_value(workflow_slider, workflow_state.target_temp_c, LV_ANIM_OFF);
    }

    int allowed = material_controls_allowed(s);
    int ready = material_temp_ready(s);
    if (!workflow_state.target_sent)
        show_hand_steps(DENEB_MATERIAL_WORKFLOW_OP_NONE);
    int loading = workflow_state.moving && !workflow_cancelling &&
                  workflow_state.operation == DENEB_MATERIAL_WORKFLOW_OP_LOAD;
    int confirming = load_unconfirmed && !workflow_state.target_sent;
    if (workflow_temp_label) {
        if (s && backend_ready && !s->nozzle_temp_missing)
            set_celsius_label(workflow_temp_label, s->nozzle_temp_cur);
        else
            set_label_if_changed(workflow_temp_label, "---");
    }

    if (workflow_target_label) {
        char target_text[16] = "---";
        if (!proposal_open)
            snprintf(target_text, sizeof(target_text), "%d\u00b0C", workflow_state.target_temp_c);
        set_label_if_changed(workflow_target_label, target_text);
    }

    if (workflow_status_label) {
        const char *key = workflow_message(s, backend_ready, allowed, ready);
        bool named = !strcmp(key, LOADED_NAME_KEY);
        if (named)
            set_label_if_changed(workflow_name_label, *selected_name ? selected_name :
                                 locale_get("material.current_unknown"));
        lv_obj_set_hidden(workflow_name_label, !named);
        set_label_if_changed(workflow_status_label, locale_get(key));
    }

    set_btn_enabled(workflow_set_btn, allowed && !proposal_open);
    set_btn_enabled(workflow_slider, allowed);
    if (workflow_load_label)
        set_label_if_changed(workflow_load_label,
            locale_get(single_step ? "material.feed" :
                       loading || confirming ? "material.done" : "material.load_short"));
    set_btn_enabled(workflow_load_btn, ready || (confirming && allowed) ||
                    (backend_ready && load_feeding(s)));
    set_btn_enabled(workflow_unload_btn, ready);
    set_btn_enabled(workflow_stop_btn,
                    backend_ready && (!workflow_cancelling || workflow_stop_unconfirmed) &&
                    (workflow_state.moving || workflow_state.target_sent));
}

static void workflow_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    bool printing = backend_get_state()->is_printing;
    if (print_seen && !printing && !workflow_state.target_sent)
        propose_temperature();
    print_seen = printing;
    poll_material_temperature();
    workflow_update();
}

static void workflow_slider_cb(lv_event_t *e)
{
    /* A manual edit takes precedence even if the lookup is still pending. */
    proposal_open = false;
    deneb_material_workflow_edit_target(&workflow_state,
                                        lv_slider_get_value(lv_event_get_target(e)));
    workflow_update();
}

static void workflow_set_temp_cb(lv_event_t *e)
{
    (void)e;

    if (!proposal_open && material_controls_allowed(backend_get_state())) {
        int target = workflow_state.target_temp_c;
        workflow_heat_off_id = backend_get_state()->heat_off_id;
        uint64_t operation = backend_new_manual_request();
        int rc = material_request("set", target, operation);
        bool sent = !rc || (rc == DENEB_COMMAND_UNCONFIRMED && target > 0);
        workflow_heat_unconfirmed = !sent;
        if (sent) {
            workflow_heat_set_ms = lv_tick_get();
            last_move = DENEB_MATERIAL_WORKFLOW_OP_NONE;
            load_unconfirmed = false;
            nozzle_save_error = 0;
            deneb_material_workflow_set_target(&workflow_state, target, 1);
            set_in_pause = backend_get_state()->is_paused;
            /* The service first brings the head to the front. */
            if (target > 0)
                workflow_begin(DENEB_MATERIAL_WORKFLOW_OP_HEAT, operation);
        }
    }
    workflow_update();
}

static void workflow_send_move(deneb_material_workflow_op_t op)
{
    const printer_state_t *s = backend_get_state();
    if (!material_temp_ready(s)) {
        workflow_update();
        return;
    }

    const char *action = deneb_material_workflow_op_name(op);
    if (single_step) {
        action = op == DENEB_MATERIAL_WORKFLOW_OP_LOAD ? "feed" : "retract";
        /* A short move never completes a full load or unload. */
        op = DENEB_MATERIAL_WORKFLOW_OP_CHANGE;
    }
    uint64_t operation = backend_new_manual_request();
    int rc = material_request(action, workflow_state.accepted_target_temp_c, operation);
    workflow_move_unconfirmed = rc != 0 && rc != DENEB_COMMAND_UNCONFIRMED;
    workflow_stop_unconfirmed = 0;
    if (!workflow_move_unconfirmed)
        workflow_begin(op, operation);
    workflow_update();
}

static void workflow_tap(deneb_material_workflow_op_t op)
{
    if (single_step || hand_steps == op) {
        workflow_send_move(op);
        return;
    }
    if (material_temp_ready(backend_get_state())) {
        /* Before the person changes anything by hand, so that no way out after
         * that lets a print start with an empty nozzle or another material.
         * Without it the steps stay away, and the person can tap again. */
        nozzle_save_error = deneb_settings_unconfirm_material();
        if (!nozzle_save_error)
            show_hand_steps(op);
    }
    workflow_update();
}

static void workflow_load_cb(lv_event_t *e)
{
    (void)e;
    if (workflow_state.moving && workflow_state.operation == DENEB_MATERIAL_WORKFLOW_OP_LOAD) {
        if (load_feeding(backend_get_state()))
            workflow_finishing = !material_request("finish", workflow_state.accepted_target_temp_c,
                                                   backend_new_manual_request());
        workflow_update();
        return;
    }
    if (load_unconfirmed && !workflow_state.target_sent) {
        if (material_controls_allowed(backend_get_state()))
            confirm_load();
        workflow_update();
        return;
    }
    workflow_tap(DENEB_MATERIAL_WORKFLOW_OP_LOAD);
}

static void workflow_unload_cb(lv_event_t *e)
{
    (void)e;
    workflow_tap(DENEB_MATERIAL_WORKFLOW_OP_UNLOAD);
}

static void workflow_back_cb(lv_event_t *e)
{
    (void)e;
    show_hand_steps(DENEB_MATERIAL_WORKFLOW_OP_NONE);
    workflow_update();
}

static void workflow_stop_material(int update_ui)
{
    if (workflow_state.moving) {
        if (!workflow_cancelling || workflow_stop_unconfirmed) {
            workflow_stop_unconfirmed = backend_cancel_manual(workflow_operation_id) != 0;
            workflow_cancelling = 1;
        }
    } else if (workflow_state.target_sent) {
        workflow_stop_unconfirmed = material_request("set", 0, backend_new_manual_request()) != 0;
        if (!workflow_stop_unconfirmed) {
            workflow_move_unconfirmed = workflow_heat_unconfirmed = 0;
            last_move = DENEB_MATERIAL_WORKFLOW_OP_NONE;
            deneb_material_workflow_set_target(&workflow_state, 0, 0);
            if (update_ui && workflow_slider)
                lv_slider_set_value(workflow_slider, 0, LV_ANIM_OFF);
        }
    }
    if (update_ui)
        workflow_update();
}

static void workflow_stop_cb(lv_event_t *e)
{
    (void)e;
    workflow_stop_material(1);
}

static void move_btn_cb(lv_event_t *e)
{
    (void)e;
    screen_mgr_push(&screen_material_move);
}

static void load_change_btn_cb(lv_event_t *e)
{
    (void)e;
    screen_mgr_push(&screen_material_workflow);
}

#endif
static void set_material_btn_cb(lv_event_t *e)
{
    (void)e;
    screen_mgr_push(&screen_set_material);
}

static lv_obj_t *material_create(void)
{
    material_screen = ui_create_screen(8, 8, true);
    lv_obj_set_flex_flow(material_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(material_screen, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

#ifdef DENEB_RAM_PREVIEW
    preview_locked_row(material_screen, LV_SYMBOL_LOOP, "material.load_change");
    preview_locked_row(material_screen, LV_SYMBOL_UP, "material.move");
#else
    lv_obj_t *info_card = ui_create_card(material_screen, 300, LV_SIZE_CONTENT, 10);

    lv_obj_t *info_label = lv_label_create(info_card);
    lv_label_set_text(info_label, locale_get("material.insert_material"));
    lv_obj_set_style_text_color(info_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(info_label, &deneb_font_14, 0);
    lv_obj_set_width(info_label, 276);
    lv_label_set_long_mode(info_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(info_label, LV_TEXT_ALIGN_LEFT, 0);

#endif
    /* First, because the load needs to know the new material. */
    ui_create_list_row(material_screen, 300, 42, LV_SYMBOL_LIST, UI_COLOR_CYAN,
                       locale_get("material.set"), &deneb_font_14,
                       true, false, set_material_btn_cb, NULL);
#ifndef DENEB_RAM_PREVIEW
    ui_create_list_row(material_screen, 300, 42, LV_SYMBOL_LOOP, UI_COLOR_CYAN,
                       locale_get("material.load_change"), &deneb_font_14,
                       true, false, load_change_btn_cb, NULL);
    ui_create_list_row(material_screen, 300, 42, LV_SYMBOL_UP, UI_COLOR_CYAN,
                       locale_get("material.move"), &deneb_font_14,
                       true, false, move_btn_cb, NULL);
#else
    for (int i = 0; i < 3; ++i)
        lv_obj_set_flex_grow(lv_obj_get_child(material_screen, i), 1);
#endif

    return material_screen;
}

static void material_destroy(void)
{
    material_screen = NULL;
}

const screen_ops_t screen_material = {
    .name = "menu.material",
    .create = material_create,
    .destroy = material_destroy,
    .show_back = true,
};

#ifndef DENEB_RAM_PREVIEW
static lv_obj_t *material_workflow_layout(bool step)
{
    single_step = step;
    deneb_material_workflow_init(&workflow_state);
    deneb_material_workflow_prepare(&workflow_state,
                                    DENEB_MATERIAL_WORKFLOW_OP_CHANGE);
    workflow_operation_id = 0;
    workflow_move_unconfirmed = 0;
    workflow_stop_unconfirmed = 0;

    workflow_cancelling = workflow_heat_unconfirmed = workflow_finishing = 0;
    last_move = hand_steps = DENEB_MATERIAL_WORKFLOW_OP_NONE;
    nozzle_holds_other = temp_unknown = load_unconfirmed = false;
    proposal_open = print_seen = set_in_pause = resume_waits = false;
    selected_name[0] = '\0';
    hotter_target = nozzle_save_error = 0;
    workflow_screen = ui_create_screen(8, 8, false);
    lv_obj_set_flex_flow(workflow_screen, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(workflow_screen, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *panel = workflow_panel = ui_create_card(workflow_screen, 304, 82, 8);
    lv_obj_set_style_pad_hor(panel, 9, 0);

    lv_obj_t *nozzle_lbl = lv_label_create(panel);
    lv_label_set_text(nozzle_lbl, locale_get("temp.nozzle"));
    lv_obj_set_style_text_color(nozzle_lbl, lv_color_hex(UI_COLOR_GOLD), 0);
    lv_obj_set_style_text_font(nozzle_lbl, &deneb_font_12, 0);
    lv_obj_align(nozzle_lbl, LV_ALIGN_TOP_LEFT, 0, 1);

    lv_obj_t *nums = ui_create_transparent_box(panel, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(nums, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(nums, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(nums, 6, 0);
    lv_obj_align(nums, LV_ALIGN_TOP_RIGHT, 0, -1);

    workflow_temp_label = lv_label_create(nums);
    lv_label_set_text(workflow_temp_label, "---\u00b0C");
    lv_obj_set_style_text_color(workflow_temp_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(workflow_temp_label, &deneb_font_14, 0);

    lv_obj_t *sep_lbl = lv_label_create(nums);
    lv_label_set_text(sep_lbl, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_color(sep_lbl, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(sep_lbl, &deneb_font_12, 0);

    workflow_target_label = lv_label_create(nums);
    lv_label_set_text(workflow_target_label, "---");
    lv_obj_set_style_text_color(workflow_target_label, lv_color_hex(UI_COLOR_GOLD), 0);
    lv_obj_set_style_text_font(workflow_target_label, &deneb_font_14, 0);

    workflow_slider = lv_slider_create(panel);
    lv_obj_set_size(workflow_slider, 206, 10);
    lv_obj_align(workflow_slider, LV_ALIGN_BOTTOM_LEFT, 6, -9);
    lv_slider_set_range(workflow_slider, 0,
                        (int)DENEB_GCODE_MAX_NOZZLE_TEMP_C);
    lv_slider_set_value(workflow_slider, workflow_state.target_temp_c,
                        LV_ANIM_OFF);
    ui_style_slider(workflow_slider, UI_COLOR_GOLD);
    lv_obj_add_event_cb(workflow_slider, workflow_slider_cb,
                        LV_EVENT_VALUE_CHANGED, NULL);

    workflow_set_btn = ui_create_btn(panel, 58, 28, locale_get("temp.set"),
                                      &deneb_font_12, UI_BTN_PRIMARY,
                                      workflow_set_temp_cb, NULL, NULL);
    lv_obj_align(workflow_set_btn, LV_ALIGN_BOTTOM_RIGHT, 0, -1);

    workflow_steps_card = ui_create_card(workflow_screen, 304, 108, 6);
    lv_obj_set_hidden(workflow_steps_card, true);
    workflow_steps_label = lv_label_create(workflow_steps_card);
    lv_label_set_text(workflow_steps_label, "");
    lv_obj_set_width(workflow_steps_label, 286);
    lv_label_set_long_mode(workflow_steps_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(workflow_steps_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(workflow_steps_label, &deneb_font_14, 0);
    lv_obj_align(workflow_steps_label, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *status_card = workflow_status_card = ui_create_card(workflow_screen, 304, 48, 6);
    lv_obj_set_flex_flow(status_card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(status_card, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_gap(status_card, 0, 0);
    workflow_name_label = lv_label_create(status_card);
    lv_label_set_text(workflow_name_label, "");
    lv_obj_set_width(workflow_name_label, 286);
    lv_label_set_long_mode(workflow_name_label, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
    lv_obj_set_style_text_align(workflow_name_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(workflow_name_label, lv_color_hex(UI_COLOR_TEXT), 0);
    lv_obj_set_style_text_font(workflow_name_label, &deneb_font_12, 0);
    lv_obj_set_hidden(workflow_name_label, true);
    workflow_status_label = lv_label_create(status_card);
    lv_label_set_text(workflow_status_label, "");
    lv_obj_set_width(workflow_status_label, 286);
    lv_label_set_long_mode(workflow_status_label, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(workflow_status_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_color(workflow_status_label, lv_color_hex(UI_COLOR_TEXT_DIM), 0);
    lv_obj_set_style_text_font(workflow_status_label, &deneb_font_12, 0);

    lv_obj_t *actions = ui_create_transparent_box(workflow_screen, 304, 38);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_SPACE_BETWEEN,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    workflow_back_btn = ui_create_btn(actions, 96, 36, locale_get("setup.back"),
                                      &deneb_font_12, UI_BTN_DEFAULT,
                                      workflow_back_cb, NULL, NULL);
    lv_obj_set_hidden(workflow_back_btn, true);
    workflow_load_btn = ui_create_btn(actions, 96, 36,
                                      locale_get(single_step ? "material.feed" : "material.load_short"),
                                      &deneb_font_12, UI_BTN_SUCCESS,
                                      workflow_load_cb, NULL, &workflow_load_label);
    workflow_unload_btn = ui_create_btn(actions, 96, 36,
                                        locale_get(single_step ? "material.retract" : "material.unload_short"),
                                        &deneb_font_12, UI_BTN_WARN,
                                        workflow_unload_cb, NULL, NULL);
    workflow_stop_btn = ui_create_btn(actions, 96, 36,
                                      locale_get("material.stop"),
                                      &deneb_font_12, UI_BTN_DANGER,
                                      workflow_stop_cb, NULL, NULL);

    workflow_timer = lv_timer_create(workflow_timer_cb, 500, NULL);
    return workflow_screen;
}

static lv_obj_t *material_workflow_build(bool step)
{
    lv_obj_t *page = material_workflow_layout(step);
    const printer_state_t *s = backend_get_state();
    take_over_change(s);
    if (workflow_timer && !workflow_state.target_sent)
        propose_temperature();
    workflow_update();

    return page;
}

static void material_workflow_destroy(void)
{
    if (workflow_state.moving)
        workflow_stop_material(0);
    /* An unconfirmed Stop carried no heater cleanup, and this screen is the
     * last owner of its accepted target. */
    if (workflow_state.target_sent &&
        (!workflow_state.moving || workflow_stop_unconfirmed) &&
        !material_request("set", 0, backend_new_manual_request()))
        deneb_material_workflow_set_target(&workflow_state, 0, 0);

    if (workflow_timer) {
        lv_timer_delete(workflow_timer);
        workflow_timer = NULL;
    }

    profile_state = PROFILE_DONE;
    workflow_screen = NULL;
    workflow_status_label = workflow_name_label = NULL;
    workflow_temp_label = NULL;
    workflow_target_label = NULL;
    workflow_slider = NULL;
    workflow_load_btn = NULL;
    workflow_unload_btn = NULL;
    workflow_stop_btn = workflow_set_btn = NULL;
    workflow_panel = workflow_status_card = NULL;
    workflow_steps_card = workflow_steps_label = NULL;
    workflow_back_btn = workflow_load_label = NULL;
}

static lv_obj_t *material_move_create(void) { return material_workflow_build(true); }
static lv_obj_t *material_workflow_create(void) { return material_workflow_build(false); }
static lv_obj_t *material_confirm_create(void)
{
    lv_obj_t *page = material_workflow_build(false);
    resume_waits = true;
    return page;
}

static const screen_ops_t screen_material_move = {
    .name = "material.move",
    .create = material_move_create,
    .destroy = material_workflow_destroy,
    .show_back = true,
};

const screen_ops_t screen_material_workflow = {
    .name = "material.change",
    .create = material_workflow_create,
    .destroy = material_workflow_destroy,
    .show_back = true,
};

/* The same page, opened by a Resume that needs its question answered first. */
const screen_ops_t screen_material_confirm = {
    .name = "material.change",
    .create = material_confirm_create,
    .destroy = material_workflow_destroy,
    .show_back = true,
};

#if defined(BACKEND_COMM_STUB) && defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_STATUS_ONLY)
static lv_obj_t *workflow_example(bool step, bool hands)
{
    lv_obj_t *page = material_workflow_layout(step);
    /* Supply the Generic PETG result without running a UCI reader. */
    int target = deneb_print_profile_material_choice(2)->print_temp_c;
    atomic_store(&profile_result, target);
    profile_started = lv_tick_get();
    profile_state = PROFILE_WAIT;
    proposal_open = true;
    poll_material_temperature();

    printer_state_t sample = {.connected = true, .nozzle_temp_cur = 24};
    if (step || hands) {
        /* A heating report keeps both move buttons locked. */
        sample.nozzle_temp_cur = hands ? target : 168;
        sample.nozzle_temp_set = target;
        strcpy(sample.current_req, DENEB_PRINT_REQ_MANUAL_HEATING);
        deneb_material_workflow_set_target(&workflow_state, target, 1);
    }
    backend_example_state(&sample);
    if (hands) {
        show_hand_steps(DENEB_MATERIAL_WORKFLOW_OP_LOAD);
        workflow_heat_set_ms = lv_tick_get() - 1000;
        sample.material_sample_ms = (uint32_t)(lv_tick_get() - 1);
        backend_example_state(&sample);
    }
    workflow_update();
    return page;
}

static void workflow_example_destroy(void)
{
    deneb_material_workflow_cancel(&workflow_state);
    material_workflow_destroy();
    backend_example_state(NULL);
}

static lv_obj_t *move_example(void) { return workflow_example(true, false); }
static lv_obj_t *change_example(void) { return workflow_example(false, false); }
static lv_obj_t *steps_example(void) { return workflow_example(false, true); }
const screen_ops_t screen_material_move_example = {
    .name = "material.move", .create = move_example, .destroy = workflow_example_destroy, .show_back = true
};
const screen_ops_t screen_material_change_example = {
    .name = "material.change", .create = change_example, .destroy = workflow_example_destroy, .show_back = true
};
const screen_ops_t screen_material_steps_example = {
    .name = "material.change", .create = steps_example, .destroy = workflow_example_destroy, .show_back = true
};
#endif
#endif
