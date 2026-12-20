/* SPDX-License-Identifier: MPL-2.0 */
#include "screen_image_reset.h"
#include "backend_comm.h"
#include "background_action.h"
#include "factory_reset.h"
#include "screen_mgr.h"
#include "locale.h"
#include "ui_theme.h"

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#ifndef DENEB_RESET_INPUT
#ifdef BACKEND_COMM_STUB
#define DENEB_RESET_INPUT "/dev/null"
#else
#define DENEB_RESET_INPUT "/sys/class/gpio/deneb-reset/value"
#endif
#endif
#ifndef DENEB_SETUP_LOCK
#define DENEB_SETUP_LOCK "/tmp/deneb-maintenance.lock"
#endif

/* No image build links an executor yet: reset stays disabled until recovery
 * is proven and the controller step exists. DENEB_FACTORY_RESET selects the
 * image executor in factory_reset.c; until then only host tests define it.
 * An executor must pin and recheck the accepted card and prove idle print
 * service before returning its nonzero token. */
enum reset_step {
    SSH_OFF, PRINTER_DEFAULTS, PRINT_FILES, PRINT_HISTORY, MATERIAL_CATALOG,
    DENEB_LOGS, LINUX_DEFAULTS, SSH_DEFAULT_PASSWORD, WEB_DEFAULTS,
    REQUIRE_SETUP, RESTART
};
_Static_assert(SSH_OFF == DENEB_RESET_SSH_OFF && PRINTER_DEFAULTS == DENEB_RESET_PRINTER_DEFAULTS &&
               PRINT_FILES == DENEB_RESET_PRINT_FILES && PRINT_HISTORY == DENEB_RESET_PRINT_HISTORY &&
               MATERIAL_CATALOG == DENEB_RESET_MATERIAL_CATALOG && DENEB_LOGS == DENEB_RESET_LOGS &&
               LINUX_DEFAULTS == DENEB_RESET_LINUX_DEFAULTS &&
               SSH_DEFAULT_PASSWORD == DENEB_RESET_SSH_PASSWORD &&
               WEB_DEFAULTS == DENEB_RESET_WEB_DEFAULTS &&
               REQUIRE_SETUP == DENEB_RESET_REQUIRE_SETUP && RESTART == DENEB_RESET_RESTART,
               "touchscreen and executor reset order");

struct reset_executor {
    uint64_t (*idle_card)(void);
    bool (*run)(enum reset_step step, uint64_t card);
};
#ifdef DENEB_FACTORY_RESET
static bool run_step(enum reset_step step, uint64_t card)
{
    return deneb_factory_reset_step((enum deneb_reset_step)step, card);
}
static const struct reset_executor image_executor = {deneb_factory_reset_card, run_step};
static const struct reset_executor *executor = &image_executor;
#else
static const struct reset_executor *executor;
#endif

static struct {
    uint64_t card;
    uint32_t opened;
    lv_obj_t *status, *confirm, *cancel;
    int lock;
} dialog = {.lock = -1};

/* Keep a hardware request from covering job controls or a controller
 * alert. The executor still has to recheck idle under exclusion. */
static bool reset_allowed(void)
{
    return backend_manual_action_allowed() && !backend_has_active_print_context() &&
           !backend_is_stop_print_inflight();
}

static int button_value(void)
{
    int fd = open(DENEB_RESET_INPUT, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return -1;
    char data[3];
    ssize_t n = read(fd, data, sizeof(data));
    close(fd);
    if (n != 2 || data[1] != '\n' || (data[0] != '0' && data[0] != '1'))
        return -1;
    return data[0] - '0';
}

static void refuse(const char *reason)
{
    dialog.card = 0;
    lv_obj_add_state(dialog.confirm, LV_STATE_DISABLED);
    lv_label_set_text(dialog.status, locale_get(reason));
}

static void expire_prompt(void)
{
    if (dialog.card && lv_tick_elaps(dialog.opened) >= 30000)
        refuse("reset.expired");
    if (dialog.card && !reset_allowed())
        refuse("reset.unavailable");
}

static void cancel_reset(lv_event_t *event)
{
    (void)event;
    if (dialog.lock < 0)
        screen_mgr_pop();
}

static void confirm_reset(lv_event_t *event)
{
    (void)event;
    expire_prompt();
    if (!dialog.card || dialog.lock >= 0)
        return;
    /* Seal only after the final checks, before even the first change.
     * A UI crash releases the flock but must not admit jobs this boot. */
    int lock = deneb_background_action_exclusive(DENEB_SETUP_LOCK);
    if (lock < 0 || button_value() != 0 || !reset_allowed() ||
        executor->idle_card() != dialog.card || deneb_background_action_seal(lock)) {
        if (lock >= 0)
            close(lock);
        refuse("reset.unavailable");
        return;
    }

    /* The steps also require a live exclusive owner. */
    dialog.lock = lock;
    uint64_t card = dialog.card;
    dialog.card = 0;
    lv_obj_add_state(dialog.cancel, LV_STATE_DISABLED);
    lv_obj_add_state(dialog.confirm, LV_STATE_DISABLED);
    for (enum reset_step step = SSH_OFF; step <= RESTART; ++step) {
        if (!executor->run(step, card)) {
            lv_label_set_text(dialog.status, locale_get("reset.incomplete"));
            return;
        }
    }
    lv_label_set_text(dialog.status, locale_get("reset.restarting"));
}

static lv_obj_t *reset_create(void)
{
    lv_obj_t *root = ui_create_screen(10, 0, false);
    lv_obj_t *warning = lv_label_create(root);
    lv_obj_set_width(warning, 292);
    lv_label_set_text(warning, locale_get("reset.scope"));
    lv_obj_set_style_text_font(warning, &deneb_font_14, 0);
    lv_obj_set_style_text_color(warning, lv_color_hex(UI_COLOR_DANGER), 0);
    lv_obj_align(warning, LV_ALIGN_TOP_MID, 0, 0);
    dialog.status = lv_label_create(root);
    lv_obj_set_width(dialog.status, 292);
    lv_obj_set_style_text_font(dialog.status, &deneb_font_12, 0);
    lv_obj_set_style_text_color(dialog.status, lv_color_hex(UI_COLOR_WARN), 0);
    lv_obj_align(dialog.status, LV_ALIGN_BOTTOM_MID, 0, -48);
    dialog.cancel = ui_create_btn(root, 142, 40, locale_get("print.cancel"),
                                  &deneb_font_14, UI_BTN_DEFAULT, cancel_reset, NULL, NULL);
    lv_obj_align(dialog.cancel, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    dialog.confirm = ui_create_btn(root, 142, 40, locale_get("reset.confirm"),
                                   &deneb_font_14, UI_BTN_DANGER, confirm_reset, NULL, NULL);
    lv_obj_align(dialog.confirm, LV_ALIGN_BOTTOM_RIGHT, 0, 0);

    dialog.opened = lv_tick_get();
    if (dialog.lock >= 0) {
        lv_obj_add_state(dialog.cancel, LV_STATE_DISABLED);
        refuse("reset.incomplete");
    } else if (!executor) {
        refuse("reset.disabled");
    } else if (deneb_background_action_running(DENEB_SETUP_LOCK)) {
        refuse(errno == EBUSY ? "reset.blocked" : "reset.unavailable");
    } else if (!reset_allowed() || !(dialog.card = executor->idle_card())) {
        refuse("reset.unavailable");
    } else {
        lv_label_set_text(dialog.status, locale_get("reset.after"));
    }
    return root;
}

static void close_prompt(void)
{
    dialog.card = 0;
}

const screen_ops_t screen_factory_reset = {
    .name = "settings.factory_reset", .create = reset_create,
    .destroy = close_prompt, .refresh = expire_prompt, .refresh_period_ms = 250,
};

/* GPIO 38 is high when pressed. Require a release after startup, six seconds
 * continuously high, then release before showing the same touchscreen prompt.
 * A gap in sampling discards the entire press. */
static bool held_then_released(int value, uint32_t now)
{
    static bool armed, pressed;
    static uint32_t last, start;
    if (value < 0 || now - last > 200)
        armed = pressed = false;
    bool trigger = !value && pressed && last - start >= 6000;
    if (!value) {
        armed = true;
        pressed = false;
    } else if (armed && !pressed) {
        pressed = true;
        start = now;
    }
    last = now;
    return trigger;
}

static void sample_reset(lv_timer_t *timer)
{
    (void)timer;
    /* Never cover the updating state of screen_image_install.c. */
    if (held_then_released(button_value(), lv_tick_get()) && dialog.lock < 0 && reset_allowed() &&
        screen_mgr_depth() > 0 && strcmp(screen_mgr_current_name(), screen_factory_reset.name) &&
        strcmp(screen_mgr_current_name(), "install.updating"))
        screen_mgr_push(&screen_factory_reset);
}

void deneb_reset_button_init(void)
{
    static lv_timer_t *timer;
    if (!timer)
        timer = lv_timer_create(sample_reset, 50, NULL);
}
