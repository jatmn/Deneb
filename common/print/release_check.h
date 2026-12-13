/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_RELEASE_CHECK_H
#define DENEB_RELEASE_CHECK_H

#define DENEB_RELEASE_SIZE 21

typedef enum {
    DENEB_RELEASE_FAILED,
    DENEB_RELEASE_NONE,
    DENEB_RELEASE_NEWER,
    DENEB_RELEASE_CURRENT,
    DENEB_RELEASE_DEVELOPMENT
} deneb_release_result_t;

/* One explicit request, on a worker thread. Only validated digits and
 * periods reach stable. Development builds have no version ordering. */
deneb_release_result_t deneb_check_release(const char *installed,
                                           char stable[DENEB_RELEASE_SIZE]);

#endif
