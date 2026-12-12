/**
 * SPDX-License-Identifier: MPL-2.0
 * Touchscreen input driver header (LVGL v9)
 */
#ifndef TOUCH_DRIVER_H
#define TOUCH_DRIVER_H

/* The RAM first-contact check uses the same swapped axes and calibration. */
#define TOUCH_DEVICE "/dev/input/event0"
#define TOUCH_SWAP_AXES 1
#define TOUCH_RAW_MAX_X 239
#define TOUCH_RAW_MAX_Y 319
#define TOUCH_MIN_X 0
#define TOUCH_MAX_X 319
#define TOUCH_MIN_Y (-5)
#define TOUCH_MAX_Y 234

/* Match the pinned LVGL evdev integer transform for a zero-offset panel.
 * The raw report reader needs this before LVGL coalesces movement. */
static inline int touch_map_axis(int value, int min, int max, int last)
{
    if (value <= min) return 0;
    if (value >= max) return last;
    return (value - min) * last / (max - min);
}

static inline void touch_map_point(int raw_x, int raw_y, int *x, int *y)
{
    *x = touch_map_axis(TOUCH_SWAP_AXES ? raw_y : raw_x, TOUCH_MIN_X, TOUCH_MAX_X, 319);
    *y = touch_map_axis(TOUCH_SWAP_AXES ? raw_x : raw_y, TOUCH_MIN_Y, TOUCH_MAX_Y, 239);
}

/**
 * Initialize touchscreen input device.
 * Returns 0 on success, -1 on failure.
 */
int touch_driver_init(void);

/**
 * Return the pollable evdev file descriptor, or -1 if unavailable.
 */
int touch_driver_get_fd(void);

/**
 * Drain ready input events and manage active touch polling.
 */
void touch_driver_service_events(void);

/**
 * Cleanup: close input device.
 */
void touch_driver_deinit(void);

#endif /* TOUCH_DRIVER_H */
