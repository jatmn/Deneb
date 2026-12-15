/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_COMMON_INSTALL_FILE_H
#define DENEB_COMMON_INSTALL_FILE_H

#include <stdbool.h>
#include <stdint.h>

/* Sort a candidate install file by content. The file name never counts.
 * Nothing here writes, extracts, mounts or executes anything. */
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
    INSTALL_FILE_KINDS
};

/* Return true only when signature is a valid signature under a trusted
 * key over exactly bytes [0, length) of fd. No verifier, or a failed
 * call, classifies every Deneb file as a bad signature. */
struct install_file_verifier {
    bool (*verify)(void *context, int fd, uint64_t length, const uint8_t signature[64]);
    void *context;
};

/* Cheap structural pass for a scan: reads the header, the envelope
 * trailer and at most 256 tar headers. A Deneb file reports
 * INSTALL_FILE_DENEB_UNVERIFIED. A stock result means only the exact size
 * and magic of a known UltiMaker release. Never act on this result. */
enum install_file_kind install_file_identify(int fd, uint64_t size);

/* Full checks for one identified file. A Deneb file is authenticated
 * before any metadata is parsed, then its metadata, uImage, fwtool
 * trailer, SquashFS start and board are checked. A stock file must match
 * the recorded SHA-256. Run it on a private copy that cannot change. */
enum install_file_kind install_file_verify(int fd, uint64_t size, enum install_file_kind identified,
                                           const struct install_file_verifier *verifier);

/* fstat, identify and verify a regular file. A change in size, inode or
 * modification time during the checks returns INSTALL_FILE_UNKNOWN. */
enum install_file_kind install_file_classify(int fd, const struct install_file_verifier *verifier);

const char *install_file_kind_name(enum install_file_kind kind);

#endif
