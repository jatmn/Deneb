/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#define DF_LOCK_DIR "lock"
#define DF_STATUS_FILE "status"
#include "../src/screens/screen_digital_factory.c"

#include <assert.h>
#include <sys/stat.h>

lv_font_t deneb_font_16;
static uint32_t tick;
static int manual_commands;
static int launch_result;
static bool run_worker;

int __real_system(const char *command);

static uint32_t read_tick(void)
{
    return tick;
}

int __wrap_system(const char *command)
{
    assert(bridge_is_busy());
    assert(!strstr(command, " enable") && !strstr(command, " start"));
    assert(!strstr(command, "deneb-df-pair-request"));
    if (strstr(command, "/usr/bin/deneb-api digital-factory connect ")) {
        assert(!strstr(command, "uci") && !strstr(command, "/etc/init.d/"));
        assert(!strstr(command, "digital-factory disconnect "));
        manual_commands++;
        if (run_worker) {
            /* Run the real worker and lock trap, substituting only the local
             * bridge executable. Wait for the background job in this fixture. */
            const char *api = strstr(command, "/usr/bin/deneb-api");
            char local[1024];
            int n = snprintf(local, sizeof(local), "%.*s./bridge%s wait",
                             (int)(api - command), command, api + strlen("/usr/bin/deneb-api"));
            assert(n > 0 && (size_t)n < sizeof(local));
            return __real_system(local);
        }
        return launch_result;
    }
#ifdef DENEB_IMAGE_STORAGE
    assert(strstr(command, "/etc/init.d/deneb-dfsvc stop"));
    assert(strstr(command, "/etc/init.d/deneb-dfsvc disable"));
    assert(!strstr(command, "/etc/init.d/digitalfactory"));
#else
    assert(strstr(command, "/etc/init.d/digitalfactory stop"));
    assert(strstr(command, "/etc/init.d/digitalfactory disable"));
    assert(!strstr(command, "/etc/init.d/deneb-dfsvc"));
#endif
    assert(strstr(command, "/usr/bin/deneb-api digital-factory disconnect "));
    char report[64];
    read_status(report, sizeof(report));
    assert(!strcmp(report, "state=disconnecting"));
    manual_commands++;
    return launch_result;
}

/* This executable doubles as the local uci process in the fixture directory. */
static int fake_uci(int argc, char **argv)
{
    assert(argc == 4 && strcmp(argv[0], "uci") == 0);
    assert(strcmp(argv[1], "-q") == 0 && strcmp(argv[2], "get") == 0);
    assert(strcmp(argv[3], "ultimaker.option.cluster_id") == 0);
    FILE *calls = fopen("uci-calls", "a");
    assert(calls && fputc('.', calls) != EOF && fclose(calls) == 0);
    return access("binding", F_OK) == 0 ? 0 : 1;
}

/* Like the connector, hold a lock on the connected report until the next
 * report replaces it or the connector exits. */
static int live_report = -1;

static void release_live_report(void)
{
    if (live_report >= 0)
        assert(!close(live_report));
    live_report = -1;
}

static void write_file(const char *path, const char *contents)
{
    if (!strcmp(path, DF_STATUS_FILE))
        release_live_report();
    FILE *file = fopen(path, "w");
    assert(file && fputs(contents, file) >= 0 && fclose(file) == 0);
}

static void write_live_report(void)
{
    write_file(DF_STATUS_FILE, "state=connected\n");
    live_report = open(DF_STATUS_FILE, O_RDONLY | O_CLOEXEC);
    assert(live_report >= 0 && !flock(live_report, LOCK_EX | LOCK_NB));
}

static void expect_status(uint32_t at, bool can_connect, bool can_disconnect,
                          const char *label, off_t lookup_calls)
{
    struct stat calls;
    tick = at;
    refresh_status();
    assert(lv_obj_has_state(connect_button, LV_STATE_DISABLED) == !can_connect);
    assert(lv_obj_has_state(disconnect_button, LV_STATE_DISABLED) == !can_disconnect);
    assert(strcmp(lv_label_get_text(status_label), label) == 0);
    assert(stat("uci-calls", &calls) == 0 && calls.st_size == lookup_calls);
}

static void check_connect_timeout(void)
{
    assert(setenv("PATH", ".:/bin:/usr/bin", 1) == 0);
    write_file("bridge", "#!/bin/sh\n"
               "test -d lock && test \"$*\" = 'digital-factory connect --timeout 35' || exit 2\n"
               "test ! -e lock.unconfirmed || exit 3\n"
               "echo state=reconnecting >status\n"
               "echo 'status=error reason=timeout'\nexit 1\n");
    assert(!chmod("bridge", 0700));
    run_worker = true;
    for (int i = 0; i < 2; ++i) {
        lv_obj_send_event(connect_button, LV_EVENT_CLICKED, NULL);
        assert(!bridge_is_busy());
        lv_obj_delete(df_screen);
        df_destroy();
        assert(df_create());
        refresh_status();
        char report[64];
        read_status(report, sizeof(report));
        assert(!strcmp(report, "state=reconnecting"));
        assert(!strcmp(lv_label_get_text(status_label), "Request unconfirmed"));
        assert(!strcmp(lv_label_get_text(connect_label), "Retry connection"));
        assert(!lv_obj_has_state(connect_button, LV_STATE_DISABLED));
        assert(!lv_obj_has_state(disconnect_button, LV_STATE_DISABLED));

        if (i)
            write_live_report();
        else
            write_file(DF_STATUS_FILE, "state=enter_pin pin=4321\n");
        refresh_status();
        assert(!strcmp(lv_label_get_text(status_label), i ? "Connected" : "PIN: 4321"));
        assert(lv_obj_has_state(connect_button, LV_STATE_DISABLED) == (i != 0));
        write_file(DF_STATUS_FILE, "state=reconnecting\n");
        refresh_status();
        assert(!strcmp(lv_label_get_text(status_label),
                       locale_get("digital_factory.status_reconnecting")));
    }

    /* A confirmed Disconnect also retires the failed Connect request. */
    lv_obj_send_event(connect_button, LV_EVENT_CLICKED, NULL);
    refresh_status();
    assert(!strcmp(lv_label_get_text(status_label), "Request unconfirmed"));
    run_worker = false;
    launch_result = 0;
    lv_obj_send_event(disconnect_button, LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(confirm_button, LV_EVENT_CLICKED, NULL);
    assert(bridge_is_busy());
    write_file(DF_STATUS_FILE, "state=disconnected\n");
    assert(!rmdir(DF_LOCK_DIR));
    refresh_status();
    assert(!strcmp(lv_label_get_text(status_label), locale_get("digital_factory.status_disconnected")));
    assert(!unlink("bridge") && !unlink(DF_STATUS_FILE));
}

#ifdef DENEB_IMAGE_ADMIN
/* The connector can exit and release its lock while its connected report
 * stays on disk. Home then shows No live link, so the panel must offer a
 * retry that keeps the saved binding. */
static void check_stale_connected_report(void)
{
    const char *connected = locale_get("digital_factory.status_connected");
    int commands = manual_commands;
    struct stat calls;
    assert(!stat("uci-calls", &calls));
    off_t lookups = calls.st_size;
    write_file("binding", "bound");
    launch_result = 0;
    write_live_report();
    expect_status(tick += DF_BINDING_REFRESH_MS, false, true, connected, lookups);
    assert(digital_factory_link_live());

    /* That report still confirms an earlier request that timed out. */
    assert(!mkdir(DF_CONNECT_FAILED, 0700));
    release_live_report();
    expect_status(tick += DF_BINDING_REFRESH_MS, true, true, connected, lookups + 1);
    assert(access(DF_CONNECT_FAILED, F_OK));
    assert(!digital_factory_link_live());
    assert(!strcmp(lv_label_get_text(connect_label), "Retry connection"));
    assert(!strcmp(lv_label_get_text(info_label), locale_get("digital_factory.last_report")));

    /* A real reconnection between the refresh and the tap wins. */
    live_report = open(DF_STATUS_FILE, O_RDONLY | O_CLOEXEC);
    assert(live_report >= 0 && !flock(live_report, LOCK_EX | LOCK_NB));
    lv_obj_send_event(connect_button, LV_EVENT_CLICKED, NULL);
    assert(manual_commands == commands && !bridge_is_busy());
    assert(lv_obj_has_state(connect_button, LV_STATE_DISABLED));

    release_live_report();
    expect_status(tick, true, true, connected, lookups + 2);
    lv_obj_send_event(connect_button, LV_EVENT_CLICKED, NULL);
    assert(manual_commands == commands + 1 && bridge_is_busy());
    assert(access("binding", F_OK) == 0);
    assert(!strcmp(lv_label_get_text(status_label), locale_get("digital_factory.requesting_pin")));
    assert(!rmdir(DF_LOCK_DIR) && !unlink("binding"));
}
#endif

int main(int argc, char **argv)
{
    if (argc != 1)
        return fake_uci(argc, argv);

    char directory[] = "./deneb-df-status-XXXXXX";
    int cwd = open(".", O_RDONLY | O_CLOEXEC);
    assert(cwd >= 0 && mkdtemp(directory) && chdir(directory) == 0);
    umask(022); /* The live report must not be group or world writable. */
    assert(symlink("/proc/self/exe", "uci") == 0 && setenv("PATH", ".", 1) == 0);

    lv_init();
    lv_tick_set_cb(read_tick);
    deneb_font_16 = lv_font_montserrat_16;
    lv_display_t *display = lv_display_create(320, 240);
    assert(display && locale_init("en") == 0 && df_create());
    const char *unknown = locale_get("digital_factory.unknown");
    expect_status(1000, true, false, unknown, 1);
    write_file(DF_STATUS_FILE, "old_state=connected\n");
    expect_status(1100, true, false, unknown, 1);
    assert(unlink(DF_STATUS_FILE) == 0);

    assert(manual_commands == 0);
    write_file(DF_STATUS_FILE, "status=error reason=timeout\n");
    expect_status(1300, true, false, "Request unconfirmed", 1);
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(connect_button, 0)), "Retry connection"));
    lv_obj_send_event(connect_button, LV_EVENT_CLICKED, NULL);
    assert(manual_commands == 1);
    expect_status(1400, false, false, locale_get("digital_factory.requesting_pin"), 1);
    connect_cb(NULL);
    assert(bridge_is_busy() && manual_commands == 1);
    lv_obj_delete(df_screen);
    df_destroy();
    assert(df_create());
    expect_status(1500, false, false, locale_get("digital_factory.request_running"), 1);
    write_file(DF_STATUS_FILE, "state=enter_pin\n");
    expect_status(1700, false, false, "Request unconfirmed", 1);
    assert(strcmp(lv_label_get_text(info_label), "Enter in Digital Factory"));
    write_file(DF_STATUS_FILE, "accepted=1 state=enter_pin pin=4321\r\nstate=connected\n");
    assert(rmdir(DF_LOCK_DIR) == 0);
    expect_status(2000, true, true, "PIN: 4321", 1);
    assert(!strcmp(lv_label_get_text(info_label), "Enter in Digital Factory"));
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(connect_button, 0)), "Retry connection"));
    lv_obj_send_event(connect_button, LV_EVENT_CLICKED, NULL);
    assert(manual_commands == 2);
    assert(rmdir(DF_LOCK_DIR) == 0);

    write_file("binding", "bound");
    /* The connector may already be paired when the user taps Retry. */
    write_live_report();
    connect_cb(NULL);
    assert(!bridge_is_busy() && manual_commands == 2);
    expect_status(8000, false, true, locale_get("digital_factory.status_connected"), 1);
    assert(!strcmp(lv_label_get_text(info_label), locale_get("digital_factory.last_report")));
    /* A status tick must not silently arm the ordinary Disconnect button. */
    lv_obj_update_layout(df_screen);
    int32_t original_y = lv_obj_get_y(disconnect_button);
    lv_obj_send_event(disconnect_button, LV_EVENT_CLICKED, NULL);
    tick = 9000;
    screen_digital_factory.refresh();
    lv_obj_update_layout(df_screen);
    assert(strcmp(lv_label_get_text(status_label),
                  locale_get("digital_factory.confirm_disconnect")) == 0);
    assert(lv_obj_is_visible(cancel_button) && lv_obj_is_visible(confirm_button));
    assert(!lv_obj_is_visible(connect_button) && !lv_obj_is_visible(disconnect_button));
    assert(lv_obj_get_y(cancel_button) == original_y && lv_obj_get_y2(confirm_button) < original_y);
    lv_obj_send_event(cancel_button, LV_EVENT_CLICKED, NULL);
    expect_status(9000, false, true, locale_get("digital_factory.status_connected"), 1);
    assert(!lv_obj_is_visible(confirm_button) && lv_obj_is_visible(disconnect_button));
    assert(manual_commands == 2);

    /* A changed report invalidates the offer even if the status changes back. */
    lv_obj_send_event(disconnect_button, LV_EVENT_CLICKED, NULL);
    write_file(DF_STATUS_FILE, "state=reconnecting\n");
    expect_status(9000, true, true, locale_get("digital_factory.status_reconnecting"), 1);
    write_live_report();
    lv_obj_send_event(confirm_button, LV_EVENT_CLICKED, NULL);
    assert(lv_obj_has_state(confirm_button, LV_STATE_DISABLED) && manual_commands == 2);
    lv_obj_send_event(cancel_button, LV_EVENT_CLICKED, NULL);

    /* The lock can arrive after the last refresh and before the tap. */
    lv_obj_send_event(disconnect_button, LV_EVENT_CLICKED, NULL);
    assert(mkdir(DF_LOCK_DIR, 0700) == 0);
    lv_obj_send_event(confirm_button, LV_EVENT_CLICKED, NULL);
    assert(lv_obj_has_state(confirm_button, LV_STATE_DISABLED) && manual_commands == 2);
    write_file(DF_STATUS_FILE, "");
    lv_obj_send_event(cancel_button, LV_EVENT_CLICKED, NULL);
    expect_status(9500, false, false, locale_get("digital_factory.request_running"), 1);
    assert(rmdir(DF_LOCK_DIR) == 0);
    write_file(DF_STATUS_FILE, "state=disconnected\n");
    const char *offline = locale_get("digital_factory.status_disconnected");
    expect_status(10000, true, true, offline, 2);

    /* Keep the offline status unchanged when the binding is removed. */
    assert(unlink("binding") == 0);
    expect_status(14000, true, true, offline, 2);
    expect_status(15000, true, false, offline, 3);
    assert(unlink(DF_STATUS_FILE) == 0);
    write_file("binding", "bound");
    expect_status(19000, true, false, unknown, 3);
    expect_status(20000, true, true, unknown, 4);

    /* A cached binding alone cannot authorize a disconnect. */
    lv_obj_send_event(disconnect_button, LV_EVENT_CLICKED, NULL);
    assert(unlink("binding") == 0);
    lv_obj_send_event(confirm_button, LV_EVENT_CLICKED, NULL);
    assert(lv_obj_has_state(confirm_button, LV_STATE_DISABLED) && manual_commands == 2);
    lv_obj_send_event(cancel_button, LV_EVENT_CLICKED, NULL);
    write_file("binding", "bound");
    expect_status(25000, true, true, unknown, 6);

    lv_obj_send_event(disconnect_button, LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(confirm_button, LV_EVENT_CLICKED, NULL);
    assert(manual_commands == 3);
    assert(lv_obj_has_state(connect_button, LV_STATE_DISABLED));
    assert(lv_obj_has_state(disconnect_button, LV_STATE_DISABLED));
    /* The refresh can already be due as the callback returns, before
     * the background API has run. The screen must publish its own marker. */
    const char *pending = locale_get("digital_factory.disconnect_requested");
    expect_status(25000, false, false, pending, 7);
    assert(bridge_is_busy());

    /* Redirecting the command output clears the marker before UCI is updated. */
    write_file(DF_STATUS_FILE, "");
    expect_status(27000, false, false, pending, 7);

    assert(unlink("binding") == 0);
    write_file(DF_STATUS_FILE, "state=disconnected\n");
    assert(rmdir(DF_LOCK_DIR) == 0);
    expect_status(28000, true, false, offline, 8);

    /* A shell launch failure cannot strand a lock or a pending status. */
    write_live_report();
    expect_status(29000, false, true, locale_get("digital_factory.status_connected"), 8);
    launch_result = -1;
    lv_obj_send_event(disconnect_button, LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(confirm_button, LV_EVENT_CLICKED, NULL);
    assert(manual_commands == 4 && !bridge_is_busy());
    assert(!strcmp(lv_label_get_text(status_label), locale_get("digital_factory.status_disconnect_failed")));
    refresh_status();
    assert(!lv_obj_has_state(connect_button, LV_STATE_DISABLED));
    assert(strcmp(lv_label_get_text(status_label), pending));

    /* No command may start if the marker cannot be written. */
    assert(mkdir(DF_STATUS_FILE, 0700) == 0);
    assert(!start_disconnect() && manual_commands == 4 && !bridge_is_busy());
    assert(rmdir(DF_STATUS_FILE) == 0);

    /* Connecting after a transient drop must never remove the saved binding. */
    write_file("binding", "bound");
    write_file(DF_STATUS_FILE, "state=disconnected\n");
    refresh_status();
    lv_obj_send_event(connect_button, LV_EVENT_CLICKED, NULL);
    assert(manual_commands == 5 && !bridge_is_busy());
    refresh_status();
    assert(!strcmp(lv_label_get_text(status_label), "Request unconfirmed"));
    assert(!lv_obj_has_state(disconnect_button, LV_STATE_DISABLED));
    assert(unlink("binding") == 0 && access(DF_STATUS_FILE, F_OK) != 0);

#ifdef DENEB_IMAGE_ADMIN
    check_stale_connected_report();
#endif
    check_connect_timeout();
    df_destroy();
    lv_display_delete(display);
    locale_deinit();
    lv_deinit();
    assert(unlink("uci") == 0 && unlink("uci-calls") == 0);
    assert(fchdir(cwd) == 0 && close(cwd) == 0 && rmdir(directory) == 0);
    return 0;
}
