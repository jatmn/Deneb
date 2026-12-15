/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_COMMON_UPDATE_NOTICE_H
#define DENEB_COMMON_UPDATE_NOTICE_H

/* The last version that started, kept across an in-place update by
 * image/files/lib/upgrade/keep.d/deneb. First installation and factory
 * reset start without it, so they show no update notice. */
#ifndef DENEB_UPDATE_NOTICE_DIR
#define DENEB_UPDATE_NOTICE_DIR "/etc/deneb"
#endif
/* The image's version file, written by image/build.sh from the version
 * image/version.sh resolves: one line, at most 64 bytes. The image build
 * checks that it matches the version compiled into the programs. */
#define DENEB_IMAGE_VERSION_NAME "version"
#define DENEB_BOOTED_VERSION_NAME "booted-version"
#define DENEB_UPDATE_NOTICE_NAME "update-notice"

typedef struct {
    char version[64];
    char previous[64];
} deneb_update_notice_t;

/* The running version from DENEB_IMAGE_VERSION_NAME in dir. 1 with it in
 * out, 0 absent, -1 unreadable, -2 invalid. */
int deneb_update_notice_version(int dir, char out[64]);
/* Once per touchscreen start. Compares the running version with the last
 * one that started, then records the running version. 1 with a notice in
 * *out until it is dismissed, 0 without one, -1 when unreadable. Without a
 * valid version file it shows nothing and records nothing. */
int deneb_update_notice_check(int dir, deneb_update_notice_t *out);
/* 1 with a notice for the running version, 0 none, -1 unreadable. Never
 * writes. */
int deneb_update_notice_read(int dir, deneb_update_notice_t *out);
int deneb_update_notice_dismiss(int dir);

#endif
