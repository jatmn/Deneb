/* SPDX-License-Identifier: MPL-2.0 */
/* A one-use Web pairing code. web_pairing.c owns the code; this screen only
 * asks for one and shows it. It never logs the code, and it clears the code
 * once it stops working or the page closes. */
#include "screen_mgr.h"
#include "locale.h"
#include "ui_theme.h"
#include "web_pairing.h"

#include <pthread.h>
#include <string.h>

/* The worker owns no screen objects. A result that arrives after the page
 * has closed is dropped. */
static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static struct {
    bool running, wanted, ready;
    char code[DENEB_WEB_PAIR_DIGITS + 1];
} work;

static char shown[DENEB_WEB_PAIR_DIGITS + 1];
static lv_obj_t *hint, *digits, *status, *renew;

static void *run(void *arg)
{
    (void)arg;
    char code[DENEB_WEB_PAIR_DIGITS + 1];
    web_pair_create(code);
    pthread_mutex_lock(&mutex);
    work.running = false;
    if (work.wanted) {
        memcpy(work.code, code, sizeof(code));
        work.ready = true;
    }
    pthread_mutex_unlock(&mutex);
    explicit_bzero(code, sizeof(code));
    return NULL;
}

static void clear(const char *reason)
{
    explicit_bzero(shown, sizeof(shown));
    lv_label_set_text(digits, "");
    lv_obj_set_hidden(hint, true);
    lv_label_set_text(status, reason ? locale_get(reason) : "");
}

static void show_time(int seconds)
{
    char left[8], text[96];
    lv_snprintf(left, sizeof(left), "%d:%02d", seconds / 60, seconds % 60);
    locale_format_s(text, sizeof(text), "pair.valid_fmt", left);
    lv_label_set_text(status, text);
}

static void show(const char *code)
{
    memcpy(shown, code, sizeof(shown));
    lv_label_set_text_fmt(digits, "%.4s %.4s %.4s %.4s", code, code + 4, code + 8, code + 12);
    lv_obj_set_hidden(hint, false);
}

static void start(void)
{
    clear(NULL);
    lv_obj_add_state(renew, LV_STATE_DISABLED);
    pthread_mutex_lock(&mutex);
    work.wanted = true;
    if (!work.running) {
        pthread_t worker;
        work.running = !pthread_create(&worker, NULL, run, NULL);
        if (work.running)
            pthread_detach(worker);
        else
            work.ready = true; /* An empty code reports the failure. */
    }
    pthread_mutex_unlock(&mutex);
}

static void refresh(void)
{
    char code[DENEB_WEB_PAIR_DIGITS + 1];
    pthread_mutex_lock(&mutex);
    bool ready = work.ready;
    memcpy(code, work.code, sizeof(code));
    explicit_bzero(work.code, sizeof(work.code));
    work.ready = false;
    pthread_mutex_unlock(&mutex);
    if (ready) {
        lv_obj_remove_state(renew, LV_STATE_DISABLED);
        if (code[0])
            show(code);
        else
            clear("pair.failed");
        explicit_bzero(code, sizeof(code));
    }
    if (!shown[0])
        return;
    int seconds = web_pair_remaining(shown);
    if (seconds > 0)
        show_time(seconds);
    else
        clear("pair.ended");
}

static void renew_code(lv_event_t *event)
{
    (void)event;
    start();
}

static lv_obj_t *line(lv_obj_t *parent, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_width(label, 280);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    lv_label_set_text(label, "");
    return label;
}

static lv_obj_t *layout(void)
{
    lv_obj_t *page = ui_create_screen(10, 10, false);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_t *card = ui_create_card(page, 300, 138, 8);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    hint = line(card, &deneb_font_12, UI_COLOR_TEXT);
    lv_label_set_text(hint, locale_get("pair.hint"));
    digits = line(card, &deneb_font_16, UI_COLOR_GOLD);
    lv_obj_set_style_text_letter_space(digits, 3, 0);
    status = line(card, &deneb_font_14, UI_COLOR_TEXT);
    renew = ui_create_btn(page, 300, 40, locale_get("pair.new"), &deneb_font_14,
                          UI_BTN_DEFAULT, renew_code, NULL, NULL);
    return page;
}

static lv_obj_t *create(void)
{
    lv_obj_t *page = layout();
    start();
    return page;
}

static void leave(void)
{
    pthread_mutex_lock(&mutex);
    work.wanted = work.ready = false;
    explicit_bzero(work.code, sizeof(work.code));
    pthread_mutex_unlock(&mutex);
    explicit_bzero(shown, sizeof(shown));
}

const screen_ops_t screen_web_pair = {
    .name = "admin.pair", .create = create, .destroy = leave, .show_back = true,
    .refresh = refresh, .refresh_period_ms = 250,
};

#ifdef BACKEND_COMM_STUB
/* A made-up code for the screen catalog. No code is created. */
static lv_obj_t *example(void)
{
    lv_obj_t *page = layout();
    show("0123456789abcdef");
    show_time(292);
    return page;
}

const screen_ops_t screen_web_pair_example = {
    .name = "admin.pair", .create = example, .destroy = leave, .show_back = true
};
#endif
