// SPDX-License-Identifier: MPL-2.0
/* Model the kernel inputs and record every access to the synthetic RAM. */
#include <assert.h>
#include <openssl/evp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint32_t u32;
typedef uint8_t u8;
#define __init
#define SZ_128M (128U << 20)
#define BASE (64U << 20)
#define BYTES 21233843U

static unsigned long fw_arg0 = 2;
static char arcs_cmdline[1024], report[160];
static u8 buffer[BYTES];
static unsigned int reads, ram_end = SZ_128M, kernel_end = 16U << 20;
static int memory = 1, reserved, printer = 1;

#define pr_warn(...) ((void)0)
#define pr_info(...) snprintf(report, sizeof(report), __VA_ARGS__)
#define __pa_symbol(symbol) kernel_end
#define memblock_end_of_DRAM() ram_end
#define of_get_flat_dt_root() 0

static int of_flat_dt_is_compatible(int root, const char *model)
{
    assert(root == 0 && !strcmp(model, "ultimaker,um2-connect"));
    return printer;
}

static int memblock_is_region_memory(unsigned int start, unsigned int len)
{
    assert(start == BASE && len == BYTES);
    return memory;
}

static int memblock_is_region_reserved(unsigned int start, unsigned int len)
{
    assert(start == BASE && len == BYTES);
    return reserved;
}

static int kstrtouint(const char *s, int base, unsigned int *value)
{
    char *end;
    *value = strtoul(s, &end, base);
    return *end != 0;
}

static const u8 *KSEG1ADDR(unsigned int start)
{
    assert(start == BASE);
    reads++;
    return buffer;
}

static u32 crc32_le(u32 seed, const u8 *data, size_t len)
{
    while (len--) {
        seed ^= *data++;
        for (int bit = 0; bit < 8; bit++)
            seed = (seed >> 1) ^ ((seed & 1) ? 0xedb88320U : 0);
    }
    return seed;
}

#define SHA256_DIGEST_SIZE 32
struct sha256_state {
    EVP_MD_CTX *ctx;
    size_t offset;
};

static void sha256_init(struct sha256_state *s)
{
    s->offset = 0;
    s->ctx = EVP_MD_CTX_new();
    assert(s->ctx && EVP_DigestInit_ex(s->ctx, EVP_sha256(), NULL));
}

static void sha256_update(struct sha256_state *s, const u8 *data, unsigned int len)
{
    assert(len && len <= BYTES - s->offset);
    assert(!memcmp(data, buffer + s->offset, len));
    assert(EVP_DigestUpdate(s->ctx, data, len));
    s->offset += len;
}

static void sha256_final(struct sha256_state *s, u8 *out)
{
    unsigned int len;
    assert(s->offset == BYTES);
    assert(EVP_DigestFinal_ex(s->ctx, out, &len) && len == SHA256_DIGEST_SIZE);
    EVP_MD_CTX_free(s->ctx);
}

static char *bin2hex(char *dst, const void *src, size_t count)
{
    const u8 *in = src;
    for (size_t i = 0; i < count; i++, dst += 2)
        sprintf(dst, "%02x", in[i]);
    return dst;
}

#include "deneb-stock.h"

static void reject(void)
{
    reads = 0;
    report[0] = 0;
    deneb_stock_measure();
    assert(!reads && !report[0]);
}

int main(void)
{
    const char prefix[] = " 0x80000000 deneb.stock=";
    const char *bad[] = {"", "${filesize}", "14400B", "14400B2", "14400B4",
                         "14400B3x", "14400B3 ", "14400B3\n", "014400B3",
                         "14400B!", "14400B3 deneb.stock=14400B3"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
        snprintf(arcs_cmdline, sizeof(arcs_cmdline), "%s%s", prefix, bad[i]);
        reject();
    }
    strcpy(arcs_cmdline, " 0x84000000 deneb.stock=14400B3");
    reject();
    snprintf(arcs_cmdline, sizeof(arcs_cmdline), "%s14400B3", prefix);
    fw_arg0 = 1;
    reject();
    fw_arg0 = 3;
    reject();
    fw_arg0 = 2;
    printer = 0;
    reject();
    printer = 1;
    ram_end = SZ_128M / 2;
    reject();
    ram_end = SZ_128M;
    kernel_end = BASE + 1;
    reject();
    kernel_end = BASE;
    memory = 0;
    reject();
    memory = 1;
    reserved = 1;
    reject();
    reserved = 0;

    /* Independent gzip trailer and sha256sum for 21,233,843 zero bytes. */
    const char expected[] = "Deneb stock RAM length=14400b3 crc32=f2b0b375 sha256="
        "19aa7bb068ffadd4231dbef5bfc268213e3e6ea6d28bd9982751f065bfe29e41\n";
    deneb_stock_measure();
    assert(reads == 1 && !strcmp(report, expected));
    snprintf(arcs_cmdline, sizeof(arcs_cmdline), "%s14400b3", prefix);
    deneb_stock_measure();
    assert(reads == 2 && !strcmp(report, expected));
    const size_t positions[] = {0, BYTES / 2, BYTES - 1};
    for (size_t i = 0; i < sizeof(positions) / sizeof(*positions); i++) {
        buffer[positions[i]] ^= 1;
        deneb_stock_measure();
        assert(reads == 2 * i + 3 && strlen(report) == strlen(expected));
        assert(!strstr(report, "crc32=f2b0b375"));
        assert(strstr(report, "sha256=") &&
               strcmp(strstr(report, "sha256="), strstr(expected, "sha256=")));
        buffer[positions[i]] ^= 1;
        deneb_stock_measure();
        assert(!strcmp(report, expected));
    }
    puts("PASS: stock RAM handoff, memory guards, full CRC-32 and SHA-256");
    return 0;
}
