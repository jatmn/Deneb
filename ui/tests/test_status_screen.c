/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "../src/screens/screen_status.c"
#include "command_format.h"
#ifndef DENEB_STATUS_ONLY
#include "../src/screens/screen_error.c"
#define WAIT_KEY "status.wait"
#else
#define WAIT_KEY "status.preparing"
#endif

#include <assert.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static printer_state_t observed;
static unsigned pauses;
static unsigned resumes;
static unsigned stops;
static int reply;
static bool stopping, heating;
static bool lose_link;
static unsigned flushes;

#ifdef DENEB_IMAGE_ADMIN
static unsigned history_opens;
void open_lan_history(lv_event_t *e) { (void)e; history_opens++; }
static bool typing;
bool network_editor_open(void) { return typing; }
#endif

const printer_state_t *backend_get_state(void) { return &observed; }
void backend_poll(void) { if (lose_link) observed.connected = false; }
int backend_has_active_print_context(void)
{
    return observed.is_printing || observed.is_paused;
}
deneb_print_context_flags_t backend_get_print_display_context(char *out, size_t size)
{
    snprintf(out, size, "%s", observed.filename);
    return (deneb_print_context_flags_t){
        .has_active_context = backend_has_active_print_context(),
        .has_stoppable_context = backend_has_stoppable_print_context(),
    };
}
int backend_has_stoppable_print_context(void) { return heating || backend_has_active_print_context(); }
int backend_has_abort_print_context(void) { return stopping || deneb_print_req_is_abort(observed.current_req); }
int backend_is_stop_print_inflight(void) { return stopping; }
int backend_pause_print(void) { pauses++; return reply; }
int backend_resume_print(void) { resumes++; return reply; }
int backend_stop_print(void)
{
    stops++;
    stopping = reply >= 0 && reply != DENEB_COMMAND_NOTHING_STOPPED;
    return reply;
}

static void assert_no_job_details(void)
{
    assert(!lv_obj_is_visible(material_label) && !lv_obj_is_visible(time_total_label));
    assert(!strcmp(lv_label_get_text(time_left_label), "--:--"));
}

static unsigned flush_delay, slow_pages, slow_renders;

static lv_obj_t *slow_create(void)
{
    lv_tick_inc(250);
    return lv_obj_create(lv_screen_active());
}

/* The screen manager's warnings go to the log socket, not syslog(). */
ssize_t __wrap_sendto(int fd, const void *buf, size_t len, int flags,
                      const struct sockaddr *to, socklen_t size)
{
    (void)fd;
    (void)to;
    (void)size;
    char prefix[32], line[80];
    int tag = snprintf(prefix, sizeof(prefix), "deneb-ui[%d]: ", (int)getpid());
    int header = 20 + tag;
    assert(!flags && len > (size_t)header && len - (size_t)header < sizeof(line));
    /* Priority, the 16-byte timestamp logd drops, then the tag. */
    assert(!memcmp(buf, "<28>", 4) && ((const char *)buf)[19] == ' ');
    assert(!memcmp((const char *)buf + 20, prefix, (size_t)tag));
    memcpy(line, (const char *)buf + header, len - (size_t)header);
    line[len - (size_t)header] = '\0';
    if (!strcmp(line, "slow render 250 ms"))
        slow_renders++;
    else {
        assert(!strcmp(line, "slow page 250 ms"));
        slow_pages++;
    }
    return (ssize_t)len;
}

static void flush_frame(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    (void)pixels;
    flushes++;
    lv_tick_inc(flush_delay);
    flush_delay = 0;
    lv_display_flush_ready(display);
}

static void tick(lv_display_t *display)
{
    lv_tick_inc(250);
    lv_timer_handler();
    lv_refr_now(display);
}

static void assert_label(lv_obj_t *label, const char *text)
{
    if (strcmp(lv_label_get_text(label), text))
        fprintf(stderr, "Expected %s, got %s\n", text, lv_label_get_text(label));
    assert(strcmp(lv_label_get_text(label), text) == 0);
}

#ifndef DENEB_STATUS_ONLY
static lv_obj_t *material_page(void) { return lv_obj_create(NULL); }
const screen_ops_t screen_material = {.name = "menu.material", .create = material_page};
const screen_ops_t screen_material_confirm = {.name = "material.change", .create = material_page};
extern const screen_ops_t screen_stop;
bool stop_screen_close_if_over(void);

static bool asking(void)
{
    return !strcmp(screen_mgr_current_name(), screen_stop.name);
}

static lv_obj_t *button_with(lv_obj_t *parent, const char *text)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(parent); ++i) {
        lv_obj_t *child = lv_obj_get_child(parent, (int32_t)i);
        lv_obj_t *found = lv_obj_check_type(child, &lv_label_class) &&
                          lv_obj_check_type(parent, &lv_button_class) &&
                          lv_obj_is_visible(child) &&
                          !strcmp(lv_label_get_text(child), text) ? parent : button_with(child, text);
        if (found)
            return found;
    }
    return NULL;
}

static void answer(const char *text)
{
    assert(asking());
    lv_obj_t *button = button_with(lv_screen_active(), text);
    assert(button && !lv_obj_has_state(button, LV_STATE_DISABLED));
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
}

/* Stop ends nothing before the answer. The question belongs to the job it
 * was asked for and closes with it. */
/* A pause offers the material, and the three buttons share the row. */
static void check_pause_buttons(lv_display_t *display)
{
    static const char *const languages[] = {"en", "de", "en-1337", "en-pirate", "fr", "nl", "zh-Hans"};
    observed = (printer_state_t){.connected = true, .is_printing = true, .filename = "pause.gcode"};
    tick(display);
    lv_obj_update_layout(lv_screen_active());
    assert(lv_obj_is_hidden(material_btn) && lv_obj_get_width(stop_btn) == 150);
    observed.is_printing = false;
    observed.is_paused = true;
    for (size_t i = 0; i < sizeof(languages) / sizeof(*languages); ++i) {
        assert(!locale_set(languages[i]));
        screen_mgr_rebuild_stack();
        tick(display);
        lv_obj_update_layout(lv_screen_active());
        lv_obj_t *const buttons[] = {pause_resume_btn, material_btn, stop_btn};
        int32_t end = -1;
        for (int b = 0; b < 3; ++b) {
            lv_area_t button, text;
            lv_obj_get_coords(buttons[b], &button);
            lv_obj_get_coords(lv_obj_get_child(buttons[b], 0), &text);
            assert(lv_obj_is_visible(buttons[b]) && button.x1 > end && button.x2 < 320);
            assert(text.x1 >= button.x1 + 6 && text.x2 <= button.x2 - 6);
            assert(!lv_obj_has_state(buttons[b], LV_STATE_DISABLED));
            end = button.x2;
        }
    }
    unsigned before = resumes;
    lv_obj_send_event(material_btn, LV_EVENT_CLICKED, NULL);
    assert(!strcmp(screen_mgr_current_name(), screen_material.name));
    screen_mgr_pop();

    /* A hot nozzle: the change is still open. */
    observed.nozzle_temp_set = 230;
    tick(display);
    assert(lv_obj_has_state(pause_resume_btn, LV_STATE_DISABLED));
    observed.nozzle_temp_set = 0;
    observed.needs_load = true;
    tick(display);
    assert(lv_obj_has_state(pause_resume_btn, LV_STATE_DISABLED));
    assert(!lv_obj_has_state(material_btn, LV_STATE_DISABLED));
    assert_label(file_label, locale_get("print.load_first"));
    lv_obj_send_event(pause_resume_btn, LV_EVENT_CLICKED, NULL);
    assert(resumes == before);
    observed.needs_load = false;
    tick(display);
    /* The change is still ending: a refusal without a question, which is over
     * with the next status. */
    const char *page = screen_mgr_current_name();
    reply = DENEB_COMMAND_CHANGING;
    for (int tries = 1; tries <= 2; ++tries) {
        lv_obj_send_event(pause_resume_btn, LV_EVENT_CLICKED, NULL);
        assert(resumes == before + tries && screen_mgr_current_name() == page);
        tick(display);
        assert(lv_obj_has_state(pause_resume_btn, LV_STATE_DISABLED));
        assert(!strncmp(lv_label_get_text(file_label), locale_get("print.resume"),
                        strlen(locale_get("print.resume"))));
        observed.last_update_ms += 250;
        tick(display);
        assert(!lv_obj_has_state(pause_resume_btn, LV_STATE_DISABLED));
        assert_label(file_label, observed.filename);
    }
    /* Now the service asks what was loaded. That is no failure, and Resume stays. */
    reply = DENEB_COMMAND_MATERIAL;
    lv_obj_send_event(pause_resume_btn, LV_EVENT_CLICKED, NULL);
    reply = 0;
    assert(resumes == before + 3);
    assert(!strcmp(screen_mgr_current_name(), screen_material_confirm.name));
    screen_mgr_pop();
    tick(display);
    assert(!lv_obj_has_state(pause_resume_btn, LV_STATE_DISABLED));
    assert_label(file_label, observed.filename);
    resumes = before;
    observed.connected = false;
    tick(display);
    assert(lv_obj_is_hidden(material_btn));
}

static void check_stop_question(lv_display_t *display)
{
    lv_obj_send_event(stop_btn, LV_EVENT_CLICKED, NULL);
    lv_obj_t *stop = button_with(lv_screen_active(), "print.stop");
    lv_obj_t *back = button_with(lv_screen_active(), "stop.back");
    lv_area_t tapped, yes;
    lv_obj_update_layout(lv_screen_active());
    lv_obj_get_coords(stop_btn, &tapped);
    lv_obj_get_coords(stop, &yes);
    assert(yes.x2 < tapped.x1 && lv_obj_get_x(back) > lv_obj_get_x(stop));
    tick(display);
    assert(!stop_screen_close_if_over());
    answer("stop.back");
    assert(!asking() && !stops);

    lv_obj_send_event(stop_btn, LV_EVENT_CLICKED, NULL);
    bool printing = observed.is_printing;
    observed.is_printing = false;
    assert(stop_screen_close_if_over() && !asking());
    observed.is_printing = printing;
    tick(display);

    lv_obj_send_event(stop_btn, LV_EVENT_CLICKED, NULL);
    observed.has_error = true;
    assert(stop_screen_close_if_over() && !asking());
    observed.has_error = false;
    tick(display);

    lv_obj_send_event(stop_btn, LV_EVENT_CLICKED, NULL);
    char uuid[sizeof(observed.uuid)];
    memcpy(uuid, observed.uuid, sizeof(uuid));
    strcpy(observed.uuid, "next job");
    answer("print.stop");
    assert(!asking() && !stops);
    memcpy(observed.uuid, uuid, sizeof(uuid));
    tick(display);

    /* A printer that does not answer gets no Stop, and the page stays. */
    lv_obj_send_event(stop_btn, LV_EVENT_CLICKED, NULL);
    lose_link = true;
    answer("print.stop");
    lose_link = false;
    assert(asking() && !stop_screen_close_if_over() && !stops);
    assert(lv_obj_has_state(button_with(lv_screen_active(), "print.stop"), LV_STATE_DISABLED));
    observed.connected = true;
    tick(display);
    tick(display);
}

static unsigned acknowledgements;
static int ack_result;

int backend_ack_file_refusal(uint64_t id)
{
    assert(id == UINT64_MAX && id == observed.file_refusal_id);
    acknowledgements++;
    return ack_result;
}

/* The text card of the refusal page: the reason, then the hint. */
static lv_obj_t *refusal_line(lv_obj_t *ack, int line)
{
    lv_obj_t *card = lv_obj_get_child(lv_obj_get_parent(ack), 0);
    return lv_obj_get_child(lv_obj_get_child(card, 0), line);
}

static lv_obj_t *open_refusal(void)
{
    lv_obj_send_event(state_badge, LV_EVENT_CLICKED, NULL);
    assert(!strcmp(screen_mgr_current_name(), "refusal.title"));
    lv_obj_t *page = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_t *ack = lv_obj_get_child(page, -1);
    assert_label(refusal_line(ack, 0), observed.error_detail);
    assert_label(lv_obj_get_child(ack, 0), "refusal.ack");
    assert(lv_obj_get_y(ack) + lv_obj_get_height(ack) <= lv_obj_get_content_height(page));
    return ack;
}

static void check_refusal(lv_display_t *display)
{
    printer_state_t idle = observed;
    observed.has_error = true;
    strcpy(observed.error_key, "command_fault");
    strcpy(observed.error_category, "command");
    strcpy(observed.error_detail, "Line 21: unreviewed G-code");
    tick(display);
    lv_obj_send_event(state_badge, LV_EVENT_CLICKED, NULL);
    assert(!strcmp(screen_mgr_current_name(), "error.title")); /* No ID. */
    screen_mgr_pop();

    observed.file_refusal_id = 123;
    tick(display);
    lv_obj_t *ack = open_refusal();
    observed.file_refusal_id = UINT64_MAX; /* Identical text, different check. */
    lv_obj_send_event(ack, LV_EVENT_CLICKED, NULL);
    assert(screen_mgr_depth() == 1 && !acknowledgements);
    ack = open_refusal();
    observed.connected = false;
    tick(display);
    assert(screen_mgr_depth() == 1 && !acknowledgements);
    observed.connected = true;
    tick(display);
    ack = open_refusal();
    assert(!lv_obj_has_state(ack, LV_STATE_DISABLED));
    screen_mgr_pop();
    assert(observed.has_error && !acknowledgements);

    ack = open_refusal();
    ack_result = DENEB_COMMAND_UNCONFIRMED;
    lv_obj_send_event(ack, LV_EVENT_CLICKED, NULL);
    tick(display);
    assert_label(refusal_line(ack, 1), "refusal.unconfirmed");
    lv_obj_send_event(ack, LV_EVENT_CLICKED, NULL);
    screen_mgr_pop();
    ack = open_refusal();
    assert(lv_obj_has_state(ack, LV_STATE_DISABLED) && acknowledgements == 1);
    observed.last_update_ms++;
    tick(display);
    assert(lv_obj_has_state(ack, LV_STATE_DISABLED) && acknowledgements == 1);
    screen_mgr_pop();
    ack = open_refusal();
    ack_result = DENEB_COMMAND_STALE;
    lv_obj_send_event(ack, LV_EVENT_CLICKED, NULL);
    assert_label(refusal_line(ack, 1), "refusal.failed");
    observed.last_update_ms++;
    screen_mgr_pop();
    ack = open_refusal();
    ack_result = 0;
    lv_obj_send_event(ack, LV_EVENT_CLICKED, NULL);
    tick(display);
    assert_label(refusal_line(ack, 1), "refusal.wait");
    assert(observed.has_error && acknowledgements == 3);
    observed.file_refusal_id = 0;
    strcpy(observed.error_key, "thermal_fault");
    strcpy(observed.error_category, "thermal");
    tick(display);
    assert(screen_mgr_depth() == 1 && observed.has_error);
    lv_obj_send_event(state_badge, LV_EVENT_CLICKED, NULL);
    assert(!strcmp(screen_mgr_current_name(), "error.title"));
    screen_mgr_pop();
    assert(observed.has_error && acknowledgements == 3);
    observed = idle;
    tick(display);
    assert(screen_mgr_depth() == 1 && !pauses && !resumes && !stops);
}
#endif

#ifndef DENEB_STATUS_ONLY
static lv_obj_t *plain_page(void) { return lv_obj_create(lv_screen_active()); }

static void report(const char *key, const char *category, const char *detail, uint64_t refusal)
{
    observed.has_error = true;
    observed.file_refusal_id = refusal;
    strcpy(observed.error_key, key);
    strcpy(observed.error_category, category);
    strcpy(observed.error_detail, detail);
}

/* One pass of the panel loop, then the pages' own refresh. */
static bool poll_fault(lv_display_t *display)
{
    bool moved = fault_screen_poll(screen_mgr_current_name());
    tick(display);
    return moved;
}

static bool showing(const char *name) { return !strcmp(screen_mgr_current_name(), name); }

static lv_indev_state_t finger = LV_INDEV_STATE_RELEASED;
static void read_finger(lv_indev_t *input, lv_indev_data_t *data)
{
    (void)input;
    data->state = finger;
}

static void open_details(const char *title)
{
    lv_obj_send_event(state_badge, LV_EVENT_CLICKED, NULL);
    assert(showing(title));
}

/* A report counts as seen once its page shows it, whatever opened that page.
 * Here the operator opens and closes it between two checks of the loop. */
static void check_seen_reports(lv_display_t *display)
{
    report("thermal_fault", "thermal", "Error:BED_MAXTEMP_ERROR", 0);
    open_details("error.title");
    screen_mgr_pop();
    assert(!poll_fault(display) && screen_mgr_depth() == 1);
    report("thermal_fault", "thermal", "Error:BED_MINTEMP_ERROR", 0);
    assert(poll_fault(display) && showing("error.title"));

    /* The open page shows a second fault, but not yet a third. */
    report("endstop_fault", "motion", "Error:Z_ENDSTOP_ERROR", 0);
    tick(display);
    screen_mgr_pop();
    assert(!poll_fault(display) && screen_mgr_depth() == 1);
    open_details("error.title");
    report("endstop_fault", "motion", "Error:XY_ENDSTOP_ERROR", 0);
    screen_mgr_pop();
    assert(poll_fault(display) && showing("error.title"));
    screen_mgr_pop();

    /* A refusal stays seen while its ID is withheld and after that. */
    report("command_fault", "command", "M206 on line 3", 9);
    open_details("refusal.title");
    screen_mgr_pop();
    assert(!poll_fault(display) && screen_mgr_depth() == 1);
    observed.file_refusal_id = 0;
    open_details("error.title");
    screen_mgr_pop();
    assert(!poll_fault(display));
    observed.file_refusal_id = 9;
    assert(!poll_fault(display) && screen_mgr_depth() == 1);

    /* The ID can also arrive while the fault page shows the refusal. */
    report("command_fault", "command", "M207 on line 4", 0);
    open_details("error.title");
    observed.file_refusal_id = 10;
    assert(poll_fault(display) && showing("refusal.title") && screen_mgr_depth() == 2);
    screen_mgr_pop();
    assert(!poll_fault(display) && screen_mgr_depth() == 1);

    /* A lost link, not the operator, closes this one. */
    observed.file_refusal_id = 11;
    open_details("refusal.title");
    observed.connected = false;
    tick(display);
    assert(screen_mgr_depth() == 1);
    observed.connected = true;
    assert(poll_fault(display) && showing("refusal.title"));
    screen_mgr_pop();
}

/* The panel loop opens each fault and refusal once, over any page. */
static void check_fault_poll(lv_display_t *display)
{
    static const screen_ops_t below = {.name = "below", .create = plain_page, .show_back = true};
    printer_state_t idle = observed;
    unsigned sent = acknowledgements;
    screen_mgr_push(&below);
    assert(!poll_fault(display) && showing("below"));

    /* A fault without any text is still a fault. */
    report("", "", "", 0);
    assert(poll_fault(display) && showing("error.title") && screen_mgr_depth() == 3);
    assert(poll_fault(display) && screen_mgr_depth() == 3); /* Holds other prompts. */
    screen_mgr_pop();
    assert(!poll_fault(display) && showing("below"));

    /* Another fault opens. While its page is open, it shows what is new. */
    report("endstop_fault", "motion", "Error:Z_ENDSTOP_ERROR", 0);
    assert(poll_fault(display) && showing("error.title"));
    report("endstop_fault", "motion", "Error:XY_ENDSTOP_ERROR", 0);
    assert(poll_fault(display) && screen_mgr_depth() == 3);
    assert_label(er_desc_label, "Error:XY_ENDSTOP_ERROR");
    screen_mgr_pop();
    assert(!poll_fault(display) && showing("below"));

    /* A lost link is not a new fault. The fault ending is. */
    observed.connected = false;
    assert(!poll_fault(display));
    observed.connected = true;
    assert(!poll_fault(display) && showing("below"));
    observed.has_error = false;
    assert(!poll_fault(display));
    observed.has_error = true;
    assert(poll_fault(display) && showing("error.title"));
    screen_mgr_pop();

    /* A refusal replaces an open fault page. Its page closes with it, and
     * comes back after a lost link unless the operator closed it. */
    report("storage_fault", "storage", "failed to open job file", 0);
    assert(poll_fault(display) && showing("error.title"));
    report("command_fault", "command", "M204 on line 21", 5);
    assert(poll_fault(display) && showing("refusal.title") && screen_mgr_depth() == 3);
    observed.connected = false;
    assert(poll_fault(display) && showing("below"));
    assert(!poll_fault(display));
    observed.connected = true;
    assert(poll_fault(display) && showing("refusal.title"));
    screen_mgr_pop();
    observed.connected = false;
    assert(!poll_fault(display));
    observed.connected = true;
    assert(!poll_fault(display) && showing("below"));

    /* The ID is withheld while a heater is on. The same text with a new ID
     * is a new refusal. */
    observed.file_refusal_id = 0;
    assert(!poll_fault(display));
    observed.file_refusal_id = 5;
    assert(!poll_fault(display) && showing("below"));
    observed.file_refusal_id = 6;
    assert(poll_fault(display) && showing("refusal.title"));
    report("thermal_fault", "thermal", "Error:HEATER_ERROR:0", 0);
    assert(poll_fault(display) && showing("below"));
    assert(poll_fault(display) && showing("error.title"));
    screen_mgr_pop();

    screen_mgr_pop();
    check_seen_reports(display);
    screen_mgr_push(&below);

    /* Wait for a lifted finger, the end of typing and room on the stack. */
    lv_indev_t *input = lv_indev_create();
    lv_indev_set_type(input, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(input, read_finger);
    lv_indev_set_display(input, display);
    finger = LV_INDEV_STATE_PRESSED;
    tick(display);
    report("marlin_fault", "firmware", "Error:POSITION_ERROR", 0);
    assert(!poll_fault(display) && showing("below"));
    finger = LV_INDEV_STATE_RELEASED;
    tick(display);
    typing = true;
    assert(!poll_fault(display) && showing("below"));
    typing = false;
    while (screen_mgr_depth() < SCREEN_STACK_MAX)
        screen_mgr_push(&below);
    assert(!poll_fault(display) && showing("below"));
    screen_mgr_pop();
    assert(poll_fault(display) && showing("error.title") && screen_mgr_depth() == SCREEN_STACK_MAX);
    lv_indev_delete(input);

    while (screen_mgr_depth() > 1)
        screen_mgr_pop();
    observed = idle;
    assert(!poll_fault(display));
    assert(acknowledgements == sent && !pauses && !resumes && !stops);
}
#endif

static void check_job_details(lv_display_t *display)
{
    static const struct { const char *code, *total, *left; } languages[] = {
        {"en", "Total", "Left"}, {"de", "Gesamt", "Rest"},
        {"en-1337", "T0t4l", "L3ft"}, {"en-pirate", "Voyage", "To go"},
        {"fr", "Total", "Reste"}, {"nl", "Totaal", "Nog"},
        {"zh-Hans", "从开始到完成", "待完成"},
    };
    observed.time_total = 2147483647;
    strcpy(observed.job_material, "PETG");
    for (size_t i = 0; i < sizeof(languages) / sizeof(languages[0]); ++i) {
        assert(!locale_set(languages[i].code));
        screen_mgr_rebuild_stack();
        tick(display);
        lv_obj_t *values[] = {material_label, time_total_label, time_left_label};
        const char *captions[] = {locale_get("menu.material"), languages[i].total, languages[i].left};
        lv_area_t card, previous;
        lv_obj_get_content_coords(lv_obj_get_parent(lv_obj_get_parent(material_label)), &card);
        lv_obj_get_coords(bed_temp_label, &previous);
        for (size_t j = 0; j < 3; ++j) {
            lv_obj_t *caption = lv_obj_get_child(lv_obj_get_parent(values[j]), 0);
            assert_label(caption, captions[j]);
            lv_area_t key, value;
            lv_obj_get_coords(caption, &key);
            lv_obj_get_coords(values[j], &value);
            assert(lv_obj_is_visible(values[j]) && lv_obj_is_visible(caption));
            assert(key.x1 >= card.x1 && key.x2 < value.x1 && value.x2 <= card.x2);
            assert(previous.y2 < key.y1 && previous.y2 < value.y1);
            assert(key.y2 <= card.y2 && value.y2 <= card.y2);
            previous = value;
        }
        assert_label(material_label, "PETG");
        assert_label(time_total_label, "596523:14:07");
        assert_label(time_left_label, "1:01:06");
    }
    locale_deinit();
    screen_mgr_rebuild_stack();
    observed.time_total = 0;
    observed.job_material[0] = 0;
    tick(display);
    assert_label(material_label, "--");
    assert_label(time_total_label, "--:--");
    assert_label(time_left_label, "1:01:06");
}

#ifdef DENEB_STATUS_ONLY
/* The notice and its button share one row. Both follow the language. */
static void check_notice(lv_display_t *display)
{
    static const struct { const char *code, *notice, *run, *offline, *last; } languages[] = {
        {"en", "Deneb RAM test - status only", "Run checks", "Offline", "Last reported temperatures"},
        {"de", "Deneb RAM-Test - nur Status", "Prüfen", "Offline", "Letzte Temperaturwerte"},
        {"en-1337", "Deneb RAM t3st - st4tus 0nly", "Run ch3cks", "0ffl1n3", "L4st r3p0rt3d t3mp5"},
        {"en-pirate", "Deneb RAM test - lookout only", "Inspect ship", "Lost at sea", "Last temperatures"},
        {"fr", "Test RAM Deneb - état seul", "Tester", "Hors ligne", "Dernières températures"},
        {"nl", "Deneb RAM-test - alleen status", "Controleren", "Offline", "Laatst gemelde temperaturen"},
        {"zh-Hans", "Deneb RAM 测试 - 仅显示状态", "开始检查", "离线", "上次温度"},
    };
    printer_state_t saved = observed;
    for (size_t i = 0; i < sizeof(languages) / sizeof(languages[0]); ++i) {
        assert(!locale_set(languages[i].code));
        screen_mgr_rebuild_stack();
        tick(display);
        lv_obj_t *checks = lv_obj_get_child(status_screen, -1);
        lv_obj_t *notice = lv_obj_get_child(checks, 0), *run = lv_obj_get_child(checks, 1);
        assert_label(notice, languages[i].notice);
        assert_label(lv_obj_get_child(run, 0), languages[i].run);
        lv_obj_update_layout(status_screen);
        assert(lv_obj_get_width(notice) <= lv_obj_get_x(run));
        assert(lv_obj_get_width(lv_obj_get_child(run, 0)) <= lv_obj_get_content_width(run));

        observed = (printer_state_t){.connected = true, .has_error = true};
        strcpy(observed.error_key, "controller_unavailable");
        tick(display);
        assert_label(state_label, languages[i].offline);
        strcpy(observed.error_key, "thermal_fault");
        tick(display);
        assert_label(file_label, languages[i].last);
        observed = saved;
    }
    locale_deinit();
    screen_mgr_rebuild_stack();
    tick(display);
}
#endif

static void assert_steady(lv_display_t *display)
{
    /* Finish any style transition from entering this state before sampling. */
    tick(display);
    flushes = 0;
    for (int i = 0; i < 20; i++) {
        float jitter = i % 2 ? -0.04f : 0.04f;
        if (observed.connected)
            observed.nozzle_temp_cur += jitter;
        if (observed.is_printing)
            observed.progress += jitter;
        tick(display);
    }
    assert(flushes == 0);
}

#ifndef DENEB_STATUS_ONLY
/* Keep the report open across changes. Connect-v1 controller messages
 * and printsvc errors can share a category without sharing a remedy. */
static void check_fault_updates(lv_display_t *display)
{
    static const struct {
        const char *key, *category, *detail, *heading, *advice;
    } reports[] = {
        {"thermal_fault", "thermal", "Error:EXTRUDER_MAXTEMP_ERROR:0", "ER201  thermal_fault", "error.nozzle"},
        {"thermal_fault", "thermal", "Error: EXTRUDER_MINTEMP_ERROR:0: stopped", "ER201  thermal_fault", "error.nozzle"},
        {"thermal_fault", "thermal", "Error:HEATER_ERROR:0", "ER202  thermal_fault", "error.heater"},
        {"thermal_fault", "thermal", "Error:BED_MAXTEMP_ERROR", "ER203  thermal_fault", "error.bed"},
        {"endstop_fault", "motion", "Error:Z_ENDSTOP_ERROR: stuck", "ER204  endstop_fault", "error.z"},
        {"endstop_fault", "motion", "Error:XY_ENDSTOP_ERROR: broken", "ER205  endstop_fault", "error.xy"},
        {"marlin_fault", "firmware", "Error:POSITION_ERROR", "ER206  marlin_fault", "error.position"},
        {"serial_fault", "serial", "Error:SERIAL_INPUT_TIMEOUT", "ER207  serial_fault", "error.serial"},
        {"marlin_fault", "firmware", "Error:I2C_COMM_ERROR", "ER208  marlin_fault", "error.electronics"},
        {"marlin_fault", "firmware", "Error:PCB INIT: POWERFAIL", "ER209  marlin_fault", "error.electronics"},
        {"marlin_fault", "firmware", "Error:24V power check failed", "ER210  marlin_fault", "error.power"},
        {"marlin_fault", "firmware", "Error:I2C_BED_COMM_ERROR", "ER211  marlin_fault", "error.sensor_link"},
        {"thermal_fault", "thermal", "Error:EXTRUDER_MAXTEMP_ERROR:1", "thermal_fault", "error.thermal"},
        {"thermal_fault", "thermal", "Error:BED_MAXTEMP_ERROR_EXTRA", "thermal_fault", "error.thermal"},
        {"controller_unverified", "firmware", "No matching controller firmware receipt", "controller_unverified", "error.unverified"},
        {"controller_stopped", "firmware", "controller has stopped itself and ignores moves", "controller_stopped", "error.stopped"},
        {"command_fault", "command", "Error:BED_MAXTEMP_ERROR", "command_fault", "error.command"},
        {"storage_fault", "storage", "failed to open job file", "storage_fault", "error.storage"},
        {"bed_timeout", "heating", "build plate did not reach 110 C within 30 minutes", "bed_timeout", "error.slow_bed"},
        {"nozzle_timeout", "heating", "nozzle did not reach 210 C within 3 minutes", "nozzle_timeout", "error.slow_nozzle"},
        {"job_unreadable", "storage", "job stream read failed", "job_unreadable", "error.storage"},
        {"marlin_fault", "firmware", "Error:unknown stop", "marlin_fault", "error.firmware"},
        {"", "", "", "status.error", "error.other"},
    };
    for (size_t i = 0; i < sizeof(reports) / sizeof(reports[0]); ++i) {
        strcpy(observed.error_key, reports[i].key);
        strcpy(observed.error_category, reports[i].category);
        strcpy(observed.error_detail, reports[i].detail);
        tick(display);
        assert_label(er_code_label, reports[i].heading);
        assert(!lv_obj_get_scroll_y(lv_obj_get_parent(er_desc_label)));
        assert_label(er_desc_label, reports[i].detail);
        assert_label(er_action_label, reports[i].advice);
    }
    observed.connected = false;
    tick(display);
    assert_label(er_code_label, "status.lost");
    assert_label(er_desc_label, "");
    assert_label(er_action_label, "error.lost");
    observed.connected = true;
    observed.has_error = false;
    tick(display);
    assert_label(er_code_label, "error.cleared");
    assert_label(er_action_label, "error.recheck");
    observed.has_error = true;
    strcpy(observed.error_key, "endstop_fault");
    strcpy(observed.error_category, "motion");
    tick(display);
    assert_label(er_action_label, "error.motion");
    assert_steady(display);
}
#endif

int main(void)
{
    static uint16_t draw_buffer[320 * 40];

    lv_init();
    deneb_fonts_init();
    lv_display_t *display = lv_display_create(320, 240);
    assert(display);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, draw_buffer, NULL, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_frame);
    screen_mgr_init();
    screen_mgr_push(&screen_status);
#ifdef DENEB_IMAGE_ADMIN
    deneb_remote_attempt("/api/v1/print_job", "PUT", true);
    tick(display);
    assert(!lv_obj_is_hidden(remote_badge) && lv_obj_is_clickable(remote_badge));
    lv_obj_send_event(remote_badge, LV_EVENT_CLICKED, NULL);
    assert(history_opens == 1 && !pauses && !resumes && !stops);
    assert(!unlink(DENEB_ACTIVITY_PATH));
    tick(display);
    assert(lv_obj_is_hidden(remote_badge));
#endif
    assert_label(state_label, WAIT_KEY);
    assert_label(file_label, "status.no_file");
    assert_label(progress_label, "0%");
#ifdef DENEB_STATUS_ONLY
    assert(!pause_resume_btn && !stop_btn);
    lv_obj_t *checks = lv_obj_get_child(status_screen, -1);
    assert_label(lv_obj_get_child(checks, 0), "preview.status_only");
    assert_label(lv_obj_get_child(lv_obj_get_child(checks, 1), 0), "preview.run_checks");
    lv_obj_update_layout(status_screen);
    assert(lv_obj_get_width(lv_obj_get_child(checks, 0)) <= lv_obj_get_x(lv_obj_get_child(checks, 1)));
    assert(lv_obj_get_y(checks) + lv_obj_get_height(checks) <= lv_obj_get_content_height(status_screen));
#else
    assert(lv_obj_has_state(pause_resume_btn, LV_STATE_DISABLED));
    assert(lv_obj_has_state(stop_btn, LV_STATE_DISABLED));
#endif
    tick(display);
    assert_label(state_label, WAIT_KEY);
    assert_label(nozzle_temp_label, "-- / --");
    assert_steady(display);

    observed.connected = true;
    observed.nozzle_temp_cur = 21.2f;
    tick(display);
    assert_label(state_label, "status.idle");
    assert_label(nozzle_temp_label, "21 / 0 \u00b0C");
#ifndef DENEB_STATUS_ONLY
    check_refusal(display);
    check_fault_poll(display);
#endif
    observed.nozzle_temp_cur = 21.4f;
    assert_steady(display);

    /* The service can be connected before it has opened the controller. */
    observed.has_error = true;
    strcpy(observed.error_key, "controller_unverified");
    observed.nozzle_temp_missing = observed.bed_temp_missing = true;
    tick(display);
    assert_label(nozzle_temp_label, "-- / --");
    assert_label(bed_temp_label, "-- / --");
    assert_steady(display);
    observed.bed_temp_missing = false;
    tick(display);
    assert_label(nozzle_temp_label, "-- / --");
    assert_label(bed_temp_label, "0 / 0 \u00b0C");
    observed.nozzle_temp_missing = false;
    observed.bed_temp_missing = true;
    tick(display);
    assert_label(nozzle_temp_label, "21 / 0 \u00b0C");
    assert_label(bed_temp_label, "-- / --");
    observed.bed_temp_missing = observed.has_error = false;
    observed.error_key[0] = 0;
    tick(display);
    assert_label(bed_temp_label, "0 / 0 \u00b0C");

#ifdef DENEB_STATUS_ONLY
    observed.has_error = true;
    strcpy(observed.error_key, "controller_unavailable");
    tick(display);
    assert_label(state_label, "status.offline");
    assert_label(nozzle_temp_label, "-- / --");
    assert_label(bed_temp_label, "-- / --");
    strcpy(observed.error_key, "thermal_fault");
    observed.bed_temp_cur = 19.2f;
    tick(display);
    assert_label(state_label, "status.error");
    assert_label(file_label, "preview.last_temps");
    assert_label(nozzle_temp_label, "21 / 0 \u00b0C");
    assert_label(bed_temp_label, "19 / 0 \u00b0C");
    assert_steady(display);
    observed.has_error = false;
    observed.error_key[0] = 0;
    tick(display);
    assert_label(file_label, "status.no_file");
    assert_label(state_label, "status.idle");
    assert_label(nozzle_temp_label, "21 / 0 \u00b0C");
#endif
    observed.is_printing = true;
    observed.nozzle_temp_cur = 197.2f;
    observed.nozzle_temp_set = 205.0f;
    observed.bed_temp_cur = 61.2f;
    observed.bed_temp_set = 65.0f;
    observed.progress = 42.1f;
    observed.time_left = 3666;
    strcpy(observed.filename, "calibration.ufp");
    tick(display);
    assert_label(state_label, "status.printing");
    assert_label(file_label, "calibration.ufp");
    assert_label(time_left_label, "1:01:06");
    assert_label(progress_label, "42%");
    assert(lv_bar_get_value(progress_bar) == 42);
#ifdef DENEB_STATUS_ONLY
    assert(!pause_resume_btn && !stop_btn);
    assert(pauses == 0 && resumes == 0 && stops == 0);
#else
    assert(!lv_obj_has_state(pause_resume_btn, LV_STATE_DISABLED));
    assert(!lv_obj_has_state(stop_btn, LV_STATE_DISABLED));
#endif
    check_job_details(display);
#ifdef DENEB_STATUS_ONLY
    check_notice(display);
#endif
    observed.time_total = 7200;
    strcpy(observed.job_material, "Extra long imported material profile");
    tick(display);
    assert(strstr(lv_label_get_text(material_label), "..."));
    assert_label(time_total_label, "2:00:00");
    observed.progress = 42.9f;
    observed.nozzle_temp_cur = 197.4f;
    assert_steady(display);

    observed.progress = 43.0f;
    observed.nozzle_temp_cur = 197.6f;
    observed.time_left--;
    tick(display);
    assert_label(nozzle_temp_label, "198 / 205 \u00b0C");
    assert_label(progress_label, "43%");
    assert(lv_bar_get_value(progress_bar) == 43);
    assert_label(time_left_label, "1:01:05");

#ifndef DENEB_STATUS_ONLY
    assert(lv_obj_is_hidden(cloud_badge));
    strcpy(observed.cloud_job_id, "fixture");
    tick(display);
    assert(!lv_obj_is_hidden(cloud_badge));
    assert(lv_obj_is_hidden(warning_btn));
    strcpy(observed.job_warning, "M204 on line 12: acceleration kept after the job; "
                                 "2 lines outside the reviewed command set");
    tick(display);
    assert(!lv_obj_is_hidden(warning_btn));
    assert(lv_obj_get_y(warning_btn) >= lv_obj_get_y(cloud_badge) + lv_obj_get_height(cloud_badge));
    assert_label(state_label, "status.printing");
    assert(!lv_obj_has_state(stop_btn, LV_STATE_DISABLED));
    lv_obj_send_event(warning_btn, LV_EVENT_CLICKED, NULL);
    assert(!strcmp(screen_mgr_current_name(), "status.job_warning"));
    assert_label(warning_text, observed.job_warning);
    screen_mgr_pop();
    assert(!pauses && !resumes && !stops && !lv_obj_is_hidden(warning_btn));
    lv_obj_send_event(warning_btn, LV_EVENT_CLICKED, NULL);
    observed.has_error = true;
    strcpy(observed.error_key, "thermal_fault");
    strcpy(observed.error_category, "thermal");
    memset(observed.error_detail, 'W', sizeof(observed.error_detail) - 1);
    tick(display);
    assert(screen_mgr_depth() == 1 && lv_obj_is_hidden(warning_btn));
    assert_no_job_details();
    assert_label(state_label, "error.details");
    assert(lv_obj_has_state(pause_resume_btn, LV_STATE_DISABLED));
    assert(!lv_obj_has_state(stop_btn, LV_STATE_DISABLED));
    lv_obj_send_event(state_badge, LV_EVENT_CLICKED, NULL);
    assert(screen_mgr_depth() == 2);
    assert_label(er_code_label, "thermal_fault");
    assert_label(er_desc_label, observed.error_detail);
    assert_label(er_action_label, "error.thermal");
    lv_obj_update_layout(error_screen);
    lv_obj_t *card = lv_obj_get_child(error_screen, 0);
    lv_obj_t *dismiss = lv_obj_get_child(card, -1);
    assert(lv_obj_get_y(dismiss) + lv_obj_get_height(dismiss) <= lv_obj_get_content_height(card));
    lv_obj_t *body = lv_obj_get_parent(er_desc_label);
    assert(lv_obj_get_y(er_action_label) < lv_obj_get_y(er_desc_label));
    lv_obj_scroll_to_y(body, 8, LV_ANIM_OFF);
    int scrolled = lv_obj_get_scroll_y(body);
    tick(display);
    assert(scrolled > 0 && lv_obj_get_scroll_y(body) == scrolled);
    check_fault_updates(display);
    lv_obj_send_event(dismiss, LV_EVENT_CLICKED, NULL);
    assert(screen_mgr_depth() == 1 && observed.has_error);
    assert(!pauses && !resumes && !stops);
    observed.has_error = false;
#endif
    observed.connected = false;
    tick(display);
    assert_no_job_details();
#ifndef DENEB_STATUS_ONLY
    assert_label(state_label, "status.lost");
    assert_label(file_label, "status.unknown_job");
    assert(lv_obj_is_hidden(cloud_badge));
    assert(lv_obj_is_hidden(warning_btn));
    observed.connected = true;
    observed.is_printing = false;
    observed.progress = 0;
    tick(display);
    assert_label(state_label, "status.idle");
    assert_label(file_label, "status.unknown_job");
    assert(lv_obj_is_hidden(cloud_badge));
    assert(lv_obj_is_hidden(warning_btn));
    observed.job_warning[0] = 0;
    lv_tick_inc(10000);
    tick(display);
    observed.is_printing = true;
    observed.progress = 43.0f;
    observed.cloud_job_id[0] = 0;
#endif
    assert_label(file_label, "status.no_file");
    assert_label(progress_label, "0%");
    assert(lv_bar_get_value(progress_bar) == 0);
    observed.connected = true;
    tick(display);
    assert_label(file_label, "calibration.ufp");
    assert_label(progress_label, "43%");
    assert(lv_bar_get_value(progress_bar) == 43);

    lv_obj_set_height(file_label, 14);
    memset(observed.filename, 'W', sizeof(observed.filename) - 1);
    tick(display);
    assert(strstr(lv_label_get_text(file_label), "..."));
    assert_steady(display);

#ifndef DENEB_STATUS_ONLY
    /* A lost Pause reply and unchanged status must not both enable Pause
     * again and erase the warning. Stop stays independent. */
    reply = DENEB_COMMAND_UNCONFIRMED;
    lv_obj_send_event(pause_resume_btn, LV_EVENT_CLICKED, NULL);
    tick(display);
    assert_label(state_label, "status.printing");
    assert_label(file_label, "print.pause - print.unconfirmed");
    assert(lv_obj_has_state(pause_resume_btn, LV_STATE_DISABLED));
    assert(!lv_obj_has_state(stop_btn, LV_STATE_DISABLED));
    lv_obj_send_event(pause_resume_btn, LV_EVENT_CLICKED, NULL);
    assert(pauses == 1);
    lose_link = true;
    lv_obj_send_event(stop_btn, LV_EVENT_CLICKED, NULL);
    lose_link = false;
    tick(display);
    assert_label(state_label, "status.lost");
    lv_obj_send_event(stop_btn, LV_EVENT_CLICKED, NULL);
    assert(!stops);
    observed.connected = true;
    observed.last_update_ms++;
    tick(display);
    assert_label(file_label, "print.pause - print.unconfirmed");
    assert(!lv_obj_has_state(pause_resume_btn, LV_STATE_DISABLED));
    reply = -1;
    lv_obj_send_event(pause_resume_btn, LV_EVENT_CLICKED, NULL);
    tick(display);
    assert_label(file_label, "print.pause - print.failed");
    strcpy(observed.uuid, "replacement");
    lv_obj_send_event(stop_btn, LV_EVENT_CLICKED, NULL);
    assert(!stops);
    tick(display);
    assert(strstr(lv_label_get_text(file_label), "..."));

    reply = 0;
    lv_obj_send_event(pause_resume_btn, LV_EVENT_CLICKED, NULL);
    observed.last_update_ms++;
    tick(display);
    assert_label(state_label, "print.pausing");
    lv_obj_send_event(pause_resume_btn, LV_EVENT_CLICKED, NULL);
    assert(pauses == 3 && !lv_obj_has_state(stop_btn, LV_STATE_DISABLED));
    observed.last_update_ms += DENEB_STATUS_STALE_MS;
    tick(display);
    assert_label(file_label, "print.pause - print.unconfirmed");
    assert(!lv_obj_has_state(pause_resume_btn, LV_STATE_DISABLED));
    strcpy(observed.current_req, "Pausing");
    tick(display);
    assert_label(state_label, "status.pausing");
    assert(lv_obj_has_state(pause_resume_btn, LV_STATE_DISABLED));
    strcpy(observed.current_req, "Paused");
    observed.is_printing = false;
    observed.is_paused = true;
    observed.nozzle_temp_set = 0;
    tick(display);
    assert_label(state_label, "status.paused");
    assert_label(pause_resume_label, "print.resume");
    observed.resume_needs_stop = true;
    lv_obj_send_event(pause_resume_btn, LV_EVENT_CLICKED, NULL);
    tick(display);
    assert(!resumes && lv_obj_has_state(pause_resume_btn, LV_STATE_DISABLED));
    assert(!lv_obj_has_state(stop_btn, LV_STATE_DISABLED));
    assert_label(file_label, "print.resume_blocked");
    observed.resume_needs_stop = false;
    tick(display);
    assert(!lv_obj_has_state(pause_resume_btn, LV_STATE_DISABLED));
    reply = -1;
    lv_obj_send_event(pause_resume_btn, LV_EVENT_CLICKED, NULL);
    observed.last_update_ms++;
    tick(display);
    assert_label(file_label, "print.resume - print.failed");
    assert(!lv_obj_has_state(stop_btn, LV_STATE_DISABLED));
    reply = 0;
    lv_obj_send_event(pause_resume_btn, LV_EVENT_CLICKED, NULL);
    tick(display);
    assert(resumes == 2);
    assert_label(state_label, "print.resuming");
    strcpy(observed.current_req, "Prepare");
    observed.is_printing = true;
    observed.is_paused = false;
    /* A tap on the old Resume button must not become Pause. */
    lv_obj_send_event(pause_resume_btn, LV_EVENT_CLICKED, NULL);
    assert(pauses == 3 && resumes == 2);
    tick(display);
    /* Nothing to resume to yet. Pause waits, Stop does not. */
    observed.pause_unavailable = true;
    tick(display);
    assert_label(pause_resume_label, "print.pause");
    assert(lv_obj_has_state(pause_resume_btn, LV_STATE_DISABLED));
    assert(!lv_obj_has_state(stop_btn, LV_STATE_DISABLED));
    lv_obj_send_event(pause_resume_btn, LV_EVENT_CLICKED, NULL);
    assert(pauses == 3);
    observed.pause_unavailable = false;
    tick(display);
    assert(!lv_obj_has_state(pause_resume_btn, LV_STATE_DISABLED));
    check_stop_question(display);
    reply = DENEB_COMMAND_UNCONFIRMED;
    answer("print.stop");
    assert(!asking() && stops == 1);
    tick(display);
    assert_label(file_label, "print.stop - print.unconfirmed");
    assert_label(state_label, "status.printing");
    lv_obj_send_event(stop_btn, LV_EVENT_CLICKED, NULL);
    assert(stops == 1);
    observed.last_update_ms++;
    tick(display);
    assert(!lv_obj_has_state(stop_btn, LV_STATE_DISABLED));
    /* The answer was given. Another try does not ask again. */
    reply = BACKEND_STOP_QUEUE_UNCLEARED;
    lv_obj_send_event(stop_btn, LV_EVENT_CLICKED, NULL);
    assert(stops == 2 && lv_obj_has_state(stop_btn, LV_STATE_DISABLED));
    assert_label(state_label, "print.stopping");
    assert_label(file_label, "print.queue_uncleared");
#endif
    strcpy(observed.current_req, "Abort");
    tick(display);
    assert_label(state_label, "status.cooling");
    assert_no_job_details();
#ifndef DENEB_STATUS_ONLY
    assert_label(file_label, "print.queue_uncleared");
#endif
    observed.has_error = true;
    tick(display);
#ifdef DENEB_STATUS_ONLY
    assert_label(state_label, "status.error");
#else
    assert_label(state_label, "error.details");
#endif

#ifndef DENEB_STATUS_ONLY
    /* Queue cleanup failed independently of aborting the print. Keep the
     * warning through idle, then retire it for the next job. */
    observed = (printer_state_t){.connected = true};
    stopping = false;
    tick(display);
    assert_label(file_label, "print.queue_uncleared");
    heating = true;
    reply = DENEB_COMMAND_NOTHING_STOPPED;
    lv_obj_send_event(stop_btn, LV_EVENT_CLICKED, NULL);
    heating = false;
    tick(display);
    assert(stops == 3);
    assert_label(file_label, "print.queue_uncleared");
    observed.is_printing = true;
    strcpy(observed.filename, "new.gcode");
    tick(display);
    assert_label(file_label, "new.gcode");

    /* No question while a fault is reported or for manual heating. */
    observed.has_error = true;
    reply = -1;
    tick(display);
    lv_obj_send_event(stop_btn, LV_EVENT_CLICKED, NULL);
    assert(!asking() && stops == 4);
    observed = (printer_state_t){.connected = true};
    heating = true;
    tick(display);
    lv_obj_send_event(stop_btn, LV_EVENT_CLICKED, NULL);
    assert(!asking() && stops == 5);
    /* The print service has just started and still reports a target. It has
     * nothing to stop, so no status confirms this Stop. That is no failure,
     * and each tap asks the service again. */
    strcpy(observed.current_req, DENEB_PRINT_REQ_STARTING);
    observed.last_update_ms++;
    reply = DENEB_COMMAND_NOTHING_STOPPED;
    for (unsigned sent = 6; sent <= 7; ++sent) {
        lv_obj_send_event(stop_btn, LV_EVENT_CLICKED, NULL);
        assert(!asking() && stops == sent);
        for (unsigned ms = 0; ms <= 2 * DENEB_STATUS_STALE_MS; ms += 500) {
            tick(display);
            assert_label(state_label, "status.preparing");
            assert_label(file_label, "status.no_file");
            assert(!lv_obj_has_state(stop_btn, LV_STATE_DISABLED));
            assert(lv_obj_has_state(pause_resume_btn, LV_STATE_DISABLED));
            observed.last_update_ms += 500;
        }
    }
    heating = false;
    reply = 0;
    check_pause_buttons(display);
#endif
    observed = (printer_state_t){0};
    stopping = false;
    stops = 0;
    assert(!locale_set("nl"));
    screen_mgr_rebuild_stack();
    assert_label(state_label, locale_get(WAIT_KEY));
    assert_label(file_label, "Geen bestand geladen");
    tick(display);
    assert_label(state_label, locale_get(WAIT_KEY));
    observed.connected = true;
    tick(display);
    assert_label(state_label, "Inactief");
    assert_label(file_label, "Geen bestand geladen");
    assert_steady(display);

    /* A delayed synchronous flush is part of both the transition and
     * the refresh. Timer-driven redraws have no page transition. */
    assert(!slow_pages && !slow_renders);
    lv_tick_inc(UINT32_MAX - 100 - lv_tick_get());
    for (int i = 0; i < 2; ++i) {
        flush_delay = 250;
        screen_mgr_rebuild_stack();
        assert(slow_pages == 1 && slow_renders == 1);
    }
    lv_tick_inc(60000);
    flush_delay = 250;
    lv_obj_invalidate(lv_screen_active());
    lv_timer_handler();
    assert(slow_pages == 1 && slow_renders == 2);
    const screen_ops_t page = {.name = "private title", .create = slow_create};
    screen_mgr_push(&page);
    assert(slow_pages == 2 && slow_renders == 2);
    screen_mgr_pop();

    screen_status.destroy();
    locale_deinit();
    lv_display_delete(display);
    lv_deinit();
    return 0;
}
