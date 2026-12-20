/* SPDX-License-Identifier: MPL-2.0 */
/* Host fixtures only. Reject any write outside the two image sections.
 * Record only the encryption mode or removal in the test directory. */
#ifndef DENEB_TEST_UCI_H
#define DENEB_TEST_UCI_H
#include <assert.h>
#include <stdlib.h>
#include <fcntl.h>
#include <sys/stat.h>

#define UCI_OK 0
struct uci_element { const char *name; };
struct uci_section {
    struct uci_element e;
    struct uci_package *package;
    const char *type;
};
struct uci_package { struct uci_section sections[3]; };
struct uci_context {
    struct uci_package package;
    unsigned changes;
    const char *mode;
};
struct uci_ptr {
    struct uci_package *p;
    struct uci_section *s;
    const char *package, *section, *option, *value;
};
#define uci_foreach_element(list, it) \
    for (int i = 0; i < 3 && ((it) = &(*(list))[i].e); ++i)
#define uci_to_section(element) ((struct uci_section *)(element))

static struct uci_context *uci_alloc_context(void)
{
    return calloc(1, sizeof(struct uci_context));
}

static void uci_free_context(struct uci_context *ctx)
{
    free(ctx);
}

static int uci_load(struct uci_context *ctx, const char *name, struct uci_package **out)
{
    *out = &ctx->package;
    struct uci_section *s = (*out)->sections;
    s[0] = (struct uci_section){{"radio0"}, *out, "wifi-device"};
    s[1] = (struct uci_section){{"sta"}, *out, "wifi-iface"};
    s[2] = (struct uci_section){{"other"}, *out,
        access("second-iface", F_OK) == 0 ? "wifi-iface" : "other"};
    return strcmp(name, "wireless");
}

static struct uci_section *uci_lookup_section(struct uci_context *ctx,
    struct uci_package *p, const char *name)
{
    (void)ctx;
    for (int i = 0; i < 3; i++)
        if (!strcmp(name, p->sections[i].e.name)) return &p->sections[i];
    return NULL;
}

static const char *uci_lookup_option_string(struct uci_context *ctx,
    struct uci_section *s, const char *name)
{
    if (s != &ctx->package.sections[1]) return NULL;
    if (!strcmp(name, "mode")) return access("wrong-mode", F_OK) == 0 ? "ap" : "sta";
    if (!strcmp(name, "device")) return "radio0";
    if (!strcmp(name, "network")) return "wwan";
    if (!strcmp(name, "ssid")) return "Test ' station";
    return NULL;
}

static int uci_set(struct uci_context *ctx, struct uci_ptr *ptr)
{
    if (ptr->p != &ctx->package) return -1;
    if (!strcmp(ptr->option, "disabled") && !strcmp(ptr->value, "1")) {
        ctx->changes |= ptr->s == &ctx->package.sections[0] ? 32 : 64;
        return UCI_OK;
    }
    if (!ptr->value[0]) {
        if (ptr->s != &ctx->package.sections[1]) return -1;
        if (!strcmp(ptr->option, "ssid")) ctx->changes |= 128;
        else if (!strcmp(ptr->option, "key")) ctx->changes |= 256;
        else if (!strcmp(ptr->option, "encryption")) ctx->changes |= 512;
        else return -1;
        ctx->mode = "removed";
        return UCI_OK;
    }
    if (!strcmp(ptr->option, "disabled") && !strcmp(ptr->value, "0")) {
        ctx->changes |= ptr->s == &ctx->package.sections[0] ? 1 : 2;
    } else if (ptr->s != &ctx->package.sections[1]) {
        return -1;
    } else if (!strcmp(ptr->option, "ssid")) {
        if (strcmp(ptr->value, "Test ' station")) return -1;
        ctx->changes |= 4;
    } else if (!strcmp(ptr->option, "key")) {
        if (strcmp(ptr->value, "Synthetic key")) return -1;
        ctx->changes |= 8;
    } else if (!strcmp(ptr->option, "encryption")) {
        ctx->changes |= 16;
        ctx->mode = ptr->value;
    } else return -1;
    return UCI_OK;
}

static int uci_commit(struct uci_context *ctx, struct uci_package **p, bool overwrite)
{
    int lease = deneb_background_action_share("./tmp/deneb-maintenance.lock");
    if (lease >= 0) {
        close(lease);
        return -1;
    }
    if (overwrite || *p != &ctx->package || (ctx->changes != 31 && ctx->changes != (31 << 5)) ||
        !access("fail-commit", F_OK)) return -1;
    if (!access("missing-wireless", F_OK)) return UCI_OK;
    /* Model a replacement inode with wider permissions. Never write keys. */
    int fd = open("etc/config/replacement", O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) return -1;
    int rc = fchmod(fd, 0644);
    if (close(fd) || rc || rename("etc/config/replacement", "etc/config/wireless"))
        return -1;
    FILE *f = fopen("committed-mode", "w");
    if (!f) return -1;
    fputs(ctx->mode, f);
    return fclose(f);
}
#endif
