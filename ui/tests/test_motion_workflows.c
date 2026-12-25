/* SPDX-License-Identifier: MPL-2.0 */
#include "../src/screens/screen_level.c"
#include <pthread.h>
/* The lookup of the selected material is done at once here. */
static int run_lookup(pthread_t *thread, const void *attributes, void *(*start)(void *), void *arg)
{
    (void)thread;
    (void)attributes;
    start(arg);
    return 0;
}
#define pthread_create run_lookup
#define pthread_detach(thread) ((void)(thread))
#define set_btn_enabled material_set_btn_enabled
#include "../src/screens/screen_material.c"
#undef set_btn_enabled
#undef pthread_create
#undef pthread_detach
#include "../src/screens/screen_jog.c"
#include <assert.h>
#include <inttypes.h>
#include <string.h>

static printer_state_t observed;
static uint64_t admitted_operation;
static int macro_rc;
static int abort_rc;
static uint64_t cancel_requested;
static lv_timer_cb_t active_timer;
static int timer_handle;
static bool fail_level_timer;
static uint64_t level_sent_previous;
static unsigned level_sends;
static deneb_buildplate_level_step_t level_sent_step;
static const char *shown_status;
static char sent_gcode[32];
static unsigned material_actions;
static int material_rc;
static bool change_recorded;
static int record_rc;
int deneb_settings_unconfirm_material(void)
{
    change_recorded = true;
    return record_rc;
}
static const char *expected_material = "load";
static uint64_t current_request;
uint64_t backend_new_manual_request(void)
{
    current_request = admitted_operation ? admitted_operation : (UINT64_C(1) << 63) + 123;
    return current_request;
}
int backend_send_command(const char *verb, const char *payload)
{
    assert(!strcmp(verb, "MACRO"));
    char expected[144];
    if (level_macro_timer) {
        ++level_sends;
        level_sent_step = level_workflow.current_step;
        level_sent_previous = level_sent_step == DENEB_BUILDPLATE_LEVEL_STEP_1 ?
                              0 : observed.manual_id;
        if (level_sent_previous)
            snprintf(expected, sizeof(expected),
                     "{\"macro\":\"buildplate_level_step2.gcode\",\"previous\":\"%" PRIu64
                     "\",\"request\":\"%" PRIu64 "\"}", level_sent_previous, current_request);
        else
            snprintf(expected, sizeof(expected),
                     "{\"macro\":\"buildplate_level_step1.gcode\",\"request\":\"%" PRIu64 "\"}",
                     current_request);
        assert(!strcmp(expected, payload));
        return macro_rc;
    }
    ++material_actions;
    /* A print has to ask what is loaded before the filament changes. A short
     * move changes nothing. */
    if (!strcmp(expected_material, "unload") || !strcmp(expected_material, "load"))
        assert(change_recorded);
    if (!strcmp(expected_material, "feed") || !strcmp(expected_material, "retract"))
        assert(!change_recorded);
    int heat = !strcmp(expected_material, "heat");
    int cool = !strcmp(expected_material, "cool");
    snprintf(expected, sizeof(expected),
             "{\"macro\":\"deneb_material\",\"action\":\"%s\",\"target\":%d,"
             "\"previous\":%d,\"request\":\"%" PRIu64 "\"}",
             heat || cool ? "set" : expected_material, cool ? 0 : 190, heat ? 0 : 190,
             current_request);
    assert(!strcmp(expected, payload));
    if (cool)
        strcpy(sent_gcode, "M104 S0");
    return material_rc;
}
static char loaded_guid[] = "selected", old_guid[8];
int deneb_print_profile_read_materials(deneb_print_profile_materials_t *out)
{
    snprintf(out->selected, sizeof(out->selected), "%s", loaded_guid);
    snprintf(out->older, sizeof(out->older), "%s", old_guid);
    return 0;
}
static int old_temp; /* 0 if the settings do not know it */
int deneb_print_profile_material_print_temp(const char *guid)
{
    return strcmp(guid, loaded_guid) ? old_temp : 205;
}

int deneb_print_profile_material_full_name(const char *guid, char *out, size_t size)
{
    bool known = !strcmp(guid, loaded_guid);
    snprintf(out, size, "%s", known ? "Generic PLA" : "");
    return known ? 0 : -1;
}

static unsigned material_loads;
int deneb_settings_confirm_load(void)
{
    ++material_loads;
    return 0;
}

const printer_state_t *backend_get_state(void) { return &observed; }
int backend_is_ready(void) { return observed.connected && !observed.has_error; }
int backend_manual_action_allowed(void)
{
    return backend_is_ready() && observed.manual_state != DENEB_MANUAL_RUNNING;
}
static const char *jog_event_data;
void *lv_event_get_user_data(lv_event_t *e) { (void)e; return (void *)jog_event_data; }
static int gcodes_rc;
int backend_send_gcodes(const char *const *lines, size_t count)
{
    assert(lines && count == 3 && !strcmp(lines[0], "G91") && !strcmp(lines[2], "G90"));
    snprintf(sent_gcode, sizeof(sent_gcode), "%s", lines[1]);
    return gcodes_rc;
}
int backend_send_gcode(const char *line)
{
    assert(line && strlen(line) < sizeof(sent_gcode));
    strcpy(sent_gcode, line);
    return 0;
}
int backend_send_macro(const char *macro) { assert(macro && *macro); return macro_rc; }
int backend_cancel_manual(uint64_t operation)
{
    cancel_requested = operation;
    return abort_rc;
}
const char *locale_get(const char *key) { return key; }
int locale_format_s(char *out, size_t size, const char *key, const char *value)
{
    return snprintf(out, size, "%s %s", key, value) < 0;
}
static uint32_t tick = 100;
uint32_t lv_tick_get(void) { return tick; }
void lv_obj_add_state(lv_obj_t *obj, lv_state_t state) { (void)obj; (void)state; }
void lv_obj_remove_state(lv_obj_t *obj, lv_state_t state) { (void)obj; (void)state; }
bool lv_obj_has_state(const lv_obj_t *obj, lv_state_t state) { (void)obj; (void)state; return false; }
char *lv_label_get_text(const lv_obj_t *obj) { (void)obj; return NULL; }
void lv_label_set_text(lv_obj_t *obj, const char *text)
{
    (void)obj;
    shown_status = text;
}
static char shown_format[96];
void lv_label_set_text_fmt(lv_obj_t *obj, const char *fmt, ...)
{
    (void)obj;
    va_list args;
    va_start(args, fmt);
    vsnprintf(shown_format, sizeof(shown_format), fmt, args);
    va_end(args);
}
void lv_obj_set_hidden(lv_obj_t *obj, bool hidden) { (void)obj; (void)hidden; }
void lv_obj_set_height(lv_obj_t *obj, int32_t height) { (void)obj; (void)height; }
void lv_obj_move_to_index(lv_obj_t *obj, int32_t index) { (void)obj; (void)index; }
static int32_t slider_least, slider_shown;
void lv_slider_set_range(lv_obj_t *obj, int32_t least, int32_t most)
{
    (void)obj;
    assert(most == DENEB_GCODE_MAX_NOZZLE_TEMP_C);
    slider_least = least;
    slider_shown = LV_MAX(slider_shown, least);
}
int32_t lv_slider_get_min_value(const lv_obj_t *obj) { (void)obj; return slider_least; }
void lv_slider_set_value(lv_obj_t *obj, int32_t value, lv_anim_enable_t anim)
{
    (void)obj;
    (void)anim;
    slider_shown = LV_CLAMP(slider_least, value, DENEB_GCODE_MAX_NOZZLE_TEMP_C);
}
lv_timer_t *lv_timer_create(lv_timer_cb_t cb, uint32_t period, void *data)
{
    (void)period;
    (void)data;
    if (fail_level_timer && cb == level_macro_timer_cb)
        return NULL;
    active_timer = cb;
    return (lv_timer_t *)&timer_handle;
}
void lv_timer_delete(lv_timer_t *timer)
{
    assert(timer == (lv_timer_t *)&timer_handle);
    active_timer = NULL;
}

static void test_level_plate(void)
{
    observed.plate_id = 71;
    level_next_cb(NULL);
    assert(!level_sends && !active_timer && !strcmp(level_status_text(), "level.plate"));
    observed.plate_id = 0;
    admitted_operation = 90;
    level_next_cb(NULL);
    assert(active_timer && level_sends == 1 && !level_sent_previous);
    observed.manual_id = admitted_operation;
    observed.manual_state = DENEB_MANUAL_COMPLETE;
    active_timer(NULL);
    assert(level_workflow.step_count == 1);
    observed.plate_id = 72;
    level_next_cb(NULL);
    assert(level_sends == 1 && !level_previous_id && !level_workflow.step_count);
    assert(!strcmp(level_status_text(), "level.plate"));
    observed.plate_id = 0;
}

/* Every point must name its own wheel, and none may be named before the
 * nozzle stands there. */
static void test_level_instructions(void)
{
    static const char *const shown[] = {
        "level.adjust_back", "level.adjust_right", "level.adjust_left", "level.check_back"
    };
    level_workflow = (deneb_buildplate_level_workflow_t){0};
    assert(!deneb_buildplate_level_workflow_prepare(&level_workflow));
    assert(!strcmp(level_status_text(), "level.message"));
    for (int i = 0; i <= DENEB_BUILDPLATE_LEVEL_STEP_FINISH; ++i) {
        assert(!(i ? deneb_buildplate_level_workflow_advance(&level_workflow, i) :
                     deneb_buildplate_level_workflow_start(&level_workflow)));
        assert(!strcmp(level_status_text(), "level.moving"));
        assert(!deneb_buildplate_level_workflow_complete_move(&level_workflow));
        assert(!strcmp(level_status_text(),
                       i < DENEB_BUILDPLATE_LEVEL_STEP_FINISH ? shown[i] : "level.done"));
    }
    level_workflow = (deneb_buildplate_level_workflow_t){0};
}

static void test_level_restart(void)
{
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        admitted_operation = 100 + attempt * 2;
        level_next_cb(NULL);
        assert(active_timer && level_sent_step == DENEB_BUILDPLATE_LEVEL_STEP_1);
        assert(!level_sent_previous);
        observed.manual_state = DENEB_MANUAL_COMPLETE;
        observed.manual_id = admitted_operation;
        active_timer(NULL);
        assert(level_workflow.step_count == 1);
        cancel_requested = 0;
        unsigned before = level_sends;
        if (attempt == 0)
            level_cancel_cb(NULL);
        else if (attempt == 1)
            level_destroy();
        else if (attempt == 2) {
            observed.manual_id++;
            level_next_cb(NULL);
        } else if (attempt == 3) {
            observed.connected = false;
            level_update();
            observed.connected = true;
        } else if (attempt == 6 || attempt == 7) {
            observed.manual_state = DENEB_MANUAL_CANCELLED;
            if (attempt == 7)
                ++observed.manual_id;
            level_update();
            assert(!strcmp(level_status_text(), attempt == 6 ? "level.cancelled" : "level.failed"));
        } else if (attempt == 4) {
            /* Expiry of this point must not turn a tap on Next into Home. */
            observed.manual_state = DENEB_MANUAL_CANCELLED;
            level_next_cb(NULL);
            assert(!strcmp(level_status_text(), "level.cancelled"));
        } else {
            admitted_operation++;
            level_next_cb(NULL);
            assert(active_timer && level_sent_step == DENEB_BUILDPLATE_LEVEL_STEP_2);
            assert(level_sent_previous == observed.manual_id);
            level_cancel_cb(NULL);
            observed.manual_id = admitted_operation;
            observed.manual_state = DENEB_MANUAL_CANCELLED;
            active_timer(NULL);
            ++before;
        }
        assert(level_sends == before);
        assert(cancel_requested == (attempt < 2 || attempt == 5 ? admitted_operation : 0));
        assert(level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_CANCELLED);
        assert(!level_workflow.step_count && !level_previous_id && !active_timer);
        assert(level_workflow.current_step == DENEB_BUILDPLATE_LEVEL_STEP_1);
    }
    fail_level_timer = true;
    unsigned before = level_sends;
    level_next_cb(NULL);
    assert(!active_timer && !level_macro_running && level_sends == before);
    assert(!strcmp(level_status_text(), "level.failed"));
    fail_level_timer = false;
}

static void test_level_failed_abort(bool leaving_screen)
{
    deneb_buildplate_level_workflow_init(&level_workflow);
    admitted_operation = 7;
    observed.manual_id = admitted_operation + 1;
    observed.manual_state = DENEB_MANUAL_NONE;
    macro_rc = leaving_screen ? 0 : DENEB_COMMAND_UNCONFIRMED;
    unsigned before = level_sends;
    level_next_cb(NULL);
    level_next_cb(NULL);
    assert(level_sends == before + 1 && level_operation_id == admitted_operation);
    assert(level_workflow.moving && active_timer);
    macro_rc = 0;

    observed.manual_state = DENEB_MANUAL_RUNNING;
    abort_rc = -1;
    cancel_requested = 0;
    if (leaving_screen)
        level_destroy();
    else
        level_cancel_cb(NULL);
    /* A failed Cancel RPC is not evidence that the move ended. */
    assert(cancel_requested == admitted_operation);
    assert(level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_MOVING);
    assert(level_operation_id == admitted_operation && active_timer);
    assert(strcmp(level_status_text(), "level.cancel_unconfirmed") == 0);
    observed.manual_id = admitted_operation;
    active_timer(NULL);
    assert(level_workflow.moving && level_operation_id == admitted_operation);

    if (!leaving_screen) {
        /* The same token is still RUNNING: a scoped retry is available. */
        abort_rc = 0;
        cancel_requested = 0;
        level_cancel_cb(NULL);
        assert(cancel_requested == admitted_operation);
        assert(strcmp(level_status_text(), "level.cancelling") == 0);
        observed.manual_state = DENEB_MANUAL_CANCELLED;
    } else {
        /* The move finished after the lost Cancel; it must not advance. */
        observed.manual_state = DENEB_MANUAL_COMPLETE;
    }
    active_timer(NULL);
    assert(level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_CANCELLED);
    assert(!level_workflow.moving && !active_timer && level_operation_id == 0);
    assert(strcmp(level_status_text(), "level.cancelled") == 0);
    assert(level_workflow.step_count == 0);
}

static void material_start(void)
{
    change_recorded = false;
    expected_material = "load";
    observed.connected = true;
    observed.nozzle_temp_set = 190;
    observed.nozzle_temp_cur = 190;
    observed.material_sample_ms = lv_tick_get();
    observed.manual_state = DENEB_MANUAL_NONE;
    strcpy(observed.current_req, DENEB_PRINT_REQ_MANUAL_HEATING);
    workflow_move_unconfirmed = workflow_stop_unconfirmed = 0;
    workflow_heat_unconfirmed = workflow_cancelling = 0;
    last_move = hand_steps = DENEB_MATERIAL_WORKFLOW_OP_NONE;
    workflow_status_label = (lv_obj_t *)&timer_handle;
}

/* The first tap only shows what to do by hand, once the change is recorded. */
static void start_move(lv_event_cb_t tap, deneb_material_workflow_op_t op)
{
    unsigned before = material_actions;
    change_recorded = false;
    tap(NULL);
    assert(!workflow_state.moving && hand_steps == op && material_actions == before);
    assert(change_recorded);
    tap(NULL);
    assert(workflow_state.moving && !hand_steps && material_actions == before + 1);
}

static void test_material_heat(void)
{
    material_start();
    observed.nozzle_temp_set = 0;
    observed.current_req[0] = 0;
    deneb_material_workflow_init(&workflow_state);
    deneb_material_workflow_prepare(&workflow_state, DENEB_MATERIAL_WORKFLOW_OP_CHANGE);
    deneb_material_workflow_edit_target(&workflow_state, 190);
    expected_material = "heat";
    material_actions = 0;
    workflow_load_cb(NULL); /* residual heat with no accepted target */
    observed.is_printing = true;
    workflow_set_temp_cb(NULL);
    observed.is_printing = false;
    observed.is_paused = true;
    workflow_set_temp_cb(NULL);
    observed.is_paused = false;
    assert(!material_actions);
    material_rc = -1;
    workflow_set_temp_cb(NULL);
    assert(!workflow_state.target_sent && !strcmp(shown_status, "material.heat_unconfirmed"));
    /* With a part on the plate the head must not move to the front. */
    observed.plate_id = 7;
    workflow_set_temp_cb(NULL);
    assert(material_actions == 1);
    workflow_heat_unconfirmed = 0;
    workflow_update();
    assert(!strcmp(shown_status, "level.plate"));
    observed.plate_id = 0;
    /* A lost request leaves the nozzle cold and nothing to switch off. */
    material_rc = DENEB_COMMAND_UNCONFIRMED;
    admitted_operation = 88;
    workflow_set_temp_cb(NULL);
    assert(workflow_state.moving && workflow_state.target_sent && material_actions == 2);
    assert(!strcmp(shown_status, "material.parking"));
    observed.manual_id = 88;
    observed.manual_state = DENEB_MANUAL_ERROR;
    workflow_update();
    assert(!workflow_state.moving && !workflow_state.target_sent);
    assert(!strcmp(shown_status, "material.heat_unconfirmed"));
    /* Stop during the homing: the nozzle never gets a target. */
    material_rc = abort_rc = 0;
    observed.manual_state = DENEB_MANUAL_NONE;
    deneb_material_workflow_edit_target(&workflow_state, 190);
    admitted_operation = 89;
    workflow_set_temp_cb(NULL);
    observed.manual_id = 89;
    observed.manual_state = DENEB_MANUAL_RUNNING;
    workflow_stop_cb(NULL);
    assert(cancel_requested == 89 && !strcmp(shown_status, "material.cancelling"));
    observed.manual_state = DENEB_MANUAL_CANCELLED;
    workflow_update();
    assert(!workflow_state.moving && !workflow_state.target_sent && material_actions == 3);
    /* The head goes to the front first, then the nozzle heats. */
    deneb_material_workflow_edit_target(&workflow_state, 190);
    admitted_operation = 90;
    workflow_set_temp_cb(NULL);
    assert(workflow_state.target_sent && material_actions == 4);
    observed.manual_id = 90;
    observed.manual_state = DENEB_MANUAL_RUNNING;
    workflow_load_cb(NULL);
    assert(!strcmp(shown_status, "material.parking"));
    observed.nozzle_temp_set = 190;
    workflow_load_cb(NULL);
    assert(!strcmp(shown_status, "material.heating") && workflow_state.moving);
    /* With an earlier target still on, the head moves first all the same. */
    observed.material_phase = DENEB_MATERIAL_PHASE_PARK;
    workflow_load_cb(NULL);
    assert(!strcmp(shown_status, "material.parking"));
    observed.material_phase = DENEB_MATERIAL_PHASE_NONE;
    observed.manual_id = 89; /* the service has not reported this one yet */
    workflow_load_cb(NULL);
    assert(!strcmp(shown_status, "material.parking"));
    observed.manual_id = 90;
    observed.manual_state = DENEB_MANUAL_COMPLETE;
    workflow_update();
    assert(!workflow_state.moving && workflow_state.target_sent);
    observed.nozzle_temp_set = 185;
    strcpy(observed.current_req, DENEB_PRINT_REQ_MANUAL_HEATING);
    workflow_load_cb(NULL);
    observed.nozzle_temp_set = 190;
    observed.nozzle_temp_missing = true;
    workflow_load_cb(NULL);
    observed.nozzle_temp_missing = false;
    observed.nozzle_temp_cur = 180;
    workflow_load_cb(NULL);
    assert(!strcmp(shown_status, "material.heating"));
    observed.nozzle_temp_cur = 216; /* from the last material: cools to the target */
    workflow_load_cb(NULL);
    assert(!strcmp(shown_status, "status.cooling"));
    observed.nozzle_temp_set = 160; /* waiting cannot make this target usable */
    deneb_material_workflow_set_target(&workflow_state, 160, 1);
    workflow_load_cb(NULL);
    assert(!strcmp(shown_status, "material.target_too_low"));
    observed.nozzle_temp_set = 190;
    deneb_material_workflow_set_target(&workflow_state, 190, 1);
    observed.nozzle_temp_cur = 190;
    workflow_load_cb(NULL); /* queued sample from before Set */
    tick += DENEB_STATUS_STALE_MS + 1;
    observed.material_sample_ms = 0;
    workflow_load_cb(NULL);
    assert(!strcmp(shown_status, "status.wait"));
    observed.material_sample_ms = (uint32_t)(lv_tick_get() - DENEB_STATUS_STALE_MS);
    workflow_unload_cb(NULL);
    assert(!strcmp(shown_status, "status.wait"));
    observed.material_sample_ms = lv_tick_get();
    assert(material_actions == 4 && !workflow_state.moving && !workflow_move_unconfirmed);
    assert(!hand_steps);
    deneb_material_workflow_edit_target(&workflow_state, 200);
    workflow_load_cb(NULL);
    assert(!strcmp(shown_status, "material.set_target"));
    deneb_material_workflow_edit_target(&workflow_state, 190);
    assert(material_actions == 4);
    expected_material = "unload";
    admitted_operation = 91;
    /* A print must not count on filament that leaves: no record, no unload. */
    record_rc = -1;
    workflow_unload_cb(NULL);
    workflow_unload_cb(NULL);
    assert(material_actions == 4 && !workflow_state.moving && !workflow_move_unconfirmed);
    assert(!hand_steps && !strcmp(shown_status, "settings.save_failed"));
    record_rc = 0;
    start_move(workflow_unload_cb, DENEB_MATERIAL_WORKFLOW_OP_UNLOAD);
    workflow_set_temp_cb(NULL);
    workflow_load_cb(NULL);
    assert(material_actions == 5);
    observed.manual_id = 91;
    observed.manual_state = DENEB_MANUAL_COMPLETE;
    workflow_update();
    assert(!strcmp(shown_status, "material.replace"));
    expected_material = "cool";
    material_rc = -1;
    workflow_stop_cb(NULL);
    assert(workflow_state.target_sent && !strcmp(shown_status, "material.stop_unconfirmed"));
    material_rc = 0;
    workflow_stop_cb(NULL);
    assert(!workflow_state.target_sent);
}

/* The service turned the unused nozzle off. The page must not wait for its
 * old target, and an ID that was there before Set says nothing about it. */
static void test_material_heat_off(void)
{
    enum { HEATING, STEPS_OPEN, MOVE_REFUSED, STAGES };
    material_start();
    observed.nozzle_temp_set = 0;
    observed.current_req[0] = 0;
    observed.heat_off_id = 1000;
    deneb_material_workflow_init(&workflow_state);
    deneb_material_workflow_prepare(&workflow_state, DENEB_MATERIAL_WORKFLOW_OP_CHANGE);
    deneb_material_workflow_edit_target(&workflow_state, 190);
    material_loads = 0;
    for (int stage = HEATING; stage < STAGES; ++stage) {
        expected_material = "heat";
        material_actions = 0;
        admitted_operation = 70 + stage;
        workflow_set_temp_cb(NULL);
        assert(material_actions == 1 && workflow_state.target_sent);
        observed.manual_id = admitted_operation;
        observed.manual_state = DENEB_MANUAL_RUNNING;
        workflow_update();
        assert(workflow_state.target_sent && workflow_state.moving);
        observed.heat_off_id = 0;
        observed.nozzle_temp_set = observed.nozzle_temp_cur = 190;
        strcpy(observed.current_req, DENEB_PRINT_REQ_MANUAL_HEATING);
        observed.manual_state = DENEB_MANUAL_COMPLETE;
        tick += 1000;
        observed.material_sample_ms = lv_tick_get();
        workflow_update();
        assert(workflow_state.target_sent && !workflow_state.moving);
        nozzle_holds_other = stage != HEATING;
        hotter_target = nozzle_holds_other ? 190 : 0;
        if (stage != HEATING) {
            workflow_load_cb(NULL);
            assert(hand_steps == DENEB_MATERIAL_WORKFLOW_OP_LOAD && material_actions == 1);
        }
        if (stage == MOVE_REFUSED) {
            expected_material = "load";
            material_rc = -1;
            workflow_load_cb(NULL);
            material_rc = 0;
            assert(!strcmp(shown_status, "material.move_unconfirmed"));
        }

        observed.heat_off_id = 2000 + stage;
        observed.nozzle_temp_set = 0;
        observed.current_req[0] = 0;
        workflow_update();
        assert(!workflow_state.target_sent && !hand_steps && !workflow_move_unconfirmed);
        assert(!strcmp(shown_status, stage ? "material.old_hotter" : "material.choose_first"));
        /* No load was confirmed, so the old material still counts. */
        assert(nozzle_holds_other == (stage != HEATING) && !material_loads);
        material_actions = 0;
        workflow_stop_cb(NULL);
        workflow_load_cb(NULL);
        assert(!material_actions && workflow_state.target_temp_c == 190);
    }
    observed.heat_off_id = 0;
}

/* The service ends a load with the nozzle off. Nothing is left to stop. */
static void test_material_load_end(bool early, bool stop_too_late)
{
    material_start();
    deneb_material_workflow_init(&workflow_state);
    deneb_material_workflow_prepare(&workflow_state, DENEB_MATERIAL_WORKFLOW_OP_CHANGE);
    deneb_material_workflow_set_target(&workflow_state, 190, 1);
    nozzle_holds_other = true;
    hotter_target = 190;
    material_loads = 0;
    uint64_t operation = 60 + early + 2 * stop_too_late;
    admitted_operation = operation;
    start_move(workflow_load_cb, DENEB_MATERIAL_WORKFLOW_OP_LOAD);
    unsigned before = material_actions;
    /* A phase that belongs to an earlier operation starts nothing here. */
    observed.manual_id = operation - 1;
    observed.manual_state = DENEB_MANUAL_RUNNING;
    observed.material_phase = DENEB_MATERIAL_PHASE_FEED;
    workflow_load_cb(NULL);
    assert(!strcmp(shown_status, "material.moving"));
    observed.manual_id = operation;
    observed.material_phase = DENEB_MATERIAL_PHASE_PARK;
    workflow_load_cb(NULL);
    assert(!strcmp(shown_status, "material.parking"));
    observed.material_phase = DENEB_MATERIAL_PHASE_NONE;
    workflow_load_cb(NULL);
    assert(!strcmp(shown_status, "material.moving") && material_actions == before);
    observed.material_phase = DENEB_MATERIAL_PHASE_FEED;
    workflow_update();
    assert(!strcmp(shown_status, "material.load_running"));
    if (early) {
        expected_material = "finish";
        material_rc = -1; /* refused: may be tried again */
        workflow_load_cb(NULL);
        assert(!strcmp(shown_status, "material.load_running"));
        material_rc = 0;
        workflow_load_cb(NULL);
        workflow_load_cb(NULL);
        assert(material_actions == before + 2 && !strcmp(shown_status, "material.moving"));
        assert(workflow_operation_id == operation);
    }
    observed.manual_state = DENEB_MANUAL_COMPLETE;
    observed.material_phase = DENEB_MATERIAL_PHASE_NONE;
    observed.nozzle_temp_set = 0;
    observed.current_req[0] = 0;
    if (stop_too_late) {
        abort_rc = -1;
        workflow_stop_cb(NULL);
        abort_rc = 0;
    }
    before = material_actions;
    workflow_update();
    assert(!workflow_state.moving && !workflow_state.target_sent && !workflow_stop_unconfirmed);
    if (!early) {
        /* Nobody has seen the new material yet, so the old one counts. */
        assert(!strcmp(shown_status, "material.loaded_check") && workflow_state.target_temp_c == 190);
        assert(!material_loads && nozzle_holds_other && hotter_target == 190);
        workflow_load_cb(NULL);
    }
    assert(!strcmp(shown_status, "material.loaded") && material_loads == 1);
    assert(!nozzle_holds_other && !hotter_target && !load_unconfirmed);
    poll_material_temperature();
    assert(!proposal_open && workflow_state.target_temp_c == 205);
    workflow_stop_cb(NULL);
    material_workflow_destroy();
    assert(material_actions == before);
}

/* The change of a paused print: the bed is warm and the part is on the plate. */
static void pause_print(void)
{
    material_start();
    observed.is_paused = observed.native_active = true;
    observed.plate_id = 7;
    observed.bed_temp_set = 60;
    observed.nozzle_temp_set = 0;
    observed.change_target = 190;
    strcpy(observed.current_req, "Paused");
    deneb_material_workflow_init(&workflow_state);
    deneb_material_workflow_prepare(&workflow_state, DENEB_MATERIAL_WORKFLOW_OP_CHANGE);
    set_in_pause = false;
    deneb_material_workflow_edit_target(&workflow_state, 180); /* for the selected material */
    proposal_open = false;
    workflow_slider = (lv_obj_t *)&timer_handle;
    workflow_update();
    material_actions = 0;
    cancel_requested = 0;
}

static void end_pause(void)
{
    observed.is_paused = observed.native_active = false;
    observed.plate_id = 0;
    observed.bed_temp_set = 0;
    observed.change_target = 0;
    observed.manual_state = DENEB_MANUAL_NONE;
    workflow_slider = NULL;
}

/* Set, until the service reports the end of the way to the front. */
static void heat_in_pause(uint64_t operation)
{
    expected_material = "heat";
    admitted_operation = operation;
    workflow_set_temp_cb(NULL);
    assert(workflow_state.moving);
    observed.manual_id = operation;
    observed.manual_state = DENEB_MANUAL_RUNNING;
    observed.material_phase = DENEB_MATERIAL_PHASE_PARK;
    workflow_update();
    assert(!strcmp(shown_status, "material.parking"));
    observed.material_phase = DENEB_MATERIAL_PHASE_NONE;
    observed.manual_state = DENEB_MANUAL_COMPLETE;
    observed.nozzle_temp_set = observed.nozzle_temp_cur = 190;
    tick += 1000;
    observed.material_sample_ms = lv_tick_get();
    workflow_update();
    assert(!workflow_state.moving && workflow_state.target_sent);
    assert(!strcmp(shown_status, "material.ready_to_move"));
}

static void test_material_paused(void)
{
    pause_print();
    /* The material of the print has to melt too. */
    assert(workflow_state.target_temp_c == 190 && slider_least == 190 && slider_shown == 190);
    single_step = true; /* the service refuses 1 mm moves */
    workflow_set_temp_cb(NULL);
    assert(!strcmp(shown_status, "material.busy"));
    single_step = false;
    observed.change_target = 0;
    workflow_set_temp_cb(NULL);
    assert(!strcmp(shown_status, "material.not_parked") && !slider_least);
    observed.resume_needs_stop = true;
    workflow_set_temp_cb(NULL);
    assert(!strcmp(shown_status, "print.resume_blocked"));
    observed.resume_needs_stop = false;
    observed.change_target = 190;
    assert(!material_actions);

    heat_in_pause(100);
    expected_material = "unload";
    admitted_operation = 101;
    record_rc = -1; /* no record, no unload */
    workflow_unload_cb(NULL);
    workflow_unload_cb(NULL);
    assert(material_actions == 1 && !hand_steps && !strcmp(shown_status, "settings.save_failed"));
    record_rc = 0;
    start_move(workflow_unload_cb, DENEB_MATERIAL_WORKFLOW_OP_UNLOAD); /* the person tries again */
    assert(material_actions == 2);
    observed.manual_id = 101;
    workflow_update();
    assert(!strcmp(shown_status, "material.replace"));
    expected_material = "load";
    admitted_operation = 102;
    start_move(workflow_load_cb, DENEB_MATERIAL_WORKFLOW_OP_LOAD);
    observed.manual_id = 102;
    observed.nozzle_temp_set = 0;
    material_loads = 0;
    nozzle_holds_other = true;
    workflow_update();
    assert(!strcmp(shown_status, "material.loaded_check") && !workflow_state.target_sent);
    workflow_load_cb(NULL); /* Done: only now the new material counts */
    assert(material_loads == 1 && !nozzle_holds_other && !load_unconfirmed);
    material_workflow_destroy();
    assert(material_actions == 3 && !cancel_requested);
    end_pause();
}

/* The new material, the one still in the nozzle and what the print has melted
 * all have to melt. The suggestion is the highest of the three. */
static void test_material_paused_suggestion(void)
{
    static const struct { int old, print, expected; } cases[] = {
        {0, 190, 205}, {240, 190, 240}, {0, 230, 230}, {240, 230, 240}, {220, 250, 250},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        pause_print();
        observed.change_target = cases[i].print;
        old_temp = cases[i].old;
        strcpy(old_guid, old_temp ? "old" : "");
        propose_temperature();
        poll_material_temperature();
        workflow_update();
        assert(!proposal_open && workflow_state.target_temp_c == cases[i].expected);
        assert(slider_least == cases[i].print && slider_shown == cases[i].expected);
        material_workflow_destroy();
    }
    old_temp = 0;
    old_guid[0] = '\0';
    end_pause();
}

/* Leaving always ends the change. The print stays paused. */
static void test_material_leave_paused(void)
{
    pause_print();
    expected_material = "heat";
    admitted_operation = 110;
    workflow_set_temp_cb(NULL);
    material_workflow_destroy();
    assert(cancel_requested == 110);

    pause_print();
    heat_in_pause(111);
    expected_material = "cool";
    material_workflow_destroy();
    assert(material_actions == 2 && !cancel_requested && !workflow_state.target_sent);

    pause_print();
    heat_in_pause(112);
    expected_material = "load";
    admitted_operation = 113;
    start_move(workflow_load_cb, DENEB_MATERIAL_WORKFLOW_OP_LOAD);
    material_workflow_destroy();
    assert(cancel_requested == 113);
    end_pause();
}

/* The service has ended the change by itself: this page owns nothing any more. */
static void test_material_pause_ended(void)
{
    pause_print();
    heat_in_pause(120);
    expected_material = "load";
    admitted_operation = 121;
    start_move(workflow_load_cb, DENEB_MATERIAL_WORKFLOW_OP_LOAD);
    observed.manual_id = 121;
    observed.manual_state = DENEB_MANUAL_ERROR; /* the nozzle got too cold */
    observed.nozzle_temp_set = 0;
    workflow_update();
    assert(!workflow_state.target_sent && !strcmp(shown_status, "material.heat_unconfirmed"));
    heat_in_pause(122); /* and Set starts again */

    /* Stop from the Web ended the print, first with the nozzle on, then during a load. */
    for (int loading = 0; loading < 2; ++loading) {
        if (loading) {
            pause_print();
            heat_in_pause(123);
            admitted_operation = 124;
            expected_material = "load";
            start_move(workflow_load_cb, DENEB_MATERIAL_WORKFLOW_OP_LOAD);
            observed.manual_id = 124;
            observed.manual_state = DENEB_MANUAL_CANCELLED;
        }
        observed.is_paused = observed.native_active = false;
        observed.change_target = 0;
        observed.nozzle_temp_set = 0;
        workflow_update();
        assert(!workflow_state.target_sent && !strcmp(shown_status, "level.plate"));
        assert(!slider_least && slider_shown == workflow_state.target_temp_c);
    }
    unsigned before = material_actions;
    material_workflow_destroy();
    assert(material_actions == before && !cancel_requested);
    end_pause();
}

static void test_material_ack_requires_token(void)
{
    lv_event_cb_t callbacks[] = {workflow_load_cb, workflow_unload_cb,
                                 workflow_load_cb, workflow_unload_cb};
    const char *actions[] = {"load", "unload", "feed", "retract"};
    workflow_status_label = (lv_obj_t *)&timer_handle;
    for (size_t i = 0; i < sizeof(callbacks) / sizeof(callbacks[0]); ++i) {
        material_start();
        deneb_material_workflow_init(&workflow_state);
        assert(deneb_material_workflow_prepare(
            &workflow_state, DENEB_MATERIAL_WORKFLOW_OP_CHANGE) == 0);
        deneb_material_workflow_set_target(&workflow_state, 190, 1);
        single_step = i >= 2;
        deneb_material_workflow_op_t steps =
            i == 0 ? DENEB_MATERIAL_WORKFLOW_OP_LOAD :
            i == 1 ? DENEB_MATERIAL_WORKFLOW_OP_UNLOAD : DENEB_MATERIAL_WORKFLOW_OP_NONE;
        hand_steps = steps; /* already read */
        change_recorded = steps != DENEB_MATERIAL_WORKFLOW_OP_NONE;
        expected_material = actions[i];
        observed.manual_id = 50;
        admitted_operation = 0; /* no reply token */
        abort_rc = 0;
        material_rc = i ? DENEB_COMMAND_UNCONFIRMED : 0;
        unsigned before = material_actions;
        callbacks[i](NULL);
        uint64_t request = current_request;
        assert(workflow_state.moving && workflow_operation_id == request);
        if (i) { /* a second tap on Load ends the load early */
            callbacks[i](NULL);
            assert(material_actions == before + 1);
        }
        assert(observed.manual_id != request);
        workflow_stop_cb(NULL);
        assert(cancel_requested == request);
        observed.manual_id = request;
        observed.manual_state = DENEB_MANUAL_CANCELLED;
        workflow_update();
        assert(!workflow_state.moving && !workflow_state.target_sent);
        material_rc = 0;
        abort_rc = -1;
        deneb_material_workflow_set_target(&workflow_state, 190, 1);
        admitted_operation = 8 + i;
        observed.manual_state = DENEB_MANUAL_COMPLETE;
        hand_steps = steps;
        callbacks[i](NULL);
        /* The ACK arrives ahead of the publication for the new operation. */
        observed.manual_id = admitted_operation;
        observed.manual_state = DENEB_MANUAL_RUNNING;
        workflow_update();
        assert(workflow_state.moving && workflow_operation_id == admitted_operation);
        if (i == 1) {
            observed.manual_id++;
            workflow_stop_cb(NULL);
            assert(cancel_requested == admitted_operation);
            assert(strcmp(shown_status, "material.stop_unconfirmed") == 0);
            observed.manual_id = admitted_operation;
        }
        observed.manual_state = DENEB_MANUAL_COMPLETE;
        workflow_update();
        assert(!workflow_state.moving);
    }
    single_step = false;
}

enum { STOP_RETRY, LEAVE_AFTER_COMPLETE, LEAVE_BEFORE_COMPLETE };

static void test_material_stop_race_keeps_cooldown(int route)
{
    /* Stop reaches the backend after the move completed: the scoped cancel
     * is rejected, so the heater cleanup it carried never ran. */
    workflow_status_label = (lv_obj_t *)&timer_handle;
    material_start();
    deneb_material_workflow_init(&workflow_state);
    assert(deneb_material_workflow_prepare(
        &workflow_state, DENEB_MATERIAL_WORKFLOW_OP_CHANGE) == 0);
    deneb_material_workflow_set_target(&workflow_state, 190, 1);
    admitted_operation = 20 + (uint64_t)route;
    observed.manual_state = DENEB_MANUAL_NONE;
    expected_material = "unload"; /* a load ends with the nozzle off */
    start_move(workflow_unload_cb, DENEB_MATERIAL_WORKFLOW_OP_UNLOAD);
    observed.manual_id = admitted_operation;
    observed.manual_state = DENEB_MANUAL_RUNNING;
    workflow_update();
    assert(workflow_state.moving);

    expected_material = "cool";
    abort_rc = -1;
    sent_gcode[0] = '\0';
    observed.manual_state = DENEB_MANUAL_COMPLETE;
    if (route == LEAVE_BEFORE_COMPLETE) {
        material_workflow_destroy();
        assert(cancel_requested == admitted_operation);
        assert(strcmp(sent_gcode, "M104 S0") == 0);
        assert(!workflow_state.target_sent);
        return;
    }
    workflow_stop_cb(NULL);
    assert(cancel_requested == admitted_operation);
    /* Completion is observed; no unprompted unscoped command is sent. */
    assert(!workflow_state.moving && workflow_state.target_sent);
    assert(workflow_state.accepted_target_temp_c == 190);
    assert(strcmp(shown_status, "material.stop_unconfirmed") == 0);
    assert(sent_gcode[0] == '\0');

    if (route == LEAVE_AFTER_COMPLETE)
        material_workflow_destroy();
    else
        workflow_stop_cb(NULL);
    assert(strcmp(sent_gcode, "M104 S0") == 0);
    assert(!workflow_state.target_sent);
    if (route == STOP_RETRY)
        assert(strcmp(shown_status, "material.stop_unconfirmed") != 0);
}

enum { OUTAGE_STOP_RUNNING, OUTAGE_LEAVE_RUNNING, OUTAGE_STOP_COMPLETE, OUTAGE_LEAVE_COMPLETE };

static void test_material_status_outage_keeps_ownership(int route)
{
    /* Lost status is not backend evidence that the move or its heater
     * cleanup ended: the operation token and accepted target stay owned. */
    workflow_status_label = (lv_obj_t *)&timer_handle;
    material_start();
    deneb_material_workflow_init(&workflow_state);
    assert(deneb_material_workflow_prepare(
        &workflow_state, DENEB_MATERIAL_WORKFLOW_OP_CHANGE) == 0);
    deneb_material_workflow_set_target(&workflow_state, 190, 1);
    admitted_operation = 30 + (uint64_t)route;
    observed.manual_state = DENEB_MANUAL_NONE;
    expected_material = "unload";
    start_move(workflow_unload_cb, DENEB_MATERIAL_WORKFLOW_OP_UNLOAD);
    observed.manual_id = admitted_operation;
    observed.manual_state = DENEB_MANUAL_RUNNING;
    workflow_update();
    assert(workflow_state.moving);

    expected_material = "cool";
    sent_gcode[0] = '\0';
    cancel_requested = 0;
    abort_rc = 0;
    observed.connected = false;
    workflow_update();
    assert(workflow_state.moving && workflow_operation_id == admitted_operation);
    assert(workflow_state.target_sent && workflow_state.accepted_target_temp_c == 190);

    observed.connected = true;
    if (route == OUTAGE_STOP_RUNNING || route == OUTAGE_LEAVE_RUNNING) {
        /* The service is still running the same operation after recovery. */
        workflow_update();
        assert(workflow_state.moving);
        if (route == OUTAGE_LEAVE_RUNNING)
            material_workflow_destroy();
        else
            workflow_stop_cb(NULL);
        assert(cancel_requested == admitted_operation);
        assert(sent_gcode[0] == '\0');
        if (route == OUTAGE_LEAVE_RUNNING)
            return;
        observed.manual_state = DENEB_MANUAL_CANCELLED;
        workflow_update();
        assert(!workflow_state.moving && !workflow_state.target_sent);
        return;
    }

    observed.manual_state = DENEB_MANUAL_COMPLETE;
    workflow_update();
    assert(!workflow_state.moving);
    assert(workflow_state.target_sent && sent_gcode[0] == '\0');
    if (route == OUTAGE_LEAVE_COMPLETE)
        material_workflow_destroy();
    else
        workflow_stop_cb(NULL);
    assert(cancel_requested == 0);
    assert(strcmp(sent_gcode, "M104 S0") == 0);
    assert(!workflow_state.target_sent);
}

static void test_jog_rejection_feedback(void)
{
    jog_status_label = (lv_obj_t *)&timer_handle;
    observed.manual_state = DENEB_MANUAL_RUNNING;
    home_xy_btn_cb(NULL);
    assert(strcmp(shown_status, "jog.busy") == 0);

    observed.manual_state = DENEB_MANUAL_COMPLETE;
    observed.plate_id = 42;
    home_xy_btn_cb(NULL);
    assert(!strcmp(shown_status, "level.plate"));
    sent_gcode[0] = '\0';
    home_z_btn_cb(NULL);
    assert(!sent_gcode[0] && !strcmp(shown_status, "level.plate"));
    bed_up_btn_cb(NULL);
    assert(!strcmp(shown_status, "level.plate"));
    observed.plate_id = 0;
    macro_rc = -1;
    home_xy_btn_cb(NULL);
    assert(strcmp(shown_status, "jog.unconfirmed") == 0);

    /* The service homed first, or cut the move off at the end of the axis. */
    macro_rc = DENEB_COMMAND_HOMES_FIRST | DENEB_COMMAND_SHORTENED;
    bed_down_btn_cb(NULL);
    assert(!strcmp(shown_format, "Z: jog.homes_end"));
    macro_rc = DENEB_COMMAND_SHORTENED;
    bed_down_btn_cb(NULL);
    assert(!strcmp(shown_format, "Z: jog.end"));
    static const struct { const char *button, *line, *shown; int rc; } jogs[] = {
        {"X+", "G1 X50 F3000", "X: jog.end", DENEB_COMMAND_SHORTENED},
        {"Y-", "G1 Y-50 F3000", "Y: jog.homes", DENEB_COMMAND_HOMES_FIRST},
        {"Z-", "G1 Z-50 F3000", NULL, 0}
    };
    current_step_idx = 2;
    for (size_t i = 0; i < sizeof(jogs) / sizeof(jogs[0]); ++i) {
        jog_event_data = jogs[i].button;
        gcodes_rc = jogs[i].rc;
        bed_up_btn_cb(NULL);
        jog_btn_cb(NULL);
        assert(!strcmp(sent_gcode, jogs[i].line));
        assert(jogs[i].shown ? !strcmp(shown_format, jogs[i].shown) : !*shown_status);
    }
    macro_rc = gcodes_rc = 0;
}

int main(void)
{
    observed.connected = true;
    test_level_plate();
    test_level_instructions();
    test_level_restart();
    test_level_failed_abort(false);
    test_level_failed_abort(true);
    test_material_heat();
    test_material_heat_off();
    test_material_load_end(false, false);
    test_material_load_end(true, false);
    test_material_load_end(false, true);
    test_material_paused();
    test_material_paused_suggestion();
    test_material_leave_paused();
    test_material_pause_ended();
    test_material_ack_requires_token();
    test_material_stop_race_keeps_cooldown(STOP_RETRY);
    test_material_stop_race_keeps_cooldown(LEAVE_AFTER_COMPLETE);
    test_material_stop_race_keeps_cooldown(LEAVE_BEFORE_COMPLETE);
    test_material_status_outage_keeps_ownership(OUTAGE_STOP_RUNNING);
    test_material_status_outage_keeps_ownership(OUTAGE_LEAVE_RUNNING);
    test_material_status_outage_keeps_ownership(OUTAGE_STOP_COMPLETE);
    test_material_status_outage_keeps_ownership(OUTAGE_LEAVE_COMPLETE);
    test_jog_rejection_feedback();
    return 0;
}
