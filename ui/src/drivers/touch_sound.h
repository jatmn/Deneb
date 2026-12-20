/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TOUCH_SOUND_H
#define DENEB_TOUCH_SOUND_H

typedef enum { SOUND_TAP = 1, SOUND_SWIPE, SOUND_SLIDER } touch_sound_t;

/* Only the LVGL thread starts, submits and stops. No queued playback. */
void touch_sound_start(void);
void touch_sound_submit(touch_sound_t gesture);
void touch_sound_stop(void);

#endif
