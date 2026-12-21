/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_IMAGE_INSTALL_H
#define DENEB_IMAGE_INSTALL_H

#include "install_file.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

/* Private RAM storage for the one copy that is checked and written. The
 * image mounts /tmp as tmpfs. */
#ifndef DENEB_INSTALL_DIR
#define DENEB_INSTALL_DIR "/tmp/deneb-install"
#endif
#define DENEB_INSTALL_FILE DENEB_INSTALL_DIR "/image"

/* Only the offline recorder exercises recovery. In particular, never
 * fall back to the system sysupgrade or include it in an image build. */
#if defined(DENEB_IMAGE_INSTALL_RECOVERY) && \
    (!defined(DENEB_IMAGE_INSTALL) || !defined(DENEB_SYSUPGRADE) || \
     defined(DENEB_IMAGE_BOOT) || defined(DENEB_RAM_PREVIEW))
#error "Deneb release recovery requires the host install recorder"
#endif

/* The result of preparing one USB file. */
enum image_install_verdict {
    IMAGE_INSTALL_COPIED,       /* copied, not yet checked */
    IMAGE_INSTALL_UPDATE,       /* newer signed Deneb image: settings are kept */
#ifdef DENEB_IMAGE_INSTALL_RECOVERY
    IMAGE_INSTALL_REINSTALL,    /* same release: settings are kept */
    IMAGE_INSTALL_DOWNGRADE,    /* older release: settings are erased */
#endif
    IMAGE_INSTALL_STOCK,        /* UltiMaker omega2.bin: settings are erased */
    IMAGE_INSTALL_COPY_FAILED,
    IMAGE_INSTALL_NO_SPACE,
    IMAGE_INSTALL_BAD_SIGNATURE,
    IMAGE_INSTALL_WRONG_BOARD,
    IMAGE_INSTALL_NOT_NEWER,    /* same or older outside recovery, or a test image */
    IMAGE_INSTALL_NO_VERSION,   /* this build has no release version to compare */
    IMAGE_INSTALL_CONTROLLER,   /* other controller firmware: no programmer yet */
    IMAGE_INSTALL_STOCK_ARCHIVE, /* the UltiMaker download itself, not omega2.bin */
    IMAGE_INSTALL_RAW_OPENWRT,
    IMAGE_INSTALL_LEGACY,
    IMAGE_INSTALL_UNKNOWN,
    IMAGE_INSTALL_CHECK_ERROR,  /* usign or a read failed: no verdict */
    IMAGE_INSTALL_VERDICTS
};

/* Only these plans keep a checked copy for confirmation. */
static inline bool image_install_offered(enum image_install_verdict verdict)
{
#ifdef DENEB_IMAGE_INSTALL_RECOVERY
    if (verdict == IMAGE_INSTALL_REINSTALL || verdict == IMAGE_INSTALL_DOWNGRADE)
        return true;
#endif
    return verdict == IMAGE_INSTALL_UPDATE || verdict == IMAGE_INSTALL_STOCK;
}

struct image_install_plan {
    enum image_install_verdict verdict;
    char os[24], controller[24];
#ifdef DENEB_IMAGE_INSTALL_RECOVERY
    char installed_os[24];
#endif
    /* Identity of the checked private copy, compared again before writing. */
    uint64_t size;
    dev_t dev;
    ino_t ino;
    int64_t mtime_sec, mtime_nsec;
};

/* Replace any earlier copy with a new empty private file and return it
 * open for reading and writing, or -1. */
int image_install_private(void);

/* Copy source into private_fd from offset 0. Refuses first, with
 * IMAGE_INSTALL_NO_SPACE, unless free RAM and the private file system both
 * have room for the whole file plus a reserve. Returns COPIED, or the
 * reason it failed. cancel may be NULL. */
enum image_install_verdict image_install_copy(int source, int private_fd, const atomic_bool *cancel);

/* Judge only the private copy: signature first, then board and flash layout
 * (install_file_classify), then the version rule against what is installed.
 * A signed update is cut to its sysupgrade payload. check_error is set by
 * the verifier when it could not run. The copy becomes read-only. */
void image_install_check(int private_fd, const struct install_file_verifier *verifier, const bool *check_error,
                         const char *installed_os, const char *installed_controller,
                         struct image_install_plan *plan);

/* True when private_fd is still the checked copy at DENEB_INSTALL_FILE
 * and a recovery decision still describes the installed release. */
bool image_install_unchanged(int private_fd, const struct image_install_plan *plan);

/* Remove the private copy and close it. */
void image_install_discard(int private_fd);

/* The executor. No image build defines DENEB_IMAGE_INSTALL, and the image
 * policy check fails when a Deneb binary links it. Call only while holding
 * the exclusive maintenance lock. It hands the checked copy to OpenWrt's
 * sysupgrade once. Updates and reinstalls keep settings. Downgrades and
 * UltiMaker firmware discard them.
 * NOT_STARTED means sysupgrade never ran, so nothing was stopped; FAILED
 * means it ran and did not succeed. */
enum image_install_write_result {
    IMAGE_INSTALL_WRITE_NOT_STARTED,
    IMAGE_INSTALL_WRITE_FAILED,
    IMAGE_INSTALL_WRITE_DONE,
};
#ifdef DENEB_IMAGE_INSTALL
enum image_install_write_result image_install_write(int private_fd, const struct image_install_plan *plan);
#endif

#endif
