/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Screen manager for Deneb UI.
 * Manages a navigation stack of screens (push/pop/replace).
 * Each screen has create/destroy callbacks and optional back behavior.
 */

#ifndef SCREEN_MGR_H
#define SCREEN_MGR_H

#include "lvgl.h"
#include "app_fonts.h"

#define SCREEN_STACK_MAX 8

typedef struct screen_ops {
    const char *name;
    lv_obj_t *(*create)(void);      /* Create and return the screen object */
    void (*destroy)(void);          /* Cleanup when screen is popped */
    bool show_back;                 /* Show back button in header */
    /* Optional display-only update on reveal and at this period while visible. */
    void (*refresh)(void);
    uint32_t refresh_period_ms;
} screen_ops_t;

#ifdef BACKEND_COMM_STUB
/* Screenshot fixtures use the normal screen lifecycle, without a refresh
 * timer. A page with a live refresh callback supplies its full operations. */
#define SCREEN_EXAMPLE(id, title, build, cleanup, back) \
    const screen_ops_t screen_##id##_example = { \
        .name = title, .create = build, .destroy = cleanup, .show_back = back \
    }

/* Populate the layout before the manager reveals it. */
static inline lv_obj_t *show_sample(lv_obj_t *page, void (*populate)(void))
{
    populate();
    return page;
}

static inline lv_obj_t *sample_bottom(lv_obj_t *page)
{
    lv_obj_update_layout(page);
    lv_obj_scroll_to_y(page, lv_obj_get_scroll_bottom(page), LV_ANIM_OFF);
    return page;
}

/* Bind the sample input when a renderer supplies several catalog pages. */
#define SCREEN_VARIANT(id, title, render, cleanup, back) \
    static lv_obj_t *create_##id##_sample(void) { return render; } \
    SCREEN_EXAMPLE(id, title, create_##id##_sample, cleanup, back)
#endif

/**
 * Initialize the screen manager.
 */
void screen_mgr_init(void);

/**
 * Push a new screen onto the navigation stack.
 * Previous screen is hidden but preserved.
 * @param ops  Screen operations (must have valid create callback)
 */
void screen_mgr_push(const screen_ops_t *ops);

/**
 * Pop the current screen and return to the previous one.
 * Calls destroy on the popped screen.
 * No-op if stack has only one entry.
 */
void screen_mgr_pop(void);

/**
 * Replace the current screen (pop + push in one step).
 * @param ops  New screen operations
 */
void screen_mgr_replace(const screen_ops_t *ops);

/**
 * Recreate every screen currently in the navigation stack.
 * Use after runtime locale/theme changes so preserved screens refresh labels.
 */
void screen_mgr_rebuild_stack(void);

/**
 * Get the current screen's name (for debugging).
 */
const char *screen_mgr_current_name(void);

/**
 * Get current stack depth.
 */
int screen_mgr_depth(void);

/**
 * Check if a screen is open, visible or below another one.
 */
bool screen_mgr_contains(const screen_ops_t *ops);

#if defined(DENEB_IMAGE_ADMIN) && !defined(DENEB_RAM_PREVIEW)
/* Refresh only the title bar. An active or interrupted job takes priority. */
void screen_mgr_update_transfer(bool idle);
#endif

#endif /* SCREEN_MGR_H */
