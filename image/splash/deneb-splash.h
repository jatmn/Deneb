/* SPDX-License-Identifier: MPL-2.0 */
/* Included once by fbtft-core.c in the Deneb ramips target. */
#include <linux/of.h>
#include <linux/xz.h>
#include "deneb-activity.h"

static const u8 deneb_art[] = {
#include "deneb-art.inc"
};

struct deneb_splash {
	struct delayed_work work;
	struct fbtft_par *par;
	unsigned int frame;
};

static void deneb_tick(struct work_struct *work)
{
	struct deneb_splash *s = container_of(to_delayed_work(work),
					     struct deneb_splash, work);
	struct fbtft_par *par = s->par;

	deneb_activity((u16 *)par->info->screen_buffer, ++s->frame);
	par->fbtftops.update_display(par, DENEB_STRIP_Y,
				    DENEB_STRIP_Y + DENEB_STRIP_ROWS - 1);
	/* Bound the work even if userspace never opens the display. */
	if (s->frame < 60000 / DENEB_TICK_MS)
		schedule_delayed_work(&s->work, msecs_to_jiffies(DENEB_TICK_MS));
}

static void deneb_first_frame(struct fbtft_par *par)
{
	struct fb_info *info = par->info;
	struct xz_buf buf = {
		.in = deneb_art, .in_size = sizeof(deneb_art),
		.out = info->screen_buffer, .out_size = DENEB_WIDTH * DENEB_HEIGHT * 2,
	};
	struct xz_dec *dec;
	enum xz_ret result;

	if (!of_machine_is_compatible("ultimaker,um2-connect") ||
	    !of_device_is_compatible(info->device->of_node, "ilitek,ili9341") ||
	    info->var.rotate != 90 || info->var.xres != DENEB_WIDTH ||
	    info->var.yres != DENEB_HEIGHT || info->var.bits_per_pixel != 16 ||
	    info->fix.line_length != DENEB_WIDTH * 2 || info->fix.smem_len != buf.out_size)
		return;

	dec = xz_dec_init(XZ_SINGLE, 0);
	if (!dec)
		return;
	result = xz_dec_run(dec, &buf);
	xz_dec_end(dec);
	if (result != XZ_STREAM_END || buf.out_pos != buf.out_size ||
	    buf.in_pos != buf.in_size) {
		memset(info->screen_buffer, 0, buf.out_size);
		dev_warn(info->device, "invalid Deneb boot artwork\n");
		return;
	}

	dev_info(info->device, "deneb-splash-v2\n");
	par->splash = devm_kzalloc(info->device, sizeof(*par->splash), GFP_KERNEL);
	if (!par->splash)
		return;
	par->splash->par = par;
	INIT_DELAYED_WORK(&par->splash->work, deneb_tick);
	deneb_activity((u16 *)info->screen_buffer, 0);
}

/* Drain the last SPI write before handing the buffer to the first opener.
 * No later open or close restarts the animation. */
static void deneb_stop(struct fbtft_par *par)
{
	if (par->splash)
		cancel_delayed_work_sync(&par->splash->work);
}

static int deneb_open(struct fb_info *info, int user)
{
	deneb_stop(info->par);
	return 0;
}
