/* SPDX-License-Identifier: MPL-2.0 */
#include "print_controls.h"
#include "command_format.h"
#include "locale.h"
#include "screen_mgr.h"

#include <stdio.h>
#include <string.h>

extern const screen_ops_t screen_stop;
extern const screen_ops_t screen_material_confirm;

/* The UI thread owns both the cached status and the synchronous RPC.
 * Remember its source frame, never a widget or a translated string. */
static struct {
    bool valid, queue_uncleared;
    print_button_t button;
    int result;
    uint32_t frame;
    char uuid[sizeof(((printer_state_t *)0)->uuid)];
    char file[sizeof(((printer_state_t *)0)->filename)];
} last;

static bool same_job(const printer_state_t *s)
{
    return !strcmp(last.uuid, s->uuid) && !strcmp(last.file, s->filename);
}

print_controls_t print_controls_read(const printer_state_t *s)
{
    print_controls_t controls = {0};
    if (!s || !s->connected)
        return controls;

    bool active = backend_has_active_print_context();
    bool stopping = backend_is_stop_print_inflight();
    bool aborting = deneb_print_req_is_abort(s->current_req);
    bool pausing = deneb_print_display_state_with_req(
        true, s->has_error, s->is_paused, s->is_printing, aborting,
        false, s->time_total, s->current_req) == DENEB_PRINT_DISPLAY_STATE_PAUSING;
    bool stoppable = backend_has_stoppable_print_context();
    bool ready = !s->has_error && !stopping && !aborting && !pausing;
    controls.enabled[PRINT_PAUSE] = ready && active && s->is_printing && !s->is_paused &&
                                    !s->pause_unavailable;
    bool paused = ready && active && s->is_paused;
    /* A hot nozzle means that a material change has not ended yet. */
    controls.enabled[PRINT_RESUME] = paused && !s->resume_needs_stop && !s->needs_load &&
                                     !s->nozzle_temp_set;
    controls.enabled[PRINT_STOP] = stoppable && !stopping && !aborting;

    if (!same_job(s)) {
        last.valid = false;
        memcpy(last.uuid, s->uuid, sizeof(last.uuid));
        memcpy(last.file, s->filename, sizeof(last.file));
    }
    if (active && !aborting && !stopping && !last.valid)
        last.queue_uncleared = false;
    controls.queue_uncleared = last.queue_uncleared;
    /* A definitive refusal supersedes Pause or Resume feedback. Do not
     * obscure a pending or unconfirmed Stop, even across navigation. */
    if (paused && (s->resume_needs_stop || s->needs_load) &&
        (!last.valid || last.button != PRINT_STOP))
        snprintf(controls.failure, sizeof(controls.failure), "%s",
                 locale_get(s->resume_needs_stop ? "print.resume_blocked" : "print.load_first"));
    /* A material change that is still ending needs nothing from the person. */
    if (last.result == DENEB_COMMAND_CHANGING && last.frame != s->last_update_ms)
        last.valid = false;
    if (!last.valid)
        return controls;

    /* A real phase change supersedes the request. Stopping may also
     * be available during a fault or without an active file. */
    if (aborting || (last.button == PRINT_STOP ? !stoppable : !controls.enabled[last.button])) {
        last.valid = false;
        return controls;
    }

    /* An acknowledgement confirms admission only. If fresh frames still
     * contradict it after the stale interval, require an operator check. */
    if (last.result >= 0 && last.frame != s->last_update_ms &&
        ((last.button == PRINT_STOP && !stopping) ||
         s->last_update_ms - last.frame >= DENEB_STATUS_STALE_MS))
        last.result = DENEB_COMMAND_UNCONFIRMED;
    if (last.result >= 0 || last.frame == s->last_update_ms) {
        controls.enabled[PRINT_PAUSE] = controls.enabled[PRINT_RESUME] = false;
        if (last.button == PRINT_STOP)
            controls.enabled[PRINT_STOP] = false;
    }
    static const char *const action[] = {"print.pause", "print.resume", "print.stop"};
    static const char *const pending[] = {"print.pausing", "print.resuming", "print.stopping"};
    if (last.result >= 0)
        controls.pending = pending[last.button];
    else
        snprintf(controls.failure, sizeof(controls.failure), "%s - %s",
                 locale_get(action[last.button]), locale_get(last.result == DENEB_COMMAND_UNCONFIRMED ?
                                                            "print.unconfirmed" : "print.failed"));
    return controls;
}

static void send_request(print_button_t button, const printer_state_t *s)
{
    last.valid = true;
    last.button = button;
    last.frame = s->last_update_ms;
    last.result = button == PRINT_STOP ? backend_stop_print() :
                  button == PRINT_RESUME ? backend_resume_print() : backend_pause_print();
    /* The print service has just started and had nothing to stop. No later
     * status can confirm that, so wait for none and keep the queue warning.
     * A Resume that waits for the loaded material leaves its question instead. */
    if (last.result == DENEB_COMMAND_NOTHING_STOPPED || last.result == DENEB_COMMAND_MATERIAL)
        last.valid = false;
    else
        last.queue_uncleared = last.result == BACKEND_STOP_QUEUE_UNCLEARED;
    if (last.result == DENEB_COMMAND_MATERIAL)
        screen_mgr_push(&screen_material_confirm);
}

void print_controls_request(print_button_t button)
{
    if ((unsigned)button >= PRINT_BUTTONS)
        return;
    /* LVGL may run before the next poll. Expire stale status and never
     * act on a replacement job that the button has not yet shown. */
    backend_poll();
    const printer_state_t *s = backend_get_state();
    if (!s || !same_job(s))
        return;
    print_controls_t controls = print_controls_read(s);
    if (!controls.enabled[button])
        return;
    if (button == PRINT_STOP && backend_has_active_print_context() && !s->has_error &&
        !(last.valid && last.button == PRINT_STOP)) {
        screen_mgr_push(&screen_stop);
        return;
    }
    send_request(button, s);
}

stop_question_t print_controls_stop_question(void)
{
    const printer_state_t *s = backend_get_state();
    if (!s || !s->connected)
        return STOP_QUESTION_WAIT;
    /* Compare before a read adopts another job. */
    if (!same_job(s) || !backend_has_active_print_context() || s->has_error)
        return STOP_QUESTION_OVER;
    return print_controls_read(s).enabled[PRINT_STOP] ? STOP_QUESTION_ASK : STOP_QUESTION_OVER;
}

bool print_controls_stop_confirmed(void)
{
    backend_poll();
    stop_question_t question = print_controls_stop_question();
    if (question == STOP_QUESTION_ASK)
        send_request(PRINT_STOP, backend_get_state());
    return question != STOP_QUESTION_WAIT;
}
