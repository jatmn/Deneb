/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINT_CONFLICT_CARD_H
#define DENEB_PRINT_CONFLICT_CARD_H

#include "lvgl.h"
#include "pending_job_file.h"

/* The comparison shared by the network and USB mismatch pages: the job
 * name, one row per required change and an empty status line. Returns
 * the row that takes the caller's Cancel and Continue Anyway buttons.
 * *loaded is the cell with the installed material, if that row exists. */
lv_obj_t *print_conflict_card(lv_obj_t *screen, const char *name,
                              const deneb_pending_change_t *material,
                              const deneb_pending_change_t *nozzle,
                              lv_obj_t **status, lv_obj_t **loaded);

#endif
