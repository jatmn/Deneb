/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_TEST_LOG_FIXTURE_H
#define DENEB_TEST_LOG_FIXTURE_H

#include "../../common/tests/fixture_host.h"

/* logd drops the 16-byte timestamp after daemon.warning. Match the full
 * datagram payload, including any bytes after an unexpected NUL. */
static inline bool ui_warning_is(const char *line, size_t len, const char *text)
{
    FIXTURE_MESSAGE(message, 80, size, "deneb-ui[%d]: %s", (int)getpid(), text);
    return len == 20 + (size_t)size && !memcmp(line, "<28>", 4) &&
           line[19] == ' ' && !memcmp(line + 20, message, (size_t)size);
}

#endif
