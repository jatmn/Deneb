/* SPDX-License-Identifier: MPL-2.0 */
#include "admin_settings.h"
#include "background_action.h"

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

#define PREF "etc/deneb/touch-sound"

static int fail_sync;
int __real_fsync(int fd);
int __wrap_fsync(int fd)
{
    if (fail_sync && !--fail_sync) {
        errno = EIO;
        return -1;
    }
    return __real_fsync(fd);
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

    assert(!unlink(locks[0]) && !unlink(locks[1]) && !rmdir("tmp"));
    assert(!rmdir("etc/deneb") && !rmdir("etc"));
    assert(!fchdir(cwd) && !close(cwd) && !rmdir(root));
    return 0;
}
