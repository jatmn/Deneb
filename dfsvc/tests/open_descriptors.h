/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_DF_TEST_OPEN_DESCRIPTORS_H
#define DENEB_DF_TEST_OPEN_DESCRIPTORS_H
#include "../../common/tests/fixture_fd.h"

/* The directory's own descriptor is counted equally in every sample. */
static unsigned open_descriptors(void)
{
    return count_fd_entries(false);
}
#endif
