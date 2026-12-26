/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINT_CONFLICT_CARD_H
#define DENEB_PRINT_CONFLICT_CARD_H

#include "lvgl.h"
#include "pending_job_file.h"
#include "ui_theme.h"

/* The comparison shared by the network and USB mismatch pages: the job
 * name, one row per required change and an empty status line. Returns
 * the row for the caller's buttons.
 * *loaded is the cell with the installed material, if that row exists. */
lv_obj_t *print_conflict_card(lv_obj_t *screen, const char *name,
                              const deneb_pending_change_t *material,
                              const deneb_pending_change_t *nozzle,
                              lv_obj_t **status, lv_obj_t **loaded);
/* The buttons share the row: Cancel, Change Material if the material
 * differs, and Continue Anyway. */
lv_obj_t *print_conflict_button(lv_obj_t *actions, const char *key, ui_btn_variant_t variant,
                                lv_event_cb_t cb, void *data, lv_obj_t **label);

#endif
