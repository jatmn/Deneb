/* SPDX-License-Identifier: MPL-2.0 */
#include "../../common/tests/fixture_fd.h"
#include "../src/screens/screen_level.c"
/* The lookup of the selected material is done at once here. */
FIXTURE_READING(int run_lookup(pthread_t *thread STUB_UNUSED, const void *attributes STUB_UNUSED,
                               void *(*start)(void *), void *arg),
    start(arg), 0)
#define pthread_create run_lookup
#define pthread_detach(thread) ((void)(thread))
#define set_btn_enabled material_set_btn_enabled
#include "../src/screens/screen_material.c"
#undef set_btn_enabled
#undef pthread_create
#undef pthread_detach
#include "../src/screens/screen_jog.c"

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
OUTPUT_RESPONSE(int, deneb_settings_unconfirm_material, (void), change_recorded, true, record_rc)
static const char *expected_material = "load";
static uint64_t current_request;
OUTPUT_RESPONSE(uint64_t, backend_new_manual_request, (void), current_request,
    admitted_operation ? admitted_operation : (UINT64_C(1) << 63) + 123, current_request)
int backend_send_command(const char *verb, const char *payload)
{
    assert(!strcmp(verb, "MACRO"));
    if (level_macro_timer) {
        COUNT_EVENT(level_sends, level_sent_step = level_workflow.current_step);
        level_sent_previous = level_sent_step == DENEB_BUILDPLATE_LEVEL_STEP_1 ? 0 : observed.manual_id;
        if (level_sent_previous)
            EXPECT_TEXT_EQ(payload, fixture_text(144, "{\"macro\":\"buildplate_level_step2.gcode\",\"previous\":\"%" PRIu64
                "\",\"request\":\"%" PRIu64 "\"}", level_sent_previous, current_request));
        else
            EXPECT_TEXT_EQ(payload, fixture_text(144, "{\"macro\":\"buildplate_level_step1.gcode\",\"request\":\"%"
                PRIu64 "\"}", current_request));
        return macro_rc;
    }
    ++material_actions;
    /* A print has to ask what is loaded before the filament changes. A short
     * move changes nothing. */
    EXPECT_WHEN(!strcmp(expected_material, "unload") || !strcmp(expected_material, "load"), change_recorded);
    EXPECT_WHEN(!strcmp(expected_material, "feed") || !strcmp(expected_material, "retract"), !change_recorded);
    int heat = !strcmp(expected_material, "heat");
    int cool = !strcmp(expected_material, "cool");
    EXPECT_TEXT_EQ(payload, fixture_text(144, "{\"macro\":\"deneb_material\",\"action\":\"%s\",\"target\":%d,"
        "\"previous\":%d,\"request\":\"%" PRIu64 "\"}",
        heat || cool ? "set" : expected_material, cool ? 0 : 190, heat ? 0 : 190,
        current_request));
    if (cool)
        strcpy(sent_gcode, "M104 S0");
    return material_rc;
}
static char loaded_guid[] = "selected", old_guid[8];
CHECKED_RESPONSE(int, deneb_print_profile_read_materials, (deneb_print_profile_materials_t *out), out,
    SAMPLE_TEXT(*out, selected, loaded_guid, older, old_guid), 0)
static int old_temp; /* 0 if the settings do not know it */
STUB_RESPONSE(int, deneb_print_profile_material_print_temp, (const char *guid),
    strcmp(guid, loaded_guid) ? old_temp : 205)

int deneb_print_profile_material_full_name(const char *guid, char *out, size_t size)
{
    bool known = !strcmp(guid, loaded_guid);
    checked_text(out, size, "%s", known ? "Generic PLA" : "");
    return known ? 0 : -1;
}

static unsigned material_loads;
COUNTED_RESPONSE(int, deneb_settings_confirm_load, (void), material_loads, 0)

const printer_state_t *backend_get_state(void) { return &observed; }
int backend_is_ready(void) { return observed.connected && !observed.has_error; }
STUB_RESPONSE(int, backend_manual_action_allowed, (void),
    backend_is_ready() && observed.manual_state != DENEB_MANUAL_RUNNING)
static const char *jog_event_data;
void *lv_event_get_user_data(lv_event_t *e) { (void)e; return (void *)jog_event_data; }
static int gcodes_rc;
CHECKED_RESPONSE(int, backend_send_gcodes, (const char *const *lines, size_t count),
    lines && count == 3 && !strcmp(lines[0], "G91") && !strcmp(lines[2], "G90"),
    fixture_format(sent_gcode, "%s", lines[1]), gcodes_rc)
CHECKED_RESPONSE(int, backend_send_gcode, (const char *line), line && strlen(line) < sizeof(sent_gcode),
    strcpy(sent_gcode, line), 0)
static const char *expected_macro;
CHECKED_RESPONSE(int, backend_send_macro, (const char *macro),
    macro && *macro && expected_macro && !strcmp(macro, expected_macro), expected_macro = NULL, macro_rc)
OUTPUT_RESPONSE(int, backend_cancel_manual, (uint64_t operation), cancel_requested, operation, abort_rc)
const char *locale_get(const char *key) { return key; }
static uint32_t tick = 100;
uint32_t lv_tick_get(void) { return tick; }
void lv_obj_add_state(lv_obj_t *obj, lv_state_t state) { (void)obj; (void)state; }
void lv_obj_remove_state(lv_obj_t *obj, lv_state_t state) { (void)obj; (void)state; }
bool lv_obj_has_state(const lv_obj_t *obj, lv_state_t state) { (void)obj; (void)state; return false; }
char *lv_label_get_text(const lv_obj_t *obj) { (void)obj; return NULL; }
STUB_CALLBACK(lv_label_set_text, (lv_obj_t *obj, const char *text),
    obj && text && (obj == workflow_status_label || obj == jog_status_label), shown_status = text)
static char shown_format[96];
void lv_label_set_text_fmt(lv_obj_t *obj, const char *fmt, ...)
{
    assert(obj && obj == jog_status_label);
    va_list args;
    va_start(args, fmt);
    vsnprintf(shown_format, sizeof(shown_format), fmt, args);
    va_end(args);
}
void lv_obj_set_hidden(lv_obj_t *obj, bool hidden) { (void)obj; (void)hidden; }
void lv_obj_set_height(lv_obj_t *obj, int32_t height) { (void)obj; (void)height; }
void lv_obj_move_to_index(lv_obj_t *obj, int32_t index) { (void)obj; (void)index; }
static int32_t slider_least, slider_shown;
STUB_CALLBACK(lv_slider_set_range, (lv_obj_t *obj STUB_UNUSED, int32_t least, int32_t most),
    most == DENEB_GCODE_MAX_NOZZLE_TEMP_C && least <= most,
    DRIVE_VALUE(slider_least, least, slider_shown = LV_MAX(slider_shown, least)))
int32_t lv_slider_get_min_value(const lv_obj_t *obj) { (void)obj; return slider_least; }
STUB_CALLBACK(lv_slider_set_value, (lv_obj_t *obj STUB_UNUSED, int32_t value, lv_anim_enable_t anim STUB_UNUSED),
    slider_least <= DENEB_GCODE_MAX_NOZZLE_TEMP_C,
    slider_shown = LV_CLAMP(slider_least, value, DENEB_GCODE_MAX_NOZZLE_TEMP_C))
lv_timer_t *lv_timer_create(lv_timer_cb_t cb, uint32_t period STUB_UNUSED, void *data STUB_UNUSED)
{
    if (fail_level_timer && cb == level_macro_timer_cb)
        return NULL;
    active_timer = cb;
    return (lv_timer_t *)&timer_handle;
}
STUB_CALLBACK(lv_timer_delete, (lv_timer_t *timer), timer == (lv_timer_t *)&timer_handle, active_timer = NULL)

/* Record the simulated clock and the operation visible to the workflow.
 * A failure may follow a delayed callback for a different operation. */
#define EXPECT_MOTION(action, effect) do { \
    action; \
    FAIL_FIXTURE_IF(!(effect), "after %s at %u ms (manual %" PRIu64 ", state %d), expected %s\n", \
                    #action, (unsigned)tick, (uint64_t)observed.manual_id, (int)observed.manual_state, #effect); \
} while (0)

FIXTURE_ACTION(void observe_operation(uint64_t id, deneb_manual_state_t state), id,
    SAMPLE_FIELDS(observed, manual_id, id, manual_state, state))

FIXTURE_SEQUENCE(void finish_first_point(uint64_t operation), operation,
    admitted_operation = operation,
    EXPECT_MOTION(level_next_cb(NULL), active_timer && level_sent_step == DENEB_BUILDPLATE_LEVEL_STEP_1);
    CHECK_THEN(!level_sent_previous, observe_operation(admitted_operation, DENEB_MANUAL_COMPLETE));
    EXPECT_MOTION(active_timer(NULL), level_workflow.step_count == 1))

FIXTURE_SEQUENCE(void test_level_plate(void), !active_timer && !level_sends,
    observed.plate_id = 71,
    EXPECT_AFTER(level_next_cb(NULL), !level_sends && !active_timer && !strcmp(level_status_text(), "level.plate"));
    EXPECT_MOTION(INPUT_STEP(observed.plate_id, 0, finish_first_point(90)), level_sends == 1);
    observed.plate_id = 72;
    EXPECT_MOTION(level_next_cb(NULL), level_sends == 1 && !level_previous_id && !level_workflow.step_count);
    CHECK_THEN(!strcmp(level_status_text(), "level.plate"), observed.plate_id = 0))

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
        EXPECT_GIVEN(!(i ? deneb_buildplate_level_workflow_advance(&level_workflow, i) :
                     deneb_buildplate_level_workflow_start(&level_workflow)), !strcmp(level_status_text(), "level.moving"));
        EXPECT_RESULT(deneb_buildplate_level_workflow_complete_move(&level_workflow), 0,
            !strcmp(level_status_text(), i < DENEB_BUILDPLATE_LEVEL_STEP_FINISH ? shown[i] : "level.done"));
    }
    level_workflow = (deneb_buildplate_level_workflow_t){0};
}

FIXTURE_ACTION(void cancel_level(bool leaving_screen), level_previous_id || level_operation_id,
    leaving_screen ? level_destroy() : level_cancel_cb(NULL))

static void test_level_restart(void)
{
    for (unsigned attempt = 0; attempt < 8; ++attempt) {
        const uint64_t start = 100 + attempt * 2;
        finish_first_point(start);
        cancel_requested = 0;
        unsigned before = level_sends;
        if (attempt < 2) {
            cancel_level(attempt == 1);
        } else if (attempt == 2) {
            COUNT_EVENT(observed.manual_id, level_next_cb(NULL));
        } else if (attempt == 3) {
            WITH_OVERRIDE(observed.connected, false, true, level_update());
        } else if (attempt == 5) {
            admitted_operation++;
            EXPECT_AFTER(level_next_cb(NULL), active_timer && level_sent_step == DENEB_BUILDPLATE_LEVEL_STEP_2);
            CHECK_THEN(level_sent_previous == observed.manual_id, cancel_level(false));
            observe_operation(admitted_operation, DENEB_MANUAL_CANCELLED);
            active_timer(NULL);
            ++before;
        } else {
            /* Expiry of this point must not turn a tap on Next into Home. */
            observed.manual_state = DENEB_MANUAL_CANCELLED;
            ADVANCE_WHEN(attempt == 7, observed.manual_id, 1);
            EXPECT_MOTION(attempt == 4 ? level_next_cb(NULL) : level_update(),
                          !strcmp(level_status_text(), attempt == 7 ? "level.failed" : "level.cancelled"));
        }
        const uint64_t expected_cancel = attempt < 2 ? start : attempt == 5 ? start + 1 : 0;
        EXPECT_RESULT(level_sends, before, cancel_requested == expected_cancel);
        assert(level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_CANCELLED);
        assert(!level_workflow.step_count && !level_previous_id && !active_timer);
        assert(level_workflow.current_step == DENEB_BUILDPLATE_LEVEL_STEP_1);
    }
    fail_level_timer = true;
    unsigned before = level_sends;
    EXPECT_MOTION(level_next_cb(NULL), !active_timer && !level_macro_running && level_sends == before);
    CHECK_THEN(!strcmp(level_status_text(), "level.failed"), fail_level_timer = false);
}

static void test_level_failed_abort(bool leaving_screen)
{
    deneb_buildplate_level_workflow_init(&level_workflow);
    DRIVE_VALUE(admitted_operation, 7, observe_operation(admitted_operation + 1, DENEB_MANUAL_NONE));
    macro_rc = leaving_screen ? 0 : DENEB_COMMAND_UNCONFIRMED;
    SNAPSHOT_BEFORE(before, level_sends, level_next_cb(NULL));
    EXPECT_MOTION(level_next_cb(NULL), level_sends == before + 1 && level_operation_id == admitted_operation);
    CHECK_THEN(level_workflow.moving && active_timer, macro_rc = 0);

    SAMPLE_PAIR(observed.manual_state, DENEB_MANUAL_RUNNING, abort_rc, -1);
    cancel_requested = 0;
    cancel_level(leaving_screen);
    /* A failed Cancel RPC is not evidence that the move ended. */
    EXPECT_RESULT(cancel_requested, admitted_operation, level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_MOVING);
    assert(level_operation_id == admitted_operation && active_timer);
    AFTER_OK(strcmp(level_status_text(), "level.cancel_unconfirmed"), observed.manual_id = admitted_operation);
    EXPECT_MOTION(active_timer(NULL), level_workflow.moving && level_operation_id == admitted_operation);

    if (!leaving_screen) {
        /* The same token is still RUNNING: a scoped retry is available. */
        abort_rc = 0;
        EXPECT_MOTION(INPUT_STEP(cancel_requested, 0, cancel_level(false)), cancel_requested == admitted_operation);
        AFTER_OK(strcmp(level_status_text(), "level.cancelling"), observed.manual_state = DENEB_MANUAL_CANCELLED);
    } else {
        /* The move finished after the lost Cancel; it must not advance. */
        observed.manual_state = DENEB_MANUAL_COMPLETE;
    }
    EXPECT_MOTION(active_timer(NULL), level_workflow.state == DENEB_BUILDPLATE_LEVEL_STATE_CANCELLED);
    assert(!level_workflow.moving && !active_timer && level_operation_id == 0);
    EXPECT_STRING(level_status_text(), "level.cancelled", level_workflow.step_count == 0);
}

static void material_start(bool heated)
{
    change_recorded = false;
    expected_material = "load";
    SAMPLE_FIELDS(observed, connected, true, nozzle_temp_set, heated ? 190 : 0);
    SAMPLE_FIELDS(observed, nozzle_temp_cur, 190, material_sample_ms, lv_tick_get());
    observed.manual_state = DENEB_MANUAL_NONE;
    strcpy(observed.current_req, heated ? DENEB_PRINT_REQ_MANUAL_HEATING : "");
    workflow_move_unconfirmed = workflow_stop_unconfirmed = 0;
    workflow_heat_unconfirmed = workflow_cancelling = 0;
    last_move = hand_steps = DENEB_MATERIAL_WORKFLOW_OP_NONE;
    workflow_status_label = (lv_obj_t *)&workflow_status_label;
    deneb_material_workflow_init(&workflow_state);
    CHECK_RETURN(deneb_material_workflow_prepare(&workflow_state, DENEB_MATERIAL_WORKFLOW_OP_CHANGE), ==, 0);
    STEP_WHEN(heated, deneb_material_workflow_set_target(&workflow_state, 190, 1));
}

typedef struct {
    const char *action;
    lv_event_cb_t tap;
    deneb_material_workflow_op_t steps;
} material_tap_t;

static const material_tap_t load_filament = {"load", workflow_load_cb, DENEB_MATERIAL_WORKFLOW_OP_LOAD};
static const material_tap_t unload_filament = {"unload", workflow_unload_cb, DENEB_MATERIAL_WORKFLOW_OP_UNLOAD};

/* The first successful tap only shows what to do by hand. */
static void start_move(material_tap_t move, uint64_t operation, int first_save)
{
    admitted_operation = operation;
    expected_material = move.action;
    unsigned before = material_actions;
    if (first_save) {
        /* No unload without a record, even on a second tap. A retry can proceed. */
        DRIVE_VALUE(record_rc, first_save, RUN_STEPS(2, move.tap(NULL)));
        assert(material_actions == before && !workflow_state.moving && !workflow_move_unconfirmed);
        assert(!hand_steps && !strcmp(shown_status, "settings.save_failed"));
        record_rc = 0;
    }
    change_recorded = false;
    EXPECT_MOTION(move.tap(NULL), !workflow_state.moving && hand_steps == move.steps && material_actions == before);
    assert(change_recorded);
    EXPECT_MOTION(move.tap(NULL), workflow_state.moving && !hand_steps && material_actions == before + 1);
}

FIXTURE_SEQUENCE(void report_operation(uint64_t id, deneb_manual_state_t state), workflow_status_label,
    observe_operation(id, state),
    workflow_update())

FIXTURE_ACTION(void report_motion(deneb_manual_state_t state), observed.manual_id == workflow_operation_id,
    report_operation(observed.manual_id, state))

/* Two successive taps can produce identical feedback. Require a fresh write. */
FIXTURE_SEQUENCE(void expect_response(lv_event_cb_t tap, const char *message), tap && message,
    INPUT_STEP(shown_status, NULL, tap(NULL)),
    CHECK_THEN(shown_status, EXPECT_TEXT_EQ(shown_status, message)))

/* The simulated status or admission result is visible to this tap and
 * remains in effect for later taps until the next report. */
#define EXPECT_RESPONSE_WITH(field, value, tap, message) \
    INPUT_STEP(field, value, expect_response(tap, message))

FIXTURE_ACTION(void try_load_while_parking(void), workflow_state.moving,
    WITH_OVERRIDE(observed.material_phase, DENEB_MATERIAL_PHASE_PARK, DENEB_MATERIAL_PHASE_NONE,
                  expect_response(workflow_load_cb, "material.parking")))

FIXTURE_ACTION(void request_heat(uint64_t operation), operation,
    INPUT_STEP(expected_material, "heat", DRIVE_VALUE(admitted_operation, operation, workflow_set_temp_cb(NULL))))

static void test_material_heat(void)
{
    material_start(false);
    deneb_material_workflow_edit_target(&workflow_state, 190);
    expected_material = "heat";
    DRIVE_VALUE(material_actions, 0, workflow_load_cb(NULL)); /* residual heat with no accepted target */
    WITH_OVERRIDE(observed.is_printing, true, false, workflow_set_temp_cb(NULL));
    WITH_OVERRIDE(observed.is_paused, true, false, workflow_set_temp_cb(NULL));
    assert(!material_actions);
    EXPECT_MOTION(INPUT_STEP(material_rc, -1, workflow_set_temp_cb(NULL)),
                  !workflow_state.target_sent && !strcmp(shown_status, "material.heat_unconfirmed"));
    /* With a part on the plate the head must not move to the front. */
    EXPECT_MOTION(INPUT_STEP(observed.plate_id, 7, workflow_set_temp_cb(NULL)), material_actions == 1);
    EXPECT_MOTION(INPUT_STEP(workflow_heat_unconfirmed, 0, workflow_update()), !strcmp(shown_status, "level.plate"));
    observed.plate_id = 0;
    /* A lost request leaves the nozzle cold and nothing to switch off. */
    material_rc = DENEB_COMMAND_UNCONFIRMED;
    EXPECT_AFTER(request_heat(88), workflow_state.moving && workflow_state.target_sent && material_actions == 2);
    assert(!strcmp(shown_status, "material.parking"));
    EXPECT_MOTION(report_operation(88, DENEB_MANUAL_ERROR), !workflow_state.moving && !workflow_state.target_sent);
    assert(!strcmp(shown_status, "material.heat_unconfirmed"));
    /* Stop during the homing: the nozzle never gets a target. */
    material_rc = abort_rc = 0;
    DRIVE_VALUE(observed.manual_state, DENEB_MANUAL_NONE, deneb_material_workflow_edit_target(&workflow_state, 190));
    request_heat(89);
    observe_operation(89, DENEB_MANUAL_RUNNING);
    EXPECT_AFTER(workflow_stop_cb(NULL), cancel_requested == 89 && !strcmp(shown_status, "material.cancelling"));
    EXPECT_MOTION(report_motion(DENEB_MANUAL_CANCELLED),
                  !workflow_state.moving && !workflow_state.target_sent && material_actions == 3);
    /* The head goes to the front first, then the nozzle heats. */
    deneb_material_workflow_edit_target(&workflow_state, 190);
    EXPECT_MOTION(request_heat(90), workflow_state.target_sent && material_actions == 4);
    observe_operation(90, DENEB_MANUAL_RUNNING);
    expect_response(workflow_load_cb, "material.parking");
    observed.nozzle_temp_set = 190;
    EXPECT_AFTER(expect_response(workflow_load_cb, "material.heating"), workflow_state.moving);
    /* With an earlier target still on, the head moves first all the same. */
    try_load_while_parking();
    /* the service has not reported this one yet */
    EXPECT_RESPONSE_WITH(observed.manual_id, 89, workflow_load_cb, "material.parking");
    EXPECT_MOTION(report_operation(90, DENEB_MANUAL_COMPLETE), !workflow_state.moving && workflow_state.target_sent);
    observed.nozzle_temp_set = 185;
    DRIVE_TEXT(observed.current_req, DENEB_PRINT_REQ_MANUAL_HEATING, workflow_load_cb(NULL));
    observed.nozzle_temp_set = 190;
    WITH_OVERRIDE(observed.nozzle_temp_missing, true, false, workflow_load_cb(NULL));
    EXPECT_RESPONSE_WITH(observed.nozzle_temp_cur, 180, workflow_load_cb, "material.heating");
    /* from the last material: cools to the target */
    EXPECT_RESPONSE_WITH(observed.nozzle_temp_cur, 216, workflow_load_cb, "status.cooling");
    observed.nozzle_temp_set = 160; /* waiting cannot make this target usable */
    deneb_material_workflow_set_target(&workflow_state, 160, 1);
    expect_response(workflow_load_cb, "material.target_too_low");
    DRIVE_VALUE(observed.nozzle_temp_set, 190, deneb_material_workflow_set_target(&workflow_state, 190, 1));
    DRIVE_VALUE(observed.nozzle_temp_cur, 190, workflow_load_cb(NULL)); /* queued sample from before Set */
    tick += DENEB_STATUS_STALE_MS + 1;
    EXPECT_RESPONSE_WITH(observed.material_sample_ms, 0, workflow_load_cb, "status.wait");
    EXPECT_RESPONSE_WITH(observed.material_sample_ms, (uint32_t)(lv_tick_get() - DENEB_STATUS_STALE_MS),
                         workflow_unload_cb, "status.wait");
    observed.material_sample_ms = lv_tick_get();
    assert(material_actions == 4 && !workflow_state.moving && !workflow_move_unconfirmed);
    CHECK_THEN(!hand_steps, deneb_material_workflow_edit_target(&workflow_state, 200));
    expect_response(workflow_load_cb, "material.set_target");
    EXPECT_AFTER(deneb_material_workflow_edit_target(&workflow_state, 190), material_actions == 4);
    start_move(unload_filament, 91, -1);
    workflow_set_temp_cb(NULL);
    EXPECT_MOTION(workflow_load_cb(NULL), material_actions == 5);
    EXPECT_MOTION(report_operation(91, DENEB_MANUAL_COMPLETE), !strcmp(shown_status, "material.replace"));
    expected_material = "cool";
    material_rc = -1;
    EXPECT_MOTION(workflow_stop_cb(NULL), workflow_state.target_sent && !strcmp(shown_status, "material.stop_unconfirmed"));
    EXPECT_MOTION(INPUT_STEP(material_rc, 0, workflow_stop_cb(NULL)), !workflow_state.target_sent);
}

/* A fresh sample one second after the head reaches the front. */
FIXTURE_SEQUENCE(void publish_hot_nozzle(void), workflow_status_label,
    SAMPLE_FIELDS(observed, nozzle_temp_set, 190, nozzle_temp_cur, 190),
    ADVANCE_THEN(tick, 1000, observed.material_sample_ms = lv_tick_get());
    EXPECT_MOTION(workflow_update(), workflow_state.target_sent && !workflow_state.moving))

/* The service turned the unused nozzle off. The page must not wait for its
 * old target, and an ID that was there before Set says nothing about it. */
static void test_material_heat_off(void)
{
    enum { HEATING, STEPS_OPEN, MOVE_REFUSED, STAGES };
    material_start(false);
    DRIVE_VALUE(observed.heat_off_id, 1000, deneb_material_workflow_edit_target(&workflow_state, 190));
    material_loads = 0;
    for (int stage = HEATING; stage < STAGES; ++stage) {
        material_actions = 0;
        EXPECT_MOTION(request_heat(70 + stage), material_actions == 1 && workflow_state.target_sent);
        EXPECT_AFTER(report_operation(admitted_operation, DENEB_MANUAL_RUNNING), workflow_state.target_sent && workflow_state.moving);
        DRIVE_VALUE(observed.heat_off_id, 0, strcpy(observed.current_req, DENEB_PRINT_REQ_MANUAL_HEATING));
        DRIVE_VALUE(observed.manual_state, DENEB_MANUAL_COMPLETE, publish_hot_nozzle());
        SAMPLE_PAIR(nozzle_holds_other, stage != HEATING, hotter_target, nozzle_holds_other ? 190 : 0);
        EXPECT_AFTER_IF(stage != HEATING,
            workflow_load_cb(NULL), hand_steps == DENEB_MATERIAL_WORKFLOW_OP_LOAD && material_actions == 1);
        if (stage == MOVE_REFUSED) {
            expected_material = "load";
            WITH_OVERRIDE(material_rc, -1, 0, workflow_load_cb(NULL));
            assert(!strcmp(shown_status, "material.move_unconfirmed"));
        }

        observed.heat_off_id = 2000 + stage;
        SAMPLE_FIELDS(observed, nozzle_temp_set, 0, current_req[0], 0);
        EXPECT_AFTER(workflow_update(), !workflow_state.target_sent && !hand_steps && !workflow_move_unconfirmed);
        assert(!strcmp(shown_status, stage ? "material.old_hotter" : "material.choose_first"));
        /* No load was confirmed, so the old material still counts. */
        assert(nozzle_holds_other == (stage != HEATING) && !material_loads);
        DRIVE_VALUE(material_actions, 0, workflow_stop_cb(NULL));
        EXPECT_MOTION(workflow_load_cb(NULL), !material_actions && workflow_state.target_temp_c == 190);
    }
    observed.heat_off_id = 0;
}

/* The service ends a load with the nozzle off. Nothing is left to stop. */
static void test_material_load_end(bool early, bool stop_too_late)
{
    material_start(true);
    SAMPLE_PAIR(nozzle_holds_other, true, hotter_target, 190);
    material_loads = 0;
    uint64_t operation = 60 + early + 2 * stop_too_late;
    start_move(load_filament, operation, 0);
    unsigned before = material_actions;
    /* A phase that belongs to an earlier operation starts nothing here. */
    observe_operation(operation - 1, DENEB_MANUAL_RUNNING);
    EXPECT_RESPONSE_WITH(observed.material_phase, DENEB_MATERIAL_PHASE_FEED, workflow_load_cb, "material.moving");
    observed.manual_id = operation;
    try_load_while_parking();
    EXPECT_AFTER(expect_response(workflow_load_cb, "material.moving"), material_actions == before);
    observed.material_phase = DENEB_MATERIAL_PHASE_FEED;
    EXPECT_MOTION(workflow_update(), !strcmp(shown_status, "material.load_running"));
    if (early) {
        expected_material = "finish";
        /* refused: may be tried again */
        EXPECT_RESPONSE_WITH(material_rc, -1, workflow_load_cb, "material.load_running");
        DRIVE_VALUE(material_rc, 0, workflow_load_cb(NULL));
        EXPECT_AFTER(workflow_load_cb(NULL), material_actions == before + 2 && !strcmp(shown_status, "material.moving"));
        assert(workflow_operation_id == operation);
    }
    SAMPLE_FIELDS(observed, manual_state, DENEB_MANUAL_COMPLETE, material_phase, DENEB_MATERIAL_PHASE_NONE);
    SAMPLE_FIELDS(observed, nozzle_temp_set, 0, current_req[0], 0);
    STEP_WHEN(stop_too_late, WITH_OVERRIDE(abort_rc, -1, 0, workflow_stop_cb(NULL)));
    before = material_actions;
    EXPECT_AFTER(workflow_update(), !workflow_state.moving && !workflow_state.target_sent && !workflow_stop_unconfirmed);
    if (!early) {
        /* Nobody has seen the new material yet, so the old one counts. */
        assert(!strcmp(shown_status, "material.loaded_check") && workflow_state.target_temp_c == 190);
        CHECK_THEN(!material_loads && nozzle_holds_other && hotter_target == 190, workflow_load_cb(NULL));
    }
    assert(!strcmp(shown_status, "material.loaded") && material_loads == 1);
    assert(!nozzle_holds_other && !hotter_target && !load_unconfirmed);
    EXPECT_MOTION(poll_material_temperature(), !proposal_open && workflow_state.target_temp_c == 205);
    workflow_stop_cb(NULL);
    EXPECT_MOTION(material_workflow_destroy(), material_actions == before);
}

/* The change of a paused print: the bed is warm and the part is on the plate. */
static void pause_print(void)
{
    material_start(false);
    observed.is_paused = observed.native_active = true;
    DRIVE_VALUE(observed.plate_id, 7, SAMPLE_FIELDS(observed, bed_temp_set, 60, change_target, 190));
    strcpy(observed.current_req, "Paused");
    DRIVE_VALUE(set_in_pause, false, deneb_material_workflow_edit_target(&workflow_state, 180)); /* for the selected material */
    proposal_open = false;
    workflow_slider = (lv_obj_t *)&workflow_slider;
    workflow_update();
    SAMPLE_PAIR(material_actions, 0, cancel_requested, 0);
}

FIXTURE_SEQUENCE(void end_pause(void), observed.plate_id == 7,
    observed.is_paused = observed.native_active = false,
    DRIVE_VALUE(observed.plate_id, 0, SAMPLE_FIELDS(observed, bed_temp_set, 0, change_target, 0));
    observed.manual_state = DENEB_MANUAL_NONE;
    workflow_slider = NULL)

/* Set, until the service reports the end of the way to the front. */
FIXTURE_SEQUENCE(void heat_in_pause(uint64_t operation), operation && observed.is_paused,
    EXPECT_MOTION(request_heat(operation), workflow_state.moving),
    observe_operation(operation, DENEB_MANUAL_RUNNING);
    EXPECT_MOTION(INPUT_STEP(observed.material_phase, DENEB_MATERIAL_PHASE_PARK, workflow_update()),
                  !strcmp(shown_status, "material.parking"));
    SAMPLE_FIELDS(observed, material_phase, DENEB_MATERIAL_PHASE_NONE, manual_state, DENEB_MANUAL_COMPLETE);
    EXPECT_AFTER(publish_hot_nozzle(), !strcmp(shown_status, "material.ready_to_move")))

static void test_material_paused(void)
{
    pause_print();
    /* The material of the print has to melt too. */
    assert(workflow_state.target_temp_c == 190 && slider_least == 190 && slider_shown == 190);
    /* the service refuses 1 mm moves */
    EXPECT_RESPONSE_WITH(single_step, true, workflow_set_temp_cb, "material.busy");
    SAMPLE_PAIR(single_step, false, observed.change_target, 0);
    EXPECT_MOTION(workflow_set_temp_cb(NULL), !strcmp(shown_status, "material.not_parked") && !slider_least);
    EXPECT_RESPONSE_WITH(observed.resume_needs_stop, true, workflow_set_temp_cb, "print.resume_blocked");
    SAMPLE_FIELDS(observed, resume_needs_stop, false, change_target, 190);
    assert(!material_actions);

    EXPECT_MOTION(heat_in_pause(100), material_actions == 1);
    EXPECT_MOTION(start_move(unload_filament, 101, -1), material_actions == 2);
    EXPECT_MOTION(INPUT_STEP(observed.manual_id, 101, workflow_update()), !strcmp(shown_status, "material.replace"));
    start_move(load_filament, 102, 0);
    SAMPLE_FIELDS(observed, manual_id, 102, nozzle_temp_set, 0);
    SAMPLE_PAIR(material_loads, 0, nozzle_holds_other, true);
    EXPECT_AFTER(workflow_update(), !strcmp(shown_status, "material.loaded_check") && !workflow_state.target_sent);
    /* Done: only now the new material counts */
    EXPECT_MOTION(workflow_load_cb(NULL), material_loads == 1 && !nozzle_holds_other && !load_unconfirmed);
    EXPECT_MOTION(material_workflow_destroy(), material_actions == 3 && !cancel_requested);
    end_pause();
}

/* The new material, the one still in the nozzle and what the print has melted
 * all have to melt. The suggestion is the highest of the three. */
static void test_material_paused_suggestion(void)
{
    FOR_FIXTURE_ROWS(i, cases, (static const struct { int old, print, expected; }),
        {0, 190, 205}, {240, 190, 240}, {0, 230, 230}, {240, 230, 240}, {220, 250, 250},
    ) {
        pause_print();
        SAMPLE_PAIR(observed.change_target, cases[i].print, old_temp, cases[i].old);
        DRIVE_TEXT(old_guid, old_temp ? "old" : "", propose_temperature());
        poll_material_temperature();
        EXPECT_MOTION(workflow_update(), !proposal_open && workflow_state.target_temp_c == cases[i].expected);
        CHECK_THEN(slider_least == cases[i].print && slider_shown == cases[i].expected, material_workflow_destroy());
    }
    old_temp = 0;
    old_guid[0] = '\0';
    end_pause();
}

/* Leaving always ends the change. The print stays paused. */
FIXTURE_SEQUENCE(void load_in_pause(uint64_t heat, uint64_t load), heat && load && heat != load,
    pause_print(),
    heat_in_pause(heat);
    start_move(load_filament, load, 0))

static void test_material_leave_paused(void)
{
    pause_print();
    request_heat(110);
    EXPECT_MOTION(material_workflow_destroy(), cancel_requested == 110);

    pause_print();
    heat_in_pause(111);
    expected_material = "cool";
    EXPECT_AFTER(material_workflow_destroy(), material_actions == 2 && !cancel_requested && !workflow_state.target_sent);

    load_in_pause(112, 113);
    EXPECT_MOTION(material_workflow_destroy(), cancel_requested == 113);
    end_pause();
}

/* The service has ended the change by itself: this page owns nothing any more. */
static void test_material_pause_ended(void)
{
    load_in_pause(120, 121);
    observe_operation(121, DENEB_MANUAL_ERROR); /* the nozzle got too cold */
    observed.nozzle_temp_set = 0;
    EXPECT_AFTER(workflow_update(), !workflow_state.target_sent && !strcmp(shown_status, "material.heat_unconfirmed"));
    heat_in_pause(122); /* and Set starts again */

    /* Stop from the Web ended the print, first with the nozzle on, then during a load. */
    for (int loading = 0; loading < 2; ++loading) {
        if (loading) {
            load_in_pause(123, 124);
            observe_operation(124, DENEB_MANUAL_CANCELLED);
        }
        observed.is_paused = observed.native_active = false;
        SAMPLE_FIELDS(observed, change_target, 0, nozzle_temp_set, 0);
        EXPECT_MOTION(workflow_update(), !workflow_state.target_sent && !strcmp(shown_status, "level.plate"));
        assert(!slider_least && slider_shown == workflow_state.target_temp_c);
    }
    unsigned before = material_actions;
    EXPECT_MOTION(material_workflow_destroy(), material_actions == before && !cancel_requested);
    end_pause();
}

FIXTURE_SEQUENCE(void start_running_unload(uint64_t operation), operation,
    material_start(true),
    start_move(unload_filament, operation, 0); /* a load ends with the nozzle off */
    EXPECT_MOTION(report_operation(admitted_operation, DENEB_MANUAL_RUNNING), workflow_state.moving);
    expected_material = "cool";
    sent_gcode[0] = '\0')

static void test_material_ack_requires_token(void)
{
    FOR_FIXTURE_ROWS(i, moves, (const material_tap_t),
        load_filament, unload_filament,
        {"feed", workflow_load_cb, DENEB_MATERIAL_WORKFLOW_OP_NONE},
        {"retract", workflow_unload_cb, DENEB_MATERIAL_WORKFLOW_OP_NONE}) {
        material_start(true);
        hand_steps = moves[i].steps; /* already read */
        SAMPLE_PAIR(single_step, hand_steps == DENEB_MATERIAL_WORKFLOW_OP_NONE, change_recorded, !single_step);
        expected_material = moves[i].action;
        SAMPLE_PAIR(observed.manual_id, 50, admitted_operation, 0); /* no reply token */
        abort_rc = 0;
        material_rc = moves[i].steps == DENEB_MATERIAL_WORKFLOW_OP_LOAD ? 0 : DENEB_COMMAND_UNCONFIRMED;
        SNAPSHOT_BEFORE(before, material_actions, moves[i].tap(NULL));
        FIXTURE_RESULT(uint64_t request, current_request, workflow_state.moving && workflow_operation_id == request);
        if (moves[i].steps != DENEB_MATERIAL_WORKFLOW_OP_LOAD) { /* a second tap on Load ends the load early */
            EXPECT_AFTER(moves[i].tap(NULL), material_actions == before + 1);
        }
        CHECK_THEN(observed.manual_id != request, EXPECT_MOTION(workflow_stop_cb(NULL), cancel_requested == request));
        EXPECT_AFTER(report_operation(request, DENEB_MANUAL_CANCELLED), !workflow_state.moving && !workflow_state.target_sent);
        DRIVE_PAIR(material_rc, 0, abort_rc, -1, deneb_material_workflow_set_target(&workflow_state, 190, 1));
        SAMPLE_PAIR(admitted_operation, 8 + i, observed.manual_state, DENEB_MANUAL_COMPLETE);
        DRIVE_VALUE(hand_steps, moves[i].steps, moves[i].tap(NULL));
        /* The ACK arrives ahead of the publication for the new operation. */
        report_operation(admitted_operation, DENEB_MANUAL_RUNNING);
        assert(workflow_state.moving && workflow_operation_id == admitted_operation);
        if (moves[i].steps == DENEB_MATERIAL_WORKFLOW_OP_UNLOAD) {
            observed.manual_id++;
            EXPECT_MOTION(workflow_stop_cb(NULL), cancel_requested == admitted_operation);
            AFTER_OK(strcmp(shown_status, "material.stop_unconfirmed"), observed.manual_id = admitted_operation);
        }
        EXPECT_MOTION(report_motion(DENEB_MANUAL_COMPLETE), !workflow_state.moving);
    }
    single_step = false;
}

FIXTURE_ACTION(void stop_or_leave(bool leave), workflow_status_label,
    leave ? material_workflow_destroy() : workflow_stop_cb(NULL))

FIXTURE_ACTION(void expect_cooldown(void), !strcmp(expected_material, "cool"),
    EXPECT_STRING(sent_gcode, "M104 S0", !workflow_state.target_sent))

/* Stop reaches the backend after completion. The rejected scoped cancel
 * did not cool the nozzle. Leaving before the reply must still cool it. */
enum { STOP_RETRY, LEAVE_AFTER_COMPLETE, LEAVE_BEFORE_COMPLETE };

static void test_material_stop_race(int route)
{
    start_running_unload(20 + (uint64_t)route);
    SAMPLE_PAIR(abort_rc, -1, observed.manual_state, DENEB_MANUAL_COMPLETE);
    EXPECT_MOTION(stop_or_leave(route == LEAVE_BEFORE_COMPLETE), cancel_requested == admitted_operation);
    if (route != LEAVE_BEFORE_COMPLETE) {
        assert(!workflow_state.moving && workflow_state.target_sent);
        assert(workflow_state.accepted_target_temp_c == 190);
        EXPECT_STRING(shown_status, "material.stop_unconfirmed", sent_gcode[0] == '\0');
        stop_or_leave(route == LEAVE_AFTER_COMPLETE);
    }
    expect_cooldown();
    EXPECT_WHEN(route == STOP_RETRY, strcmp(shown_status, "material.stop_unconfirmed") != 0);
}

/* Lost status keeps the operation token and the accepted target owned.
 * Check both recovery states with the same two ways of leaving a move. */
static void test_material_status_outage(uint64_t operation, bool complete, bool leave)
{
    start_running_unload(operation);
    SAMPLE_PAIR(cancel_requested, 0, abort_rc, 0);
    observed.connected = false;
    EXPECT_MOTION(workflow_update(), workflow_state.moving && workflow_operation_id == admitted_operation);
    assert(workflow_state.target_sent && workflow_state.accepted_target_temp_c == 190);

    DRIVE_VALUE(observed.connected, true, complete ? report_motion(DENEB_MANUAL_COMPLETE) : workflow_update());
    EXPECT_FLAG(workflow_state.moving, !complete, workflow_state.target_sent && sent_gcode[0] == '\0');
    EXPECT_MOTION(stop_or_leave(leave), cancel_requested == (complete ? 0 : admitted_operation));
    if (complete) {
        expect_cooldown();
    } else {
        assert(sent_gcode[0] == '\0');
        EXPECT_AFTER_IF(!leave,
            report_motion(DENEB_MANUAL_CANCELLED), !workflow_state.moving && !workflow_state.target_sent);
    }
}

/* A tap may send exactly one named macro and must write its own feedback. */
FIXTURE_SEQUENCE(void expect_jog_macro(lv_event_cb_t tap, const char *file, int reply, const char *message),
    tap && file,
    expected_macro = file,
    macro_rc = reply;
    if (reply > 0) {
        DRIVE_VALUE(shown_format[0], '\0', EXPECT_MOTION(tap(NULL), !strcmp(shown_format, message)));
    } else
        expect_response(tap, message);
    assert(!expected_macro))

static void test_jog_rejection_feedback(void)
{
    jog_status_label = (lv_obj_t *)&jog_status_label;
    EXPECT_RESPONSE_WITH(observed.manual_state, DENEB_MANUAL_RUNNING, home_xy_btn_cb, "jog.busy");

    observed.manual_state = DENEB_MANUAL_COMPLETE;
    EXPECT_RESPONSE_WITH(observed.plate_id, 42, home_xy_btn_cb, "level.plate");
    DRIVE_VALUE(sent_gcode[0], '\0', EXPECT_AFTER(expect_response(home_z_btn_cb, "level.plate"), !sent_gcode[0]));
    expect_response(bed_up_btn_cb, "level.plate");
    observed.plate_id = 0;
    expect_jog_macro(home_xy_btn_cb, "home_and_center_head.gcode", -1, "jog.unconfirmed");

    /* The service homed first, or cut the move off at the end of the axis. */
    expect_jog_macro(bed_down_btn_cb, "move_buildplate_down.gcode",
                     DENEB_COMMAND_HOMES_FIRST | DENEB_COMMAND_SHORTENED, "Z: jog.homes_end");
    expect_jog_macro(bed_down_btn_cb, "move_buildplate_down.gcode", DENEB_COMMAND_SHORTENED, "Z: jog.end");
    current_step_idx = 2;
    FOR_FIXTURE_ROWS(i, jogs, (static const struct { const char *button, *line, *shown; int rc; }),
        {"X+", "G1 X50 F3000", "X: jog.end", DENEB_COMMAND_SHORTENED},
        {"Y-", "G1 Y-50 F3000", "Y: jog.homes", DENEB_COMMAND_HOMES_FIRST},
        {"Z-", "G1 Z-50 F3000", NULL, 0}
    ) {
        jog_event_data = jogs[i].button;
        gcodes_rc = jogs[i].rc;
        expect_jog_macro(bed_up_btn_cb, "move_buildplate_up.gcode", DENEB_COMMAND_SHORTENED, "Z: jog.end");
        shown_format[0] = sent_gcode[0] = '\0';
        EXPECT_MOTION(INPUT_STEP(shown_status, NULL, jog_btn_cb(NULL)), !strcmp(sent_gcode, jogs[i].line));
        EXPECT_BRANCH(jogs[i].shown, !strcmp(shown_format, jogs[i].shown), shown_status && !*shown_status);
    }
    macro_rc = gcodes_rc = 0;
}

int main(void)
{
    DRIVE_VALUE(observed.connected, true, test_level_plate());
    test_level_instructions();
    test_level_restart();
    test_level_failed_abort(false);
    test_level_failed_abort(true);
    test_material_heat();
    test_material_heat_off();
    test_material_load_end(false, false);
    test_material_load_end(true, false);
    test_material_load_end(false, true);
    CHECK_FD_CASES(test_material_paused, test_material_paused_suggestion, test_material_leave_paused,
                   test_material_pause_ended, test_material_ack_requires_token);
    for (int route = STOP_RETRY; route <= LEAVE_BEFORE_COMPLETE; ++route)
        test_material_stop_race(route);
    for (int complete = 0; complete <= 1; ++complete)
        for (int leave = 0; leave <= 1; ++leave)
            test_material_status_outage(30 + 2 * complete + leave, complete, leave);
    test_jog_rejection_feedback();
}
