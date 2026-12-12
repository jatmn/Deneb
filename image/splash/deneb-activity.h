/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_ACTIVITY_H
#define DENEB_ACTIVITY_H

/* A moving highlight signals activity without guessing a completion time.
 * Write only the thin strip below the wordmark and tagline. */
enum {
	DENEB_WIDTH = 320, DENEB_HEIGHT = 240,
	DENEB_STRIP_Y = 207, DENEB_STRIP_ROWS = 5,
	DENEB_PERIOD = 64, DENEB_TICK_MS = 50
};

static inline void deneb_activity(unsigned short *pixels, unsigned int frame)
{
	unsigned int phase = (frame + 8) % DENEB_PERIOD;
	int x, y, center;

	/* Ease into the turns with 3t^2 - 2t^3 in fixed point. */
	if (phase > 32)
		phase = DENEB_PERIOD - phase;
	center = 12 + (135 * phase * phase * (96 - 2 * phase) + 16384) / 32768;

	for (x = 0; x < 160; x++) {
		int d = x < center ? center - x : x - center;
		int edge = x < 80 ? x : 159 - x;
		int glow = d < 32 ? 32 - d : 0;
		int track = edge < 16 ? edge : 16;

		for (y = 0; y < DENEB_STRIP_ROWS; y++) {
			int row = y < 2 ? 2 - y : y - 2;
			int light = glow * glow / (32 + row * row * 36);
			int base = row == 0 ? track : 0;
			int r = light * light / 42;
			int g = 3 + base + light * 5 / 4;
			int b = 4 + base / 2 + light * 19 / 32;
			unsigned short color = (r << 11) | (g << 5) | b;

			if (d + row * 2 <= 3)
				color = 0xffff;
			pixels[(DENEB_STRIP_Y + y) * DENEB_WIDTH + 80 + x] = color;
		}
	}
}

#endif
