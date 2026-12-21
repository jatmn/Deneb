/* SPDX-License-Identifier: MPL-2.0 */
#include "admin_settings.h"
#include "background_action.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PREF "etc/deneb/touch-sound"

static int fail_sync;
static bool hide_in_write, hid_in_write, hide_at_lock;
int __real_fsync(int fd);
int __wrap_fsync(int fd)
{
    // The panel tries to hide the pages while a save holds the lock.
    if (hide_in_write) {
        hide_in_write = false;
        hid_in_write = deneb_web_pages_set(false);
    }
    if (fail_sync && !--fail_sync) {
        errno = EIO;
        return -1;
    }
    return __real_fsync(fd);
}

// The panel hides the pages after any earlier visibility check, just
// before a save takes the admin lock.
int __real_deneb_background_action_exclusive(const char *path);
int __wrap_deneb_background_action_exclusive(const char *path)
{
    if (hide_at_lock && strstr(path, "deneb-admin.lock")) {
        hide_at_lock = false;
        assert(deneb_web_pages_set(false));
    }
    return __real_deneb_background_action_exclusive(path);
}

int main(void)
{
    char root[] = "touch-pref-XXXXXX";
    int cwd = open(".", O_DIRECTORY | O_RDONLY);
    assert(cwd >= 0 && mkdtemp(root) && !chdir(root));
    assert(!mkdir("tmp", 0700) && !mkdir("etc", 0700) && !mkdir("etc/deneb", 0700));
    assert(deneb_touch_sound_enabled() == 0 && access(PREF, F_OK) && errno == ENOENT);
    assert(deneb_touch_sound_set(true) && deneb_touch_sound_enabled() == 1);

    // Neither a busy admin nor exclusive maintenance may change the setting.
    const char *locks[] = {"tmp/deneb-admin.lock", "tmp/deneb-maintenance.lock"};
    for (int i = 0; i < 2; i++) {
        int held = deneb_background_action_exclusive(locks[i]);
        assert(held >= 0 && !deneb_touch_sound_set(false));
        assert(deneb_touch_sound_enabled() == 1 && !close(held));
    }

    // A failed file sync preserves the old value. A failed directory sync
    // reports uncertainty even though the atomic rename is already visible.
    fail_sync = 1;
    assert(!deneb_touch_sound_set(false) && !fail_sync);
    assert(deneb_touch_sound_enabled() == 1);
    assert(access("etc/deneb/.touch-sound.tmp", F_OK) && errno == ENOENT);
    int old = open(PREF, O_RDONLY);
    assert(old >= 0);
    fail_sync = 2;
    assert(!deneb_touch_sound_set(false) && !fail_sync);
    char value[2];
    assert(read(old, value, 2) == 2 && value[0] == '1' && value[1] == '\n' && !close(old));
    assert(deneb_touch_sound_enabled() == 0);

    // Observe external replacement or loss on the very next read.
    assert(deneb_touch_sound_set(true));
    int fd = open(PREF, O_WRONLY | O_APPEND);
    assert(fd >= 0 && write(fd, "x", 1) == 1 && !close(fd));
    assert(deneb_touch_sound_enabled() == -1);
    assert(deneb_touch_sound_set(false) && deneb_touch_sound_enabled() == 0);
    assert(!unlink(PREF) && !symlink("/dev/null", PREF));
    assert(deneb_touch_sound_enabled() == -1 && !deneb_touch_sound_set(true));
    assert(!unlink(PREF) && !mkfifo(PREF, 0600));
    assert(deneb_touch_sound_enabled() == -1 && !deneb_touch_sound_set(true));
    assert(!unlink(PREF) && deneb_touch_sound_set(true) && !unlink(PREF));
    assert(deneb_touch_sound_enabled() == 0);

    // A Web save needs visible Web pages. Without a known page link,
    // it is refused and creates nothing.
    assert(!mkdir("www", 0700));
    assert(deneb_web_touch_sound_set(true) == 1 && access(PREF, F_OK) && errno == ENOENT);
    // A busy lock does not hide that refusal from the browser.
    for (size_t i = 0; i < sizeof(locks) / sizeof(*locks); ++i) {
        int busy = deneb_background_action_exclusive(locks[i]);
        assert(busy >= 0 && deneb_web_touch_sound_set(true) == 1);
        assert(deneb_web_set_reject_job_warnings(true) == 1 && !close(busy));
    }
    assert(access(PREF, F_OK) && errno == ENOENT);
    assert(!symlink("../usr/share/deneb/www", "www/deneb"));
    assert(deneb_web_touch_sound_set(true) == 0 && deneb_touch_sound_enabled() == 1);
    // A busy lock leaves the save unconfirmed, which is not a refusal.
    int held = deneb_background_action_exclusive(locks[0]);
    assert(held >= 0 && deneb_web_touch_sound_set(false) == -1 && !close(held));
    assert(deneb_touch_sound_enabled() == 1);

    // The Web save takes the lock first: it completes, and the panel cannot
    // hide the pages until it ends.
    hide_in_write = true;
    assert(deneb_web_touch_sound_set(false) == 0 && !hide_in_write && !hid_in_write);
    assert(deneb_touch_sound_enabled() == 0 && deneb_web_pages_enabled() == 1);

    // The panel hides the pages first: the Web save is refused unchanged.
    hide_at_lock = true;
    assert(deneb_web_touch_sound_set(true) == 1 && !hide_at_lock);
    assert(deneb_web_pages_enabled() == 0 && deneb_touch_sound_enabled() == 0);
    assert(deneb_web_set_reject_job_warnings(true) == 1 && deneb_reject_job_warnings() == 0);
    // Touchscreen saves never depend on the Web pages.
    assert(deneb_touch_sound_set(true) && deneb_touch_sound_enabled() == 1);
    assert(deneb_web_pages_set(true) && deneb_web_set_reject_job_warnings(true) == 0);
    assert(deneb_reject_job_warnings() == 1);
    assert(!unlink("etc/deneb/reject-job-warnings") && !unlink(PREF));
    assert(!unlink("www/deneb") && !rmdir("www"));

    assert(!unlink(locks[0]) && !unlink(locks[1]) && !rmdir("tmp"));
    assert(!rmdir("etc/deneb") && !rmdir("etc"));
    assert(!fchdir(cwd) && !close(cwd) && !rmdir(root));
    return 0;
}
