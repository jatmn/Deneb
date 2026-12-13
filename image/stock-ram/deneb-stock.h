/* SPDX-License-Identifier: MPL-2.0 */
/* Included only by the diagnostic build of arch/mips/kernel/setup.c. */
#ifdef __KERNEL__
#include <crypto/sha2.h>
#include <linux/crc32.h>
#include <linux/hex.h>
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
	struct sha256_state state;
	u8 chunk[256], digest[SHA256_DIGEST_SIZE];
	char hex_digest[2 * SHA256_DIGEST_SIZE + 1];
	const u8 *source;
	unsigned int bytes, offset, count;
	u32 crc = ~0U;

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
	source = (const u8 *)KSEG1ADDR(DENEB_STOCK_BASE);
	sha256_init(&state);
	for (offset = 0; offset < bytes; offset += count) {
		count = bytes - offset;
		if (count > sizeof(chunk))
			count = sizeof(chunk);
		memcpy(chunk, source + offset, count);
		crc = crc32_le(crc, chunk, count);
		sha256_update(&state, chunk, count);
	}
	sha256_final(&state, digest);
	*bin2hex(hex_digest, digest, sizeof(digest)) = '\0';
	pr_info("Deneb stock RAM length=%x crc32=%08x sha256=%s\n",
		bytes, crc ^ ~0U, hex_digest);
}
