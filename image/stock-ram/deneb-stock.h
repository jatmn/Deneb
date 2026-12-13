/* SPDX-License-Identifier: MPL-2.0 */
/* Included only by the diagnostic build of arch/mips/kernel/setup.c. */
#ifdef __KERNEL__
#include <linux/crc32.h>
#include <linux/kstrtox.h>
#endif

#define DENEB_STOCK_BASE 0x04000000U
#define DENEB_STOCK_BYTES 0x014400b3U

static void __init deneb_stock_measure(void)
{
	/* Ralink joins the go arguments with a leading space in arcs_cmdline.
	 * The normal kernel command line still comes from the device tree.
	 */
	static const char prefix[] = " 0x80000000 deneb.stock=";
	const char *hex = arcs_cmdline + sizeof(prefix) - 1;
	unsigned int bytes;
	u32 crc;

	if (fw_arg0 != 2 || strncmp(arcs_cmdline, prefix, sizeof(prefix) - 1) ||
	    strlen(hex) != 7 || strspn(hex, "0123456789abcdefABCDEF") != 7 ||
	    kstrtouint(hex, 16, &bytes) || bytes != DENEB_STOCK_BYTES) {
		pr_warn("Deneb stock RAM: missing or invalid handoff\n");
		return;
	}

	/* Only the known printer and fixed, non-overlapping RAM window.
	 * Neither an address nor the extent of the read is caller-selectable.
	 */
	if (!of_flat_dt_is_compatible(of_get_flat_dt_root(), "ultimaker,um2-connect") ||
	    memblock_end_of_DRAM() < SZ_128M ||
	    __pa_symbol(&_end) > DENEB_STOCK_BASE ||
	    !memblock_is_region_memory(DENEB_STOCK_BASE, bytes) ||
	    memblock_is_region_reserved(DENEB_STOCK_BASE, bytes)) {
		pr_warn("Deneb stock RAM: unavailable memory window\n");
		return;
	}

	/* Read once through the uncached alias, before Linux reuses this RAM.
	 * The host compares the observation with the independently pinned file.
	 */
	crc = crc32_le(~0U, (const u8 *)KSEG1ADDR(DENEB_STOCK_BASE), bytes) ^ ~0U;
	pr_info("Deneb stock RAM length=%x crc32=%08x\n", bytes, crc);
}
