/* SPDX-License-Identifier: MPL-2.0 */
/* Included only by the diagnostic build of arch/mips/kernel/setup.c. */
#ifdef __KERNEL__
#include <crypto/sha2.h>
#include <linux/crc32.h>
#include <linux/hex.h>
#include <linux/string.h>
#endif

#define DENEB_STOCK_BASE 0x04000000U
#define DENEB_STOCK_BYTES 0x014400b3U

/* The host observes the actual transfer count from the bootloader.
 * Never substitute this fixed measurement size for that observation.
 */
static void __init deneb_stock_check(const char *expected_sha256)
{
	const unsigned int bytes = DENEB_STOCK_BYTES;
	struct sha256_state state;
	u8 chunk[256], digest[SHA256_DIGEST_SIZE];
	char hex_digest[2 * SHA256_DIGEST_SIZE + 1];
	const u8 *source;
	unsigned int offset, count;
	u32 crc = ~0U;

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
	/* Do not publish a fingerprint of unrelated memory on a bad load. */
	if (strcmp(hex_digest, expected_sha256)) {
		pr_warn("Deneb stock RAM: payload digest mismatch\n");
		return;
	}
	pr_info("Deneb stock RAM crc32=%08x sha256=%s\n", crc ^ ~0U, hex_digest);
}

static void __init deneb_stock_measure(void)
{
	deneb_stock_check("064f8343140225303648b448c7c69475af84079a28fafc712a305a9717e7a2bc");
}
