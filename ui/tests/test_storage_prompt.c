/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "../src/screens/screen_print.c"
#include <assert.h>

int main(void)
{
    assert(locale_init("en") == 0);
    assert(!storage_prompt(DENEB_SD_READY));
    for (int state = DENEB_SD_UNKNOWN; state < DENEB_SD_READY; ++state) {
        const char *message = storage_prompt(state);
        assert(message && !strstr(message, "storage."));
        if (state == DENEB_SD_MISSING || state == DENEB_SD_TOO_SMALL) {
            assert(strstr(message, "Switch off"));
            assert(strstr(message, "4 GB minimum"));
            assert(strstr(message, "8 GB recommended"));
        }
        if (state == DENEB_SD_EMPTY) {
            assert(strstr(message, "Blank card verified"));
            assert(strstr(message, "cannot prepare"));
            assert(strstr(message, "4 GB minimum"));
            assert(strstr(message, "8 GB recommended"));
        }
        if (state == DENEB_SD_CHANGED)
            assert(strstr(message, "No data erased"));
        if (state == DENEB_SD_READ_ONLY || state == DENEB_SD_NO_VOLUME)
            assert(strstr(message, "another microSD card"));
    }
    return 0;
}
