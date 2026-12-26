/* SPDX-License-Identifier: MPL-2.0 */
/* The installed Set Material import: the drive is read by a worker through
 * the USB child, and the records are saved on the touchscreen thread. */
#undef NDEBUG
#include <assert.h>
#include <pthread.h>
#include <stdbool.h>

/* The screen detaches its worker. Keep it joinable instead, so the test can
 * wait until the worker has published its last state change. */
static pthread_t import_worker;
static bool import_worker_running;
static int keep_worker(pthread_t thread)
{
    assert(!import_worker_running); /* One worker at a time. */
    import_worker = thread;
    import_worker_running = true;
    return 0;
}
#define pthread_detach(thread) keep_worker(thread)
#include "../src/screens/screen_set_material.c"
#undef pthread_detach

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

lv_font_t deneb_font_12;
lv_font_t deneb_font_14;

static pthread_t ui_thread;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static bool reading, released;
static usb_material_import_t next_reply;
static bool lease_fails;
static unsigned leases, reads;
static const char *lost_after; /* The card is lost once this file is saved. */

/* The reply the USB child would send. It waits until the test lets it go. */
usb_import_result_t usb_import_materials(usb_material_import_t *result)
{
    assert(!pthread_equal(pthread_self(), ui_thread));
    pthread_mutex_lock(&lock);
    ++reads;
    reading = true;
    pthread_cond_broadcast(&changed);
    while (!released)
        pthread_cond_wait(&changed, &lock);
    *result = next_reply;
    reading = released = false;
    pthread_cond_broadcast(&changed);
    pthread_mutex_unlock(&lock);
    return result->status;
}

int deneb_sd_acquire(deneb_sd_lease_t *lease)
{
    assert(pthread_equal(pthread_self(), ui_thread));
    if (lease_fails)
        return -1;
    lease->volume = open(".", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    assert(lease->volume >= 0);
    ++leases;
    return 0;
}

int deneb_sd_acquire_ready(deneb_sd_lease_t *lease)
{
    return deneb_sd_acquire(lease) ? DENEB_SD_LEASE_ABSENT : 0;
}

bool deneb_sd_lease_current(const deneb_sd_lease_t *lease)
{
    return leases && lease->volume >= 0 && (!lost_after || access(lost_after, F_OK));
}

void deneb_sd_release(deneb_sd_lease_t *lease)
{
    assert(leases && !close(lease->volume));
    --leases;
}

static void wait_reading(void)
{
    pthread_mutex_lock(&lock);
    while (!reading)
        pthread_cond_wait(&changed, &lock);
    pthread_mutex_unlock(&lock);
}

static void release_reply(void)
{
    pthread_mutex_lock(&lock);
    released = true;
    pthread_cond_broadcast(&changed);
    while (released)
        pthread_cond_wait(&changed, &lock);
    pthread_mutex_unlock(&lock);
    /* The reply is out, but the worker may not have moved the state yet. */
    assert(import_worker_running && !pthread_join(import_worker, NULL));
    import_worker_running = false;
}

static const char *shown(void)
{
    return lv_label_get_text(status_label);
}

/* Tap Import, let the child answer, and run the save timer once. */
static void import_once(const usb_material_import_t *reply)
{
    next_reply = *reply;
    import_material_cb(NULL);
    assert(import_timer && !strcmp(shown(), locale_get("material.importing")));
    wait_reading();
    save_usb_materials(import_timer);
    assert(import_timer && atomic_load(&import_state) == IMPORT_READING);
    release_reply();
    assert(atomic_load(&import_state) == IMPORT_READ);
    save_usb_materials(import_timer);
    assert(!import_timer && atomic_load(&import_state) == IMPORT_IDLE && !leases);
    for (size_t i = 0; i < sizeof(import_reply); ++i)
        assert(!((const unsigned char *)&import_reply)[i]);
}

static deneb_material_record_t record(const char *guid, const char *brand, int version)
{
    deneb_material_record_t r = {0};
    snprintf(r.guid, sizeof(r.guid), "%s", guid);
    snprintf(r.brand, sizeof(r.brand), "%s", brand);
    snprintf(r.type, sizeof(r.type), "PETG");
    snprintf(r.color, sizeof(r.color), "Blue");
    r.version = version;
    return r;
}

static bool saved(const char *guid)
{
    char path[96];
    snprintf(path, sizeof(path), "profiles/%s.json", guid);
    return !access(path, F_OK);
}

static void flush(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    assert(area && pixels);
    lv_display_flush_ready(display);
}

/* The answer is off on every new page: a selection names the next material. */
static bool in_nozzle;
static void review_action(bool confirm)
{
    assert(!strcmp(screen_mgr_current_name(), "confirm.title"));
    lv_obj_t *page = lv_obj_get_child(lv_screen_active(), -1);
    lv_obj_t *card = lv_obj_get_child(page, 1);
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(card, 0)), "Sample\nPETG\n2. Blue"));
    lv_obj_t *cancel = lv_obj_get_child(page, -2);
    lv_obj_t *save = lv_obj_get_child(page, -1);
    lv_obj_t *row = lv_obj_get_parent(in_nozzle_switch);
    assert(lv_obj_get_y2(card) < lv_obj_get_y(row) && lv_obj_get_y2(row) < lv_obj_get_y(cancel));
    assert(lv_obj_get_x2(cancel) < lv_obj_get_x(save));
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(row, 0)), locale_get("material.in_nozzle")));
    assert(!lv_obj_has_state(in_nozzle_switch, LV_STATE_CHECKED));
    if (in_nozzle)
        lv_obj_add_state(in_nozzle_switch, LV_STATE_CHECKED);
    assert(lv_obj_is_visible(save) && lv_obj_is_visible(cancel));
    lv_obj_send_event(confirm ? save : cancel, LV_EVENT_CLICKED, NULL);
    assert(!strcmp(screen_mgr_current_name(), "material.set") && !leases);
}

static bool recorded_old_material(void)
{
    char lines[256] = "";
    FILE *file = fopen("attempted", "r");
    assert(file && fread(lines, 1, sizeof(lines) - 1, file) && !fclose(file));
    return strstr(lines, DENEB_PROFILE_NOZZLE_MATERIAL_KEY "=" DENEB_PRINT_PROFILE_DEFAULT_MATERIAL_GUID);
}

/* Open a list from the bottom of the one before it. Its choices must all be
 * within the card, which cannot scroll by itself. */
static void open_from_bottom(lv_obj_t *row)
{
    lv_obj_scroll_to_y(screen, LV_COORD_MAX, LV_ANIM_OFF);
    if (row)
        lv_obj_send_event(row, LV_EVENT_CLICKED, NULL);
    else
        go_up(NULL);
    lv_obj_update_layout(screen);
    assert(!lv_obj_get_scroll_y(screen) && lv_obj_get_scroll_bottom(material_list) <= 0);
}

static void check_built_in_choices(void)
{
    bool scrolled = false;
    unsigned brands = lv_obj_get_child_count(material_list);
    for (unsigned brand = 0; brand < brands; ++brand) {
        open_from_bottom(lv_obj_get_child(material_list, (int32_t)brand));
        unsigned types = lv_obj_get_child_count(material_list);
        for (unsigned type = 0; type < types; ++type) {
            scrolled |= lv_obj_get_scroll_bottom(screen) > 0;
            open_from_bottom(lv_obj_get_child(material_list, (int32_t)type));
            assert(browser.depth == 2 && lv_obj_get_child_count(material_list));
            open_from_bottom(NULL);
        }
        open_from_bottom(NULL);
    }
    assert(scrolled && !browser.depth);
}

int main(void)
{
    ui_thread = pthread_self();
    char directory[] = "./set-material-XXXXXX";
    int original = open(".", O_RDONLY | O_DIRECTORY);
    assert(original >= 0 && mkdtemp(directory) && !chdir(directory) && !mkdir("profiles", 0700));
    assert(!setenv("PATH", ".", 1));
    static uint16_t draw_buffer[320 * 20];
    lv_init();
    deneb_font_12 = lv_font_montserrat_12;
    deneb_font_14 = lv_font_montserrat_14;
    lv_display_t *display = lv_display_create(320, 240);
    assert(display && !locale_init("en"));
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(display, flush);
    lv_display_set_buffers(display, draw_buffer, NULL, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    screen_mgr_init();
    screen_mgr_push(&screen_set_material);
    check_built_in_choices();

    /* Each failed read shows its own message and saves nothing. */
    static const struct { int status; const char *key; } failures[] = {
        {USB_IMPORT_NO_DRIVE, "preview.no_usb"},
        {USB_IMPORT_BUSY, "usb.busy"},
        {USB_IMPORT_FAILED, "usb.read_failed"},
        {USB_IMPORT_INVALID, "usb.read_failed"},
    };
    usb_material_import_t reply = {0};
    reply.count = 1;
    reply.records[0] = record("10000000-0000-0000-0000-000000000001", "Fail", 1);
    for (size_t i = 0; i < sizeof(failures) / sizeof(*failures); ++i) {
        reply.status = failures[i].status;
        import_once(&reply);
        assert(!strcmp(shown(), locale_get(failures[i].key)));
        assert(!saved("10000000-0000-0000-0000-000000000001"));
    }

    /* A card that cannot be leased saves nothing. */
    reply.status = USB_IMPORT_OK;
    lease_fails = true;
    import_once(&reply);
    lease_fails = false;
    assert(!strcmp(shown(), locale_get("storage.failed")));
    assert(!saved("10000000-0000-0000-0000-000000000001"));

    /* Two records saved. */
    reply.count = 2;
    reply.records[0] = record("10000000-0000-0000-0000-000000000002", "Sample", 1);
    reply.records[1] = record("10000000-0000-0000-0000-000000000003", "Sample", 2);
    import_once(&reply);
    char expected[160];
    snprintf(expected, sizeof(expected), "%s: 2", locale_get("material.import"));
    assert(!strcmp(shown(), expected));
    assert(saved("10000000-0000-0000-0000-000000000002") &&
           saved("10000000-0000-0000-0000-000000000003"));

    /* A second import can finish after the user chooses a color. The check
     * mark hides the current-material summary, never the import error. */
    FILE *uci = fopen("uci", "wx");
    assert(uci && fprintf(uci, "#!/bin/sh\n"
                          "if [ \"$2 $3\" = 'get %s' ]; then exec /bin/cat selected; fi\n"
                          "if [ \"$2\" = show ]; then\n"
                          "  echo \"$3=section\"\n"
                          "  [ ! -f selected ] || echo \"$3.material_guid='$(/bin/cat selected)'\"\n"
                          "  exit\nfi\n"
                          "case $4 in\n"
                          "set) echo \"$5\" >> attempted; test \"$5\" = '%s=%s' ||\n"
                          "  test \"${5%%%%=*}\" = " DENEB_PROFILE_NOZZLE_MATERIAL_KEY " ;;\n"
                          "commit) test \"$5\" = '%s' && test ! -f fail && echo '%s' > selected ;;\n"
                          "*) exit 1 ;;\nesac\n",
                          DENEB_PROFILE_MATERIAL_KEY,
                          DENEB_PROFILE_MATERIAL_KEY, reply.records[1].guid,
                          DENEB_PROFILE_CONFIG, reply.records[1].guid) > 0);
    assert(!fclose(uci) && !chmod("uci", 0700));
    next_reply = (usb_material_import_t){.status = USB_IMPORT_FAILED};
    import_material_cb(NULL);
    wait_reading();
    lv_obj_send_event(lv_obj_get_child(material_list, 1), LV_EVENT_CLICKED, NULL); /* Sample, after Generic */
    lv_obj_send_event(lv_obj_get_child(material_list, 0), LV_EVENT_CLICKED, NULL);  /* PETG */
    assert(lv_obj_get_child_count(material_list) == 2);
    lv_obj_t *blue = lv_obj_get_child(material_list, 1);
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(blue, 0)), "2. Blue"));
    lv_obj_send_event(blue, LV_EVENT_CLICKED, NULL);
    review_action(false);
    assert(access("attempted", F_OK));
    lv_obj_send_event(blue, LV_EVENT_CLICKED, NULL);
    lease_fails = true;
    review_action(true);
    assert(!strcmp(shown(), locale_get("storage.unavailable")) && access("attempted", F_OK));
    lease_fails = false;
    FILE *fail = fopen("fail", "wx");
    assert(fail && !fclose(fail));
    /* With the switch on, this names what the nozzle holds. The material
     * before it is gone. */
    in_nozzle = true;
    lv_obj_send_event(blue, LV_EVENT_CLICKED, NULL);
    review_action(true);
    assert(!strcmp(shown(), locale_get("settings.save_failed")) && !unlink("fail"));
    assert(!recorded_old_material());
    assert(!unlink("attempted") && access("selected", F_OK));
    /* Without it this is the next material, and the old one is still in there. */
    in_nozzle = false;
    lv_obj_send_event(blue, LV_EVENT_CLICKED, NULL);
    review_action(true);
    assert(recorded_old_material());
    assert(!unlink("attempted") && !access("selected", F_OK));
    assert(!strcmp(current_guid, reply.records[1].guid) && lv_obj_is_hidden(status_label));
    release_reply();
    save_usb_materials(import_timer);
    assert(!lv_obj_is_hidden(status_label) && !strcmp(shown(), locale_get("usb.read_failed")));
    blue = lv_obj_get_child(material_list, 1);
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(blue, 0)), LV_SYMBOL_OK));
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(blue, 1)), "2. Blue"));
    /* A later selection supersedes the error. A subsequent successful
     * import still needs to show the count when the worker returns. */
    next_reply = reply;
    import_material_cb(NULL);
    wait_reading();
    lv_obj_send_event(blue, LV_EVENT_CLICKED, NULL);
    review_action(true);
    assert(!unlink("attempted"));
    assert(lv_obj_is_hidden(status_label));
    /* Completion reloads the catalog behind an open confirmation. */
    lv_obj_send_event(lv_obj_get_child(material_list, 1), LV_EVENT_CLICKED, NULL);
    release_reply();
    save_usb_materials(import_timer);
    assert(!lv_obj_is_hidden(status_label) && !strcmp(shown(), expected));
    review_action(true);
    assert(!strcmp(shown(), locale_get("material.changed")) && access("attempted", F_OK));
    assert(!strcmp(current_guid, reply.records[1].guid));

    /* A profile can also disappear on disk without a picker refresh. */
    lv_obj_send_event(lv_obj_get_child(material_list, 1), LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(lv_obj_get_child(material_list, 0), LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(lv_obj_get_child(material_list, 1), LV_EVENT_CLICKED, NULL);
    assert(!unlink("profiles/10000000-0000-0000-0000-000000000003.json"));
    review_action(true);
    assert(!strcmp(shown(), locale_get("material.changed")) && access("attempted", F_OK));
    assert(!unlink("uci") && !unlink("selected") && !leases);

    /* Profiles the child refused, or a record the catalog refuses, make the
     * import incomplete. The valid record is still saved. */
    reply.count = 2;
    reply.refused = 0;
    reply.records[0] = record("10000000-0000-0000-0000-000000000004", "Sample", 1);
    reply.records[1] = record("../escape", "Sample", 1);
    import_once(&reply);
    char count[] = "1";
    assert(!locale_format_s(expected, sizeof(expected), "material.import_incomplete_fmt", count));
    assert(!strcmp(shown(), expected) && saved("10000000-0000-0000-0000-000000000004"));
    assert(access("escape.json", F_OK) && access("../escape.json", F_OK));
    reply.count = 1;
    reply.refused = 3;
    reply.records[0] = record("10000000-0000-0000-0000-000000000005", "Sample", 1);
    import_once(&reply);
    assert(!strcmp(shown(), expected) && saved("10000000-0000-0000-0000-000000000005"));

    /* A save that cannot be confirmed stops the import. Nothing after it is
     * written, and the message says not to retry. */
    reply.refused = 0;
    reply.count = 2;
    reply.records[0] = record("10000000-0000-0000-0000-000000000007", "Sample", 1);
    reply.records[1] = record("10000000-0000-0000-0000-000000000008", "Sample", 1);
    lost_after = "profiles/10000000-0000-0000-0000-000000000007.json";
    import_once(&reply);
    lost_after = NULL;
    char none[] = "0";
    assert(!locale_format_s(expected, sizeof(expected), "material.import_stopped_fmt", none));
    assert(!strcmp(shown(), expected) && !saved("10000000-0000-0000-0000-000000000008"));

    /* One import at a time. */
    reply.refused = 0;
    reply.records[0] = record("10000000-0000-0000-0000-000000000006", "Sample", 1);
    next_reply = reply;
    import_material_cb(NULL);
    wait_reading();
    import_material_cb(NULL);
    assert(!strcmp(shown(), locale_get("network.import_running")));

    /* Closing the screen abandons the read. Nothing from it is saved, and the
     * next screen can import once the worker has finished. */
    set_material_destroy();
    assert(!import_timer && atomic_load(&import_state) == IMPORT_ABANDONED);
    release_reply();
    assert(atomic_load(&import_state) == IMPORT_IDLE && !saved("10000000-0000-0000-0000-000000000006"));
    for (size_t i = 0; i < sizeof(import_reply); ++i)
        assert(!((const unsigned char *)&import_reply)[i]);

    /* Closing after the read but before the save also drops the reply. */
    assert(set_material_create());
    import_material_cb(NULL);
    wait_reading();
    release_reply();
    assert(atomic_load(&import_state) == IMPORT_READ);
    set_material_destroy();
    assert(!import_timer && atomic_load(&import_state) == IMPORT_IDLE &&
           !saved("10000000-0000-0000-0000-000000000006") && reads == 13);

    locale_deinit();
    assert(!unlink("maintenance.lock") && !unlink("deneb-settings.lock"));
    assert(!unlink(".uci/deneb") && !rmdir(".uci"));
    assert(!system("/bin/rm -rf profiles") && !fchdir(original) && !close(original) && !rmdir(directory));
    return 0;
}
