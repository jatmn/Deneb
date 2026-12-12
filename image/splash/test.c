/* SPDX-License-Identifier: MPL-2.0 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <deneb-activity.h>

static const unsigned char art[] = {
#include <deneb-art.inc>
};

int main(void)
{
    static unsigned short panel[320 * 240], first[320 * 240];
    int left = 320, right = 0, previous = -1;
    assert(sizeof(art) < 116 * 116 * 2); /* Smaller than the old icon */
    memset(panel, 0x55, sizeof(panel));
    for (unsigned frame = 0; frame <= DENEB_PERIOD; ++frame) {
        deneb_activity(panel, frame);
        int peak = -1;
        for (int y = 0; y < 240; ++y) {
            for (int x = 0; x < 320; ++x) {
                unsigned short pixel = panel[y * 320 + x];
                if (x < 80 || x >= 240 || y < 207 || y >= 212)
                    assert(pixel == 0x5555);
                if (y == 209 && pixel == 0xffff)
                    peak = x;
            }
        }
        assert(peak >= 80 && peak < 240);
        if (peak < left) left = peak;
        if (peak > right) right = peak;
        if (frame == 0)
            memcpy(first, panel, sizeof(first));
        else
            assert(peak - previous <= 7 && previous - peak <= 7);
        previous = peak;
    }
    assert(right - left >= 130);
    assert(!memcmp(first, panel, sizeof(first)));
    return fwrite(art, 1, sizeof(art), stdout) != sizeof(art);
}
