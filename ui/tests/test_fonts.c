/* SPDX-License-Identifier: MPL-2.0 */
#include "app_fonts.h"
#include "misc/lv_text_private.h"
/* Exercise the same UTF-8 decoding and English fallback as the panel. */
#include "../src/locale.c"

static bool renders(const lv_font_t *font, uint32_t cp)
{
    lv_font_glyph_dsc_t glyph = {0};
    if (!lv_font_get_glyph_dsc(font, &glyph, cp, 0) || glyph.is_placeholder ||
        !glyph.resolved_font || !glyph.adv_w)
        return false;
    if (cp == ' ')
        return true;
    if (!glyph.box_w || !glyph.box_h)
        return false;
    if (glyph.resolved_font != font &&
        (glyph.ofs_y < -font->base_line ||
         glyph.box_h + glyph.ofs_y > font->line_height - font->base_line))
        return false;
    lv_draw_buf_t *buf = lv_draw_buf_create(glyph.box_w, glyph.box_h, LV_COLOR_FORMAT_A8, 0);
    if (!buf)
        return false;
    bool visible = false;
    if (lv_font_get_glyph_bitmap(&glyph, buf)) {
        for (int y = 0; y < glyph.box_h && !visible; ++y) {
            const uint8_t *row = lv_draw_buf_goto_xy(buf, 0, y);
            for (int x = 0; x < glyph.box_w; ++x)
                visible |= row[x] != 0;
        }
    }
    lv_draw_buf_destroy(buf);
    return visible;
}

/* The fallback is a CJK face. Its Latin punctuation, such as U+2019 and
 * U+2026, fills a whole ideograph cell and leaves a gap inside a word. */
static bool full_width(const lv_font_t *font, uint32_t cp, unsigned px)
{
    lv_font_glyph_dsc_t glyph = {0};
    return cp < 0x2E80 && lv_font_get_glyph_dsc(font, &glyph, cp, 0) &&
           glyph.resolved_font != font && glyph.adv_w >= px;
}

static bool check(const char *name, const char *key, const char *text, bool catalog)
{
    bool ok = true;
    const lv_font_t *fonts[] = {&deneb_font_12, &deneb_font_14, &deneb_font_16};
    for (uint32_t i = 0; text[i];) {
        uint32_t cp = lv_text_encoded_next(text, &i);
        if (cp == '\n' || cp == '\r')
            continue;
        for (unsigned f = 0; f < 3; ++f) {
            if (!renders(fonts[f], cp)) {
                fprintf(stderr, "%s %s: U+%04X missing at %u px\n", name, key, cp, 12 + 2 * f);
                ok = false;
            } else if (catalog && full_width(fonts[f], cp, 12 + 2 * f)) {
                fprintf(stderr, "%s %s: U+%04X is as wide as an ideograph at %u px. Use ASCII.\n",
                        name, key, cp, 12 + 2 * f);
                ok = false;
            }
        }
    }
    return ok;
}

int main(int argc, char **argv)
{
    lv_init();
    deneb_fonts_init();
    bool ok = argc > 1;
    for (int i = 0; i < EN_DEFAULT_COUNT; ++i)
        ok &= check("defaults", en_defaults[i].key, en_defaults[i].val, true);
    /* Files after --staged only add glyphs, such as the wide punctuation
     * that a file name from a computer can carry. They are not catalogs. */
    bool catalog = true;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--staged")) {
            catalog = false;
            continue;
        }
        locale_catalog_t *loaded = load_catalog(argv[i]);
        if (!loaded)
            return 1;
        for (int j = 0; j < EN_DEFAULT_COUNT + loaded->extra_count; ++j) {
            if (!loaded->value_offsets[j])
                continue;
            const char *key = j < EN_DEFAULT_COUNT ? en_defaults[j].key :
                loaded->strings + loaded->extra_keys[j - EN_DEFAULT_COUNT];
            ok &= check(argv[i], key, loaded->strings + loaded->value_offsets[j] - 1, catalog);
        }
        free(loaded);
    }
    lv_deinit();
    return ok ? 0 : 1;
}
