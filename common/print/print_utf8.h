/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_PRINT_UTF8_H
#define DENEB_PRINT_UTF8_H

#include <stddef.h>

static inline int utf8_trailing_bytes(int lead)
{
    if (lead < 0xc2 || lead > 0xf4)
        return 0;
    return lead < 0xe0 ? 1 : lead < 0xf0 ? 2 : 3;
}

static inline int valid_utf8_trailing_byte(int c, int lead)
{
    int min = lead == 0xe0 ? 0xa0 : lead == 0xf0 ? 0x90 : 0x80;
    int max = lead == 0xed ? 0x9f : lead == 0xf4 ? 0x8f : 0xbf;
    return c >= min && c <= max;
}

static inline size_t utf8_character_length(const unsigned char *text)
{
    int lead = text[0];
    int count = utf8_trailing_bytes(lead);
    if (!count)
        return 0;
    for (int i = 1; i <= count; i++) {
        if (!valid_utf8_trailing_byte(text[i], lead))
            return 0;
        lead = 0;
    }
    return (size_t)count + 1;
}

#endif
