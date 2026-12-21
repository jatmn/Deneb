/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "usb_import.h"
#include "usb_media.h"
#include "sd_card.h"
#include "print_job_file.h"
#include "print_usb_stage.h"
#include "pending_job_file.h"
#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/msdos_fs.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>

/* Stand in for the detached mount and approved card. The child has no
 * published mount, display, backend, or command sender to fall back on. */
static int root = -1;
static unsigned long long disk = 123;
static bool busy, foreign, no_space, short_write, swap_drive, swap_card, cancel, killed;
int usb_media_import_root(void)
{
    if (busy)
        return USB_MEDIA_BUSY;
    return root = open("usb", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
}
void usb_media_import_done(int fd)
{
    assert(fd == root && !close(fd));
    root = -1;
}
bool usb_media_on_mount(int fd) { return fd >= 0 && root >= 0 && !foreign; }
unsigned long long usb_media_id(int fd) { return usb_media_on_mount(fd) ? disk : 0; }
bool usb_media_print_current(const usb_print_mount_t *receipt, int fd) { abort(); }
int deneb_sd_pin_approval(void) { return open("receipt", O_RDONLY | O_CLOEXEC); }
int deneb_sd_acquire_ready(deneb_sd_lease_t *lease)
{
    lease->volume = open("local", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    return lease->volume < 0 ? DENEB_SD_LEASE_ABSENT : 0;
}
bool deneb_sd_lease_current(const deneb_sd_lease_t *lease) { return lease->volume >= 0; }
void deneb_sd_release(deneb_sd_lease_t *lease)
{
    assert(!close(lease->volume));
    lease->volume = -1;
}

/* Change only the FAT flags between requests, leaving the selection's
 * timestamps and contents intact on the host filesystem. */
static ino_t hidden_file, hidden_folder, unreadable;
static ino_t inode(const char *path)
{
    struct stat st;
    assert(!stat(path, &st));
    return st.st_ino;
}

int __wrap_ioctl(int fd, unsigned long op, ...)
{
    struct stat st;
    assert(op == FAT_IOCTL_GET_ATTRIBUTES && !fstat(fd, &st));
    assert((fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDONLY);
    if (st.st_ino == unreadable) {
        errno = EIO;
        return -1;
    }
    va_list args;
    va_start(args, op);
    __u32 *attrs = va_arg(args, __u32 *);
    va_end(args);
    *attrs = S_ISDIR(st.st_mode) ? ATTR_DIR : ATTR_ARCH;
    if (st.st_ino == hidden_file || st.st_ino == hidden_folder)
        *attrs |= ATTR_HIDDEN;
    return 0;
}

int __wrap_fstatvfs(int fd, struct statvfs *fs)
{
    static int calls;
    /* A touchscreen saved print cannot start while the copy runs. */
    assert(deneb_pending_job_file_lock_empty_default() < 0);
    if (++calls == 2) {
        if (cancel)
            assert(!raise(SIGTERM));
        /* The Web worker's forced stop after the copy, before publication. */
        if (killed)
            raise(SIGKILL);
        if (swap_drive)
            ++disk;
        if (swap_card)
            assert(!rename("receipt", "old"));
    }
    *fs = (struct statvfs){.f_frsize = 4096, .f_bavail = no_space ? 256 : 4096};
    return 0;
}

/* One failed lookup of the USB staging file, as a card read error. */
static bool stage_lookup_fails;
int __real_fstatat(int fd, const char *name, struct stat *st, int flags);
int __wrap_fstatat(int fd, const char *name, struct stat *st, int flags)
{
    if (stage_lookup_fails && !strcmp(name, DENEB_PRINT_JOB_USB_STAGE_FILE)) {
        stage_lookup_fails = false;
        errno = EIO;
        return -1;
    }
    return __real_fstatat(fd, name, st, flags);
}
ssize_t __real_write(int fd, const void *buf, size_t n);
ssize_t __wrap_write(int fd, const void *buf, size_t n)
{
    if (fd == STDOUT_FILENO)
        assert(root < 0);
    else if (short_write)
        --n;
    return __real_write(fd, buf, n);
}

static void put(const char *name, const char *data)
{
    FILE *file = fopen(name, "w");
    assert(file && fputs(data, file) >= 0 && !fclose(file));
}

#define LIST "--web-usb-list"
#define SAVE "--web-usb-save"
static char reply[4096];
/* The Web API passes its queue reservation as descriptor 3. */
static enum { QUEUE_HELD, QUEUE_ABSENT, QUEUE_OTHER, QUEUE_TAKEN } queue = QUEUE_HELD;
static void pass_queue(void)
{
    int fd = -1;
    if (queue == QUEUE_HELD)
        fd = deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH);
    else if (queue == QUEUE_TAKEN)
        fd = open(DENEB_PENDING_JOB_PATH ".lock", O_RDWR);
    else if (queue == QUEUE_OTHER)
        fd = open("receipt", O_RDONLY);
    if (queue == QUEUE_ABSENT)
        close(3); /* ctest may leave its own descriptor here */
    else
        assert(fd >= 0 && dup2(fd, 3) == 3);
}

static void request(char *cmd, const char *arg, int code)
{
    int channel[2];
    assert(!pipe(channel));
    pid_t pid = fork();
    assert(pid >= 0);
    if (!pid) {
        close(channel[0]);
        assert(dup2(channel[1], STDOUT_FILENO) == STDOUT_FILENO);
        close(channel[1]);
        if (!strcmp(cmd, SAVE))
            pass_queue();
        char *args[] = {"deneb-ui", cmd, (char *)arg, NULL};
        _exit(usb_jobs_child(arg ? 3 : 2, args));
    }
    close(channel[1]);
    int status;
    assert(waitpid(pid, &status, 0) == pid);
    if (code < 0)
        assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
    else
        assert(WIFEXITED(status) && WEXITSTATUS(status) == code);
    ssize_t n = read(channel[0], reply, sizeof(reply));
    assert(n >= 0 && n < (ssize_t)sizeof(reply) && (n == 0) == (code != 0));
    reply[n] = 0;
    assert(!read(channel[0], reply, 1) && !close(channel[0]));
}

static void select_job(char arg[194], const char *name)
{
    request(LIST, "0\nParts/青", 0);
    const char *id = strstr(reply, "\"id\":\"");
    assert(id && strspn(id + 6, "0123456789abcdef") == 64);
    assert(snprintf(arg, 194, "%.64s\nParts/青/%s", id + 6, name) < 194);
}

static void check_list(void)
{
    request(LIST, NULL, 4);
    const char *bad[] = {"1\n", "100000\n", "0", "0\n/Parts", "0\nParts/", "0\n..",
        "0\nParts/../Parts", "0\nParts//青", "0\n.hidden", "0\nParts/.hidden",
        "0\nParts\\x", "0\nParts/\177", "0\nParts/\300\200", "0\nParts\nx", "0\nlink"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); ++i)
        request(LIST, bad[i], 4);
    request(SAVE, "no-id\ngear.gcode", 4);
    char too_long[132] = "0\n";
    memset(too_long + 2, 'a', 128);
    too_long[130] = 0;
    request(LIST, too_long, 4);
    put("usb/wifi.json", "secret");
    put("usb/notes.txt", "private");
    put("usb/.private.gcode", "private");
    put("usb/x\377.ufp", "?");
    put("usb/no.gcode.bak", "private");
    put("usb/home_and_center_head.gcode", "internal");
    put("usb/MOVE_BUILDPLATE_DOWN.ufp", "internal");
    put("usb/empty.gcode", "");
    assert(!symlink("Parts", "usb/link") && !symlink("wifi.json", "usb/link.gcode"));
    assert(!mkfifo("usb/pipe.gcode", 0600));
    request(LIST, "0\n", 0);
    assert(!strcmp(reply, "{\"files\":[{\"name\":\"Parts\",\"folder\":true}],\"more\":false}"));
    request(LIST, "0\nlink", 4);
    request(LIST, "0\nParts", 0);
    assert(!strcmp(reply, "{\"files\":[{\"name\":\"青\",\"folder\":true}],\"more\":false}"));
    const char *files[] = {"usb/wifi.json","usb/notes.txt","usb/.private.gcode","usb/x\377.ufp",
        "usb/home_and_center_head.gcode","usb/MOVE_BUILDPLATE_DOWN.ufp",
        "usb/no.gcode.bak","usb/empty.gcode","usb/link","usb/link.gcode","usb/pipe.gcode"};
    for (size_t i = 0; i < sizeof(files) / sizeof(*files); ++i)
        assert(!unlink(files[i]));

    /* The touchscreen list agrees: a .ufp counts by its saved .gcode
     * name. One folder and seven ordinary names fill exactly one page. */
    char path[160];
    const char *lens[] = {"usb/Macro Lens Cap.ufp", "usb/Macro Lens Cap.gcode",
        "usb/part0.gcode", "usb/part1.gcode", "usb/part2.gcode", "usb/part3.gcode",
        "usb/part4.gcode", "usb/MOVE_BUILDPLATE_DOWN.ufp", "usb/move_buildplate_up.UFP",
        "usb/home_and_center_head.ufp"};
    for (size_t i = 0; i < sizeof(lens) / sizeof(*lens); ++i)
        put(lens[i], "G1 X1\n");
    request(LIST, "0\n", 0);
    assert(strstr(reply, "\"name\":\"Macro Lens Cap.ufp\"") &&
           strstr(reply, "\"name\":\"Macro Lens Cap.gcode\"") &&
           !strstr(reply, "buildplate") && !strstr(reply, "BUILDPLATE") &&
           !strstr(reply, "home_and") && strstr(reply, "],\"more\":false}"));
    int names = 0;
    for (char *p = reply; (p = strstr(p, "\"name\":")); ++p)
        ++names;
    assert(names == 8);
    for (size_t i = 0; i < sizeof(lens) / sizeof(*lens); ++i)
        assert(!unlink(lens[i]));

    for (int i = 0; i < 9; ++i) {
        snprintf(path, sizeof(path), "usb/%d%0120d.gcode", i, 0);
        put(path, "G1 X1\n");
    }
    request(LIST, "0\n", 0);
    assert(strstr(reply, "],\"more\":true}"));
    int count = 0;
    for (char *p = reply; (p = strstr(p, "\"name\":")); ++p)
        ++count;
    assert(count == 8);
    request(LIST, "8\n", 0);
    assert(strstr(reply, "\"name\":") && strstr(reply, "],\"more\":false}"));
    request(LIST, "99992\n", 0);
    assert(!strcmp(reply, "{\"files\":[],\"more\":false}"));

    /* Ten eligible names, but exactly one page after filtering. */
    put("usb/Parts/visible.gcode", "G1 X2\n");
    hidden_folder = inode("usb/Parts");
    hidden_file = inode(path);
    request(LIST, "0\n", 0);
    assert(!strstr(reply, "Parts") && !strstr(reply, path + 4));
    count = 0;
    for (char *p = reply; (p = strstr(p, "\"id\":")); ++p)
        ++count;
    assert(count == 8 && strstr(reply, "],\"more\":false}"));
    request(LIST, "8\n", 0);
    assert(!strcmp(reply, "{\"files\":[],\"more\":false}"));
    request(LIST, "0\nParts", 4);
    hidden_folder = hidden_file = 0;
    assert(!unlink("usb/Parts/visible.gcode"));

    for (int i = 0; i < 9; ++i) {
        snprintf(path, sizeof(path), "usb/%d%0120d.gcode", i, 0);
        assert(!unlink(path));
    }
}

/* Count entries, and those in unknown folders, other than the planted
 * lookalikes, the saved job and one named job. Name the last file. */
#define STAGE_JOB DENEB_PRINT_JOB_USB_STAGE_NAME
#define SPOOL DENEB_PRINT_JOB_SPOOL_DIR
static int strays(const char *folder, char path[256], const char *job)
{
    static const char *const known[] = {".", "..", ".upload-web123", ".upload-abc123", ".usb-import",
        DENEB_PRINT_JOB_USB_STAGE_NAME ".gcode", "owner.gcode", "deneb-uploads",
        ".usb-import.gcode", "other.gcode", "gear.GCODE"};
    DIR *dir = opendir(folder);
    assert(dir);
    int count = 0;
    for (struct dirent *entry; (entry = readdir(dir));) {
        size_t i = 0;
        if (job && !strcmp(entry->d_name, job))
            continue;
        while (i < sizeof(known) / sizeof(*known) && strcmp(entry->d_name, known[i]))
            ++i;
        if (i < sizeof(known) / sizeof(*known))
            continue;
        ++count;
        char name[256];
        struct stat st;
        assert(snprintf(name, sizeof(name), "%s/%s", folder, entry->d_name) < 256);
        assert(!lstat(name, &st));
        if (S_ISDIR(st.st_mode))
            count += strays(name, path, NULL);
        else if (path)
            strcpy(path, name);
    }
    assert(!closedir(dir));
    return count;
}

static void check_save(void)
{
    const char *saved = DENEB_PRINT_JOB_SPOOL_DIR "/gear.GCODE";
    char arg[194];
    put("usb/Parts/青/gear.GCODE", "G1 X1\n");
    select_job(arg, "gear.GCODE");
    assert(strstr(reply, "\"name\":\"gear.GCODE\",\"bytes\":6,"));
    hidden_file = inode("usb/Parts/青/gear.GCODE");
    request(SAVE, arg, 4);
    hidden_file = 0;
    hidden_folder = inode("usb/Parts");
    request(LIST, "0\nParts/青", 4);
    request(SAVE, arg, 4);
    hidden_folder = inode("usb/Parts/青");
    request(LIST, "0\nParts/青", 4);
    request(SAVE, arg, 4);
    hidden_folder = 0;
    unreadable = inode("usb/Parts/青/gear.GCODE");
    request(LIST, "0\nParts/青", 4);
    request(SAVE, arg, 4);
    unreadable = 0;
    assert(access(saved, F_OK) && errno == ENOENT);
    char original = arg[0];
    arg[0] = 'A';
    request(SAVE, arg, 4);
    arg[0] = original;
    char other[194];
    snprintf(other, sizeof(other), "%.64s\ngear.GCODE", arg);
    put("usb/gear.GCODE", "G1 X1\n");
    request(SAVE, other, 4);
    assert(!unlink("usb/gear.GCODE"));
    ++disk;
    request(SAVE, arg, 4);
    --disk;
    foreign = true; request(SAVE, arg, 4); foreign = false;
    assert(!rename("receipt", "old"));
    put("receipt", "replacement");
    request(SAVE, arg, 4);
    assert(!unlink("old"));
    select_job(arg, "gear.GCODE");
    put("pending.json", "unreadable");
    request(SAVE, arg, 3);
    assert(!unlink("pending.json"));
    /* Only the Web API's reservation admits a copy. A saved print that
     * took the queue first, or a missing or foreign descriptor, is busy. */
    queue = QUEUE_ABSENT; request(SAVE, arg, 3);
    queue = QUEUE_OTHER; request(SAVE, arg, 3);
    int start = deneb_pending_job_file_lock_empty_default();
    assert(start >= 0);
    queue = QUEUE_TAKEN; request(SAVE, arg, 3);
    assert(!close(start));
    queue = QUEUE_HELD;
    DIR *spool = opendir(DENEB_PRINT_JOB_SPOOL_DIR);
    for (struct dirent *entry; spool && (entry = readdir(spool));)
        assert(!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, ".."));
    assert(!spool || !closedir(spool));
    no_space = true; request(SAVE, arg, 6); no_space = false;
    int lock = open(DENEB_PRINT_JOB_SPOOL_DIR, O_RDONLY | O_DIRECTORY);
    assert(lock >= 0 && !flock(lock, LOCK_EX | LOCK_NB));
    request(SAVE, arg, 3);
    assert(!close(lock));
    short_write = true; request(SAVE, arg, 1); short_write = false;
    cancel = true; request(SAVE, arg, 4); cancel = false;
    swap_drive = true; request(SAVE, arg, 4); swap_drive = false;
    swap_card = true; request(SAVE, arg, 4); swap_card = false;
    assert(!rename("old", "receipt") && !rmdir(DENEB_PRINT_JOB_SPOOL_DIR));
    put("usb/Parts/青/gear.GCODE", "G1 X2\n");
    request(SAVE, arg, 4);
    select_job(arg, "gear.GCODE");
    /* A forced stop before publication leaves the hidden staging copy.
     * Beside it sit entries that only look like one: a Web upload's
     * staging folder, an older staging name, jobs published under the old
     * and current staging names, other jobs and the owner's own files. */
    assert(!mkdir(SPOOL, 0755) && !mkdir(SPOOL "/.upload-web123", 0700));
    const char *kept[] = {SPOOL "/.upload-web123/job", SPOOL "/.upload-abc123",
        SPOOL "/.usb-import", SPOOL "/" DENEB_PRINT_JOB_USB_STAGE_NAME,
        SPOOL "/.usb-import.gcode", SPOOL "/other.gcode",
        "local/owner.gcode", "local/" DENEB_PRINT_JOB_USB_STAGE_NAME ".gcode"};
    for (size_t i = 0; i < sizeof(kept) / sizeof(*kept); ++i)
        put(kept[i], "G1 X9\n");
    killed = true; request(SAVE, arg, -1); killed = false;
    char abandoned[256] = "";
    assert(strays(SPOOL, abandoned, STAGE_JOB) + strays("local", abandoned, NULL) >= 1);
    int copy = open(abandoned, O_RDONLY | O_CLOEXEC);
    struct stat st;
    assert(copy >= 0 && !fstat(copy, &st) && S_ISREG(st.st_mode) && st.st_size == 6);
    /* A copy that still holds the spool lock keeps its staging file. */
    int held = open(SPOOL, O_RDONLY | O_DIRECTORY);
    assert(held >= 0 && !flock(held, LOCK_EX | LOCK_NB));
    request(SAVE, arg, 3);
    assert(!close(held) && !fstat(copy, &st) && st.st_nlink == 1);
    /* The next copy reclaims the abandoned one, and only that one. */
    request(SAVE, arg, 0);
    assert(!strcmp(reply, "{\"saved\":true,\"name\":\"gear.GCODE\"}"));
    assert(!fstat(copy, &st) && st.st_nlink == 0 && !close(copy));
    assert(strays(SPOOL, NULL, STAGE_JOB) + strays("local", NULL, NULL) == 0);
    /* A failed staging lookup is never taken for a missing file. The copy
     * refuses before it stages or publishes anything. */
    stage_lookup_fails = true; request(SAVE, arg, 1); stage_lookup_fails = false;
    assert(strays(SPOOL, NULL, STAGE_JOB) + strays("local", NULL, NULL) == 0);
    for (size_t i = 0; i < sizeof(kept) / sizeof(*kept); ++i) {
        FILE *file = fopen(kept[i], "r");
        assert(file && fgets(reply, sizeof(reply), file) && !strcmp(reply, "G1 X9\n") && !fclose(file));
        assert(!unlink(kept[i]));
    }
    assert(!rmdir(SPOOL "/.upload-web123"));
    request(SAVE, arg, 5);
    assert(!unlink("usb/Parts/青/gear.GCODE"));
    FILE *file = fopen(saved, "r");
    assert(file && fgets(reply, sizeof(reply), file) && !strcmp(reply, "G1 X2\n") && !fclose(file));
    assert(!unlink(saved));
    assert(!mkdir("3D", 0700));
    put("3D/model.gcode", "G1 X3\n");
    assert(!system("\"" DENEB_TEST_CMAKE "\" -E tar cf usb/Parts/青/Macro-Lens.ufp --format=zip 3D/model.gcode"));
    select_job(arg, "Macro-Lens.ufp");
    request(SAVE, arg, 0);
    assert(!strcmp(reply, "{\"saved\":true,\"name\":\"Macro-Lens.gcode\"}"));
    assert(!unlink("3D/model.gcode") && !rmdir("3D") && !unlink("usb/Parts/青/Macro-Lens.ufp"));
    assert(!unlink(DENEB_PRINT_JOB_SPOOL_DIR "/Macro-Lens.gcode") && !rmdir(DENEB_PRINT_JOB_SPOOL_DIR));
}

static void check_root(void)
{
    assert(!rmdir("usb/Parts/青") && !rmdir("usb/Parts"));
    put("usb/a\"b.gcode", "G1 X7\n");
    request(LIST, "0\n", 0);
    assert(strstr(reply, "\"name\":\"a\\\"b.gcode\""));
    const char *id = strstr(reply, "\"id\":\"");
    char arg[194];
    assert(id && snprintf(arg, sizeof(arg), "%.64s\na\"b.gcode", id + 6) < sizeof(arg));
    request(SAVE, arg, 0);
    assert(!strcmp(reply, "{\"saved\":true,\"name\":\"a\\\"b.gcode\"}"));
    assert(!unlink("usb/a\"b.gcode") && !unlink(DENEB_PRINT_JOB_SPOOL_DIR "/a\"b.gcode"));
    assert(!rmdir(DENEB_PRINT_JOB_SPOOL_DIR));
}

int main(void)
{
    char dir[] = "web-usb-XXXXXX";
    assert(mkdtemp(dir) && !chdir(dir));
    request(LIST, "0\n", 2);
    assert(!mkdir("usb", 0700));
    request(LIST, "0\n", 3);
    put("receipt", "approved");
    request(LIST, "0\n", 3);
    assert(!mkdir("local", 0700) && !mkdir("usb/Parts", 0700) && !mkdir("usb/Parts/青", 0700));
    busy = true; request(LIST, "0\n", 3); busy = false;
    check_list();
    check_save();
    check_root();
    assert(!unlink("receipt") && !unlink("pending.json.lock") && !rmdir("local"));
    assert(!rmdir("usb"));
    assert(!chdir("..") && !rmdir(dir));
    return 0;
}
