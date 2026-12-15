/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_COMMON_INSTALL_FILE_H
#define DENEB_COMMON_INSTALL_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Sort a candidate install file by content. The file name never counts.
 * Nothing here writes, extracts, mounts or executes anything. This is the
 * one owner of the signed package format rules; the host shell checkers
 * call it through tools/install-file-check.c. */
enum install_file_kind {
    INSTALL_FILE_UNKNOWN,
    /* Identification only: the Deneb envelope marker is present, but
     * nothing in the file has been authenticated yet. */
    INSTALL_FILE_DENEB_UNVERIFIED,
    INSTALL_FILE_DENEB_SIGNED_VALID,
    INSTALL_FILE_DENEB_BAD_SIGNATURE,
    INSTALL_FILE_WRONG_BOARD_OR_LAYOUT,
    INSTALL_FILE_STOCK_ULTIMAKER,
    INSTALL_FILE_RAW_OPENWRT,
    INSTALL_FILE_LEGACY_DENEB_PACKAGE,
    /* A read failed at a recorded UltiMaker size. Not a verdict on the
     * file: treat the whole scan as incomplete. */
    INSTALL_FILE_READ_ERROR,
    INSTALL_FILE_KINDS
};

/* install_file.c, in the printer build. Reads the header, the envelope
 * trailer and at most 256 tar headers. A file with the exact size and
 * magic of a recorded UltiMaker release is read in full, about 21 MB, and
 * is UltiMaker firmware only when its SHA-256 matches. A read error there
 * returns INSTALL_FILE_READ_ERROR. A Deneb file is
 * INSTALL_FILE_DENEB_UNVERIFIED: never act on that result. */
enum install_file_kind install_file_identify(int fd, uint64_t size);
const char *install_file_kind_name(enum install_file_kind kind);

/* install_file_verify.c, in the printer's update scan and the host
 * checkers. The verifier comes from the caller: install_file_usign.c on
 * the printer, host openssl in tools/install-file-check.c. */

/* Return true only when signature is a valid signature under a trusted
 * key over exactly bytes [0, length) of fd. No verifier, or a failed
 * call, classifies every Deneb file as a bad signature. */
struct install_file_verifier {
    bool (*verify)(void *context, int fd, uint64_t length, const uint8_t signature[64]);
    void *context;
};

struct install_file_report {
    const char *reason;    /* why the file is not a valid Deneb image */
    uint64_t payload_size; /* signed sysupgrade bytes [0, payload_size) */
    uint64_t kernel_size;  /* compressed kernel after the 64-byte uImage header */
    char os[24], controller[24];
};

/* Identify, then verify a regular file. A Deneb file is authenticated
 * before any metadata is parsed, then its exact metadata record, uImage,
 * fwtool trailer, SquashFS start and printer profile are checked. A change
 * in size, inode or modification time returns INSTALL_FILE_UNKNOWN. Run it
 * on a private copy that cannot change. report may be NULL. */
enum install_file_kind install_file_classify(int fd, const struct install_file_verifier *verifier,
                                             struct install_file_report *report);

/* Check the layout and printer profile of an unsigned sysupgrade image in
 * bytes [0, size). Returns NULL when it passes, otherwise the reason. */
const char *install_file_check_layout(int fd, uint64_t size, uint64_t *kernel_size);

/* Write the canonical signed metadata record. Returns NULL, or the reason
 * the versions are refused. */
const char *install_file_metadata(const char *os, const char *controller, char *out, size_t out_size);

/* Three decimal components of at most six digits, without leading zeros. */
bool install_file_version_valid(const char *version);

/* The version rule: compare component by component. Returns 1 when
 * offered is newer than installed, 0 when they are the same, -1 when
 * offered is older, and INSTALL_FILE_VERSION_INVALID when either is not a
 * valid version, such as a test build. */
#define INSTALL_FILE_VERSION_INVALID (-2)
int install_file_version_compare(const char *installed, const char *offered);

/* The image version rules of image/version.sh. A release is a valid version
 * other than 0.0.0. A test build is 0.0.0-test+ and 12 lowercase hex digits
 * of its commit, then .dirty for a checkout with changes. Test images sign
 * as 0.0.0, which is older than every release. */
bool install_file_version_release(const char *version);
bool install_file_version_test(const char *version);

/* The version file an image carries, image/version.sh's deneb_version_file. */
#ifndef DENEB_VERSION_FILE
#define DENEB_VERSION_FILE "/etc/deneb/version"
#endif
#define INSTALL_FILE_VERSION_SIZE 64

/* Read an image version file as deneb_version_read does: a regular file,
 * not a link, of at most 64 bytes, holding one release or test version and
 * a newline. Copies the version to out and returns true, or returns false
 * with out empty. */
bool install_file_read_version(const char *path, char out[INSTALL_FILE_VERSION_SIZE]);

/* The controller firmware version every valid file carries. */
extern const char install_file_controller_version[];

/* install_file_usign.c, the printer's verifier: OpenWrt's usign with the
 * image's trusted key. Pass a struct install_file_usign as the context.
 * It refuses a signature whose S is not below the group order, as openssl
 * does. error is set when the check could not run: the key is missing or
 * malformed, usign cannot start or ends abnormally, or a read fails. That
 * result is no verdict on the file. */
struct install_file_usign {
    const char *program; /* usign binary */
    const char *key;     /* trusted public key in usign's format */
    bool error;
};
bool install_file_usign_verify(void *context, int fd, uint64_t length, const uint8_t signature[64]);

/* The controller firmware pinned by the signed metadata. */
extern const char install_file_controller_sha256[];

#endif
