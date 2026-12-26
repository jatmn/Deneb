/* SPDX-License-Identifier: MPL-2.0 */
/* USB print preparation: the G-code preview reader, its fallback and the
 * mismatch page. Every fixture is generated here; none is a slicer file. */
#undef NDEBUG
#include "../src/screens/screen_print.c"
#include "command_format.h"
#include "pending_job_file.h"
#include "print_usb_stage.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <unistd.h>

static lv_obj_t *covering_page(void) { return lv_obj_create(lv_screen_active()); }
const screen_ops_t screen_material = { .name = "menu.material", .create = covering_page, .show_back = true };
const screen_ops_t screen_status = { .name = "menu.status", .create = covering_page, .show_back = true };
const screen_ops_t screen_material_confirm = { .name = "material.change" };

/* The review pages may only send the reviewed job. Any other command
 * would mean they heat, move or otherwise act on the printer. */
static printer_state_t observed = { .connected = true };
static unsigned sent_jobs, forbidden;
static char sent_token[65];
static char sent_path[ENTRY_PATH];

static atomic_bool removed;
static atomic_uint detached;
void usb_media_unpublish(void) { atomic_fetch_add(&detached, 1); }
/* Like the real one, it detaches the mount before it attaches another. */
bool usb_media_publish(const atomic_bool *cancel, usb_print_mount_t *receipt)
{
    usb_media_unpublish();
    *receipt = (usb_print_mount_t){123, 456};
    return !atomic_load(cancel);
}
bool usb_media_print_current(const usb_print_mount_t *receipt, int fd)
{
    return !atomic_load(&removed) && receipt->disk == 123 && receipt->mount == 456 && fd >= 0;
}
unsigned long long usb_media_id(int fd) { (void)fd; abort(); } /* Never use a private mount here. */

/* The FAT attributes of the simulated stick, by inode. */
static ino_t hidden_folder, hidden_file, unreadable;
static ino_t inode(const char *path)
{
    struct stat st;
    assert(!stat(path, &st));
    return st.st_ino;
}

int usb_media_hidden(int fd)
{
    /* Only the stick is FAT. The local and saved lists must never ask. */
    char link[32], path[PATH_MAX], usb[PATH_MAX];
    snprintf(link, sizeof(link), "/proc/self/fd/%d", fd);
    ssize_t length = readlink(link, path, sizeof(path) - 1);
    assert(length > 0 && getcwd(usb, sizeof(usb) - 5) && strcat(usb, "/usb/"));
    path[length] = '\0';
    assert(!strncmp(path, usb, strlen(usb)));
    struct stat st;
    assert(!fstat(fd, &st) && (fcntl(fd, F_GETFL) & O_ACCMODE) == O_RDONLY);
    if (st.st_ino == unreadable) {
        errno = EIO;
        return -1;
    }
    return st.st_ino == hidden_folder || st.st_ino == hidden_file;
}

/* Substitute only the approved card and its receipt. Listing and review
 * use real descriptors, including when a receipt or file is replaced. */
static bool ready = true;
deneb_sd_state_t deneb_sd_prepare(void) { return DENEB_SD_READY; }
deneb_sd_state_t deneb_sd_inspect(deneb_sd_info_t *info, bool empty)
{
    return ready ? DENEB_SD_READY : DENEB_SD_CHANGED;
}
uint64_t deneb_sd_offer_replacement(void) { return 0; }
deneb_sd_state_t deneb_sd_accept_replacement(uint64_t token) { abort(); }
static int card_lock(int mode)
{
    int fd = open("maintenance.lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    assert(fd >= 0);
    if (flock(fd, mode | LOCK_NB)) {
        close(fd);
        return -1;
    }
    return fd;
}
int deneb_sd_acquire_ready(deneb_sd_lease_t *lease)
{
    lease->lock = ready ? card_lock(LOCK_SH) : -1;
    lease->volume = lease->lock >= 0 ? open("local", O_RDONLY | O_DIRECTORY) : -1;
    if (lease->volume >= 0)
        return 0;
    deneb_sd_release(lease);
    return DENEB_SD_LEASE_UNAVAILABLE;
}
/* It can wait for a second, so never on the panel. */
int deneb_sd_acquire_action(deneb_sd_lease_t *lease, bool enroll)
{
    assert(!enroll && syscall(SYS_gettid) != getpid());
    return deneb_sd_acquire_ready(lease);
}
int deneb_sd_pin_approval(void) { return open("receipt", O_RDONLY); }
bool deneb_sd_approval_current(int pin)
{
    struct stat pinned, named;
    return !fstat(pin, &pinned) && !stat("receipt", &named) && pinned.st_ino == named.st_ino;
}
bool deneb_sd_lease_current(const deneb_sd_lease_t *lease)
{
    return ready && lease->volume >= 0;
}
void deneb_sd_release(deneb_sd_lease_t *lease)
{
    if (lease->volume >= 0)
        assert(!close(lease->volume));
    if (lease->lock >= 0)
        assert(!close(lease->lock));
    *lease = (deneb_sd_lease_t)DENEB_SD_LEASE_INIT;
}

const printer_state_t *backend_get_state(void) { return &observed; }
int backend_has_abort_print_context(void) { return 0; }
int backend_has_active_print_context(void) { return 0; }
int backend_print_start_allowed(void) { return observed.connected && !observed.plate_id; }
int backend_is_stop_print_inflight(void) { return 0; }
void backend_poll(void) { forbidden++; }
int backend_has_stoppable_print_context(void) { return 0; }
int backend_pause_print(void) { forbidden++; return -1; }
int backend_resume_print(void) { forbidden++; return -1; }
int backend_stop_print(void) { forbidden++; return -1; }
int backend_send_gcode(const char *gcode) { (void)gcode; forbidden++; return -1; }
int backend_send_gcodes(const char *const *gcodes, size_t count)
{
    (void)gcodes;
    (void)count;
    forbidden++;
    return -1;
}
/* Deleting asks only whether the print service is idle. The queue must be
 * reserved by then, or a job could be queued after the answer. */
static unsigned idle_checks;
static bool service_busy;
int backend_send_command(const char *cmd, const char *args)
{
    if (strcmp(cmd, DENEB_COMMAND_VERB_CHECK_IDLE) || strcmp(args, "{}")) {
        forbidden++;
        return -1;
    }
    assert(deneb_pending_job_file_lock_empty_default() < 0);
    idle_checks++;
    return service_busy ? -1 : 0;
}
int backend_send_pending_instruction(const deneb_pending_job_file_t *shown, const char *instruction)
{
    (void)shown;
    (void)instruction;
    forbidden++;
    return -1;
}
static int send_result;
int backend_send_reviewed_job(const char *path, const char *token)
{
    assert(!strcmp(path, review_path()));
    /* The print service takes the queue lock when it admits a saved start. */
    int queue = deneb_pending_job_file_lock(DENEB_PENDING_JOB_PATH);
    assert(queue >= 0 && !close(queue));
    snprintf(sent_path, sizeof(sent_path), "%s", path);
    snprintf(sent_token, sizeof(sent_token), "%s", token);
    sent_jobs++;
    return send_result;
}

/* ---- Fixture builders ------------------------------------------------ */

static uint32_t crc32_bytes(const unsigned char *p, size_t n)
{
    uint32_t crc = 0xffffffffU;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        for (int k = 0; k < 8; k++)
            crc = crc >> 1 ^ (0xedb88320U & (0U - (crc & 1U)));
    }
    return ~crc;
}

typedef struct {
    unsigned char *data;
    size_t size, cap;
} buf_t;

static void put(buf_t *b, const void *p, size_t n)
{
    if (!n)
        return;
    if (b->size + n > b->cap) {
        b->cap = (b->size + n) * 2;
        b->data = realloc(b->data, b->cap);
        assert(b->data);
    }
    memcpy(b->data + b->size, p, n);
    b->size += n;
}

static void put_be32(buf_t *b, uint32_t v)
{
    unsigned char p[4] = { v >> 24, v >> 16, v >> 8, v };
    put(b, p, 4);
}

static void put_chunk(buf_t *b, const char *type, const unsigned char *p, size_t n)
{
    put_be32(b, (uint32_t)n);
    size_t start = b->size;
    put(b, type, 4);
    put(b, p, n);
    put_be32(b, crc32_bytes(b->data + start, n + 4));
}

/* An 8-bit RGB PNG of one color, stored without compression. */
static buf_t make_png(uint32_t w, uint32_t h, unsigned char r, unsigned char g, unsigned char bl)
{
    buf_t raw = {0}, z = {0}, png = {0};
    for (uint32_t y = 0; y < h; y++) {
        unsigned char filter = 0, px[3] = { r, g, bl };
        put(&raw, &filter, 1);
        for (uint32_t x = 0; x < w; x++)
            put(&raw, px, 3);
    }
    unsigned char head[2] = { 0x78, 0x01 };
    put(&z, head, 2);
    uint32_t a = 1, s = 0;
    for (size_t i = 0; i < raw.size; i++) {
        a = (a + raw.data[i]) % 65521U;
        s = (s + a) % 65521U;
    }
    for (size_t pos = 0; pos < raw.size;) {
        size_t n = raw.size - pos > 65535 ? 65535 : raw.size - pos;
        unsigned char block[5] = { pos + n == raw.size, n & 0xff, n >> 8,
                                   ~n & 0xff, (~n >> 8) & 0xff };
        put(&z, block, 5);
        put(&z, raw.data + pos, n);
        pos += n;
    }
    put_be32(&z, s << 16 | a);
    static const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
    unsigned char ihdr[13] = { w >> 24, w >> 16, w >> 8, w, h >> 24, h >> 16, h >> 8, h, 8, 2, 0, 0, 0 };
    put(&png, sig, 8);
    put_chunk(&png, "IHDR", ihdr, 13);
    put_chunk(&png, "IDAT", z.data, z.size);
    put_chunk(&png, "IEND", NULL, 0);
    free(raw.data);
    free(z.data);
    return png;
}

static char *base64(const unsigned char *p, size_t n)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char *out = malloc((n + 2) / 3 * 4 + 1), *o = out;
    assert(out);
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16 | (i + 1 < n ? (uint32_t)p[i + 1] << 8 : 0) |
                     (i + 2 < n ? p[i + 2] : 0);
        *o++ = alphabet[v >> 18 & 63];
        *o++ = alphabet[v >> 12 & 63];
        *o++ = i + 1 < n ? alphabet[v >> 6 & 63] : '=';
        *o++ = i + 2 < n ? alphabet[v & 63] : '=';
    }
    *o = '\0';
    return out;
}

static void put_text(buf_t *b, const char *text)
{
    put(b, text, strlen(text));
}

/* One "; thumbnail begin" block. A nonzero skew misstates the length. */
static void put_block(buf_t *b, const buf_t *png, unsigned w, unsigned h,
                      long skew, size_t width, const char *eol)
{
    char *encoded = base64(png->data, png->size);
    size_t length = strlen(encoded);
    char line[96];
    snprintf(line, sizeof(line), "; thumbnail begin %ux%u %ld%s", w, h, (long)length + skew, eol);
    put_text(b, line);
    for (size_t i = 0; i < length; i += width) {
        put_text(b, "; ");
        put(b, encoded + i, length - i < width ? length - i : width);
        put_text(b, eol);
    }
    put_text(b, "; thumbnail end");
    put_text(b, eol);
    free(encoded);
}

static int file_fd(const buf_t *b)
{
    FILE *f = tmpfile();
    assert(f);
    int fd = dup(fileno(f));
    assert(fd >= 0 && (b->size == 0 || write(fd, b->data, b->size) == (ssize_t)b->size));
    fclose(f);
    return fd;
}

static unsigned char *read_preview(const buf_t *b)
{
    int fd = file_fd(b);
    assert(lseek(fd, 3, SEEK_SET) == 3);
    unsigned char *pixels = deneb_print_job_file_read_gcode_thumbnail_fd(fd);
    /* The reader borrows the descriptor and leaves its offset alone. */
    assert(lseek(fd, 0, SEEK_CUR) == 3);
    close(fd);
    return pixels;
}

static uint16_t pixel(const unsigned char *pixels, unsigned x, unsigned y)
{
    size_t i = ((size_t)y * 116 + x) * 2;
    return (uint16_t)(pixels[i] | pixels[i + 1] << 8);
}

static void expect_none(const buf_t *b)
{
    unsigned char *pixels = read_preview(b);
    assert(!pixels);
}

static void expect_color(const buf_t *b, unsigned x, unsigned y, uint16_t color)
{
    unsigned char *pixels = read_preview(b);
    assert(pixels && pixel(pixels, x, y) == color);
    free(pixels);
}

#define RED565 0xf800
#define BLUE565 0x001f
/* The decoder's letterbox color, (10, 10, 26) in RGB565. */
#define BACKDROP565 0x0843

static buf_t header(void)
{
    buf_t b = {0};
    put_text(&b, ";FLAVOR:Griffin\n;Generated by a test\n");
    return b;
}

/* ---- Reader cases ------------------------------------------------------ */

static void check_reader(void)
{
    buf_t red = make_png(116, 116, 255, 0, 0);
    buf_t blue = make_png(16, 16, 0, 0, 255);
    buf_t wide = make_png(200, 100, 255, 0, 0);

    buf_t b = header();
    put_block(&b, &red, 116, 116, 0, 76, "\n");
    put_text(&b, "G28\n");
    expect_color(&b, 58, 58, RED565);
    free(b.data);

    /* Windows line ends and leading spaces are still a comment header. */
    b = header();
    put_text(&b, "  \r\n");
    put_block(&b, &red, 116, 116, 0, 78, "\r\n");
    expect_color(&b, 0, 0, RED565);
    free(b.data);

    /* The candidate closest to 116 x 116 wins, whatever the order. */
    b = header();
    put_block(&b, &blue, 16, 16, 0, 78, "\n");
    put_block(&b, &red, 116, 116, 0, 78, "\n");
    put_block(&b, &blue, 16, 16, 0, 78, "\n");
    expect_color(&b, 58, 58, RED565);
    free(b.data);

    /* A wide preview is letterboxed on the decoder's backdrop. */
    b = header();
    put_block(&b, &wide, 200, 100, 0, 78, "\n");
    expect_color(&b, 58, 0, BACKDROP565);
    expect_color(&b, 58, 58, RED565);
    free(b.data);

    /* Other formats are skipped, and a later PNG still counts. */
    b = header();
    put_text(&b, "; thumbnail_JPG begin 16x16 8\n; /9j/4AAQ\n; thumbnail_JPG end\n");
    put_block(&b, &blue, 16, 16, 0, 78, "\n");
    expect_color(&b, 58, 58, BLUE565);
    free(b.data);

    /* Files with no preview, or a preview after the first command. */
    b = header();
    put_text(&b, "G28\n");
    expect_none(&b);
    put_block(&b, &red, 116, 116, 0, 78, "\n");
    expect_none(&b);
    free(b.data);
    b = (buf_t){0};
    expect_none(&b);

    /* Declared length: too long, too short, not whole base64, too large. */
    long skews[] = { 4, -4, 1, 2 };
    for (size_t i = 0; i < sizeof(skews) / sizeof(skews[0]); i++) {
        b = header();
        put_block(&b, &red, 116, 116, skews[i], 78, "\n");
        expect_none(&b);
        free(b.data);
    }
    buf_t big = make_png(300, 300, 255, 0, 0);
    assert(big.size > 256 * 1024);
    b = header();
    put_block(&b, &big, 300, 300, 0, 78, "\n");
    expect_none(&b);
    free(b.data);
    free(big.data);

    static const char *const bad_lines[] = {
        "; thumbnail begin 116x116 8\n; AAA*AAAA\n; thumbnail end\n",     /* bad character */
        "; thumbnail begin 116x116 8\n; AA==AAAA\n; thumbnail end\n",     /* data after padding */
        "; thumbnail begin 116x116 8\n; A===AAAA\n; thumbnail end\n",     /* early padding */
        "; thumbnail begin 116x116 8\n; AAAA AAAA\n; thumbnail end\n",    /* split by a space */
        "; thumbnail begin 116x116 8\n; AAAAAAAA\n",                      /* no end */
        "; thumbnail begin 116x116 8\nG1 X1\n; AAAAAAAA\n; thumbnail end\n", /* command inside */
        "; thumbnail begin 0x116 8\n; AAAAAAAA\n; thumbnail end\n",      /* zero width */
        "; thumbnail begin 116x116\n; AAAAAAAA\n; thumbnail end\n",      /* no length */
        "; thumbnail begin 116x116 -8\n; AAAAAAAA\n; thumbnail end\n",   /* negative */
        "; thumbnail begin 116x116 99999999999\n; AAAA\n; thumbnail end\n", /* overflow */
        "; thumbnail begin 116x116 8\n; AAAAAAAA\n; thumbnail end\n",    /* not a PNG */
    };
    for (size_t i = 0; i < sizeof(bad_lines) / sizeof(bad_lines[0]); i++) {
        b = header();
        put_text(&b, bad_lines[i]);
        expect_none(&b);
        free(b.data);
    }

    /* A line longer than the reader keeps drops the block around it. */
    b = header();
    put_block(&b, &red, 116, 116, 0, 600, "\n");
    expect_none(&b);
    free(b.data);

    /* Nested begin: only the second, complete block can count. */
    b = header();
    put_text(&b, "; thumbnail begin 16x16 8\n; AAAA\n");
    put_block(&b, &red, 116, 116, 0, 78, "\n");
    expect_color(&b, 58, 58, RED565);
    free(b.data);

    /* A NUL byte ends the header. */
    b = header();
    put(&b, "\0", 1);
    put_block(&b, &red, 116, 116, 0, 78, "\n");
    expect_none(&b);
    free(b.data);

    /* Only the first megabyte is read, even if it is all comments. */
    b = header();
    while (b.size < 1024 * 1024)
        put_text(&b, "; padding padding padding padding padding padding padding\n");
    put_block(&b, &red, 116, 116, 0, 78, "\n");
    expect_none(&b);
    free(b.data);

    /* At most eight blocks are considered. */
    b = header();
    for (int i = 0; i < 8; i++)
        put_text(&b, "; thumbnail begin 116x116 8\n; AAAAAAAA\n; thumbnail end\n");
    put_block(&b, &red, 116, 116, 0, 78, "\n");
    expect_none(&b);
    free(b.data);

    /* PNG layouts the decoder refuses: palette, 16-bit, interlaced,
     * oversized, and a PNG whose image data stops early. */
    static const unsigned char refused[][3] = { {8, 3, 0}, {16, 2, 0}, {8, 2, 1} };
    for (size_t i = 0; i < 4; i++) {
        buf_t png = make_png(116, 116, 255, 0, 0);
        if (i < 3) {
            png.data[24] = refused[i][0];
            png.data[25] = refused[i][1];
            png.data[28] = refused[i][2];
        } else {
            /* 4096 x 4096 RGB exceeds the scanline budget. */
            png.data[18] = png.data[22] = 0x10;
            png.data[19] = png.data[23] = 0x00;
            png.data[16] = png.data[17] = png.data[20] = png.data[21] = 0;
        }
        b = header();
        put_block(&b, &png, 116, 116, 0, 78, "\n");
        expect_none(&b);
        free(b.data);
        free(png.data);
    }
    buf_t cut = make_png(116, 116, 255, 0, 0);
    memmove(cut.data + cut.size - 1024, cut.data + cut.size - 12, 12);
    cut.size -= 1012;
    b = header();
    put_block(&b, &cut, 116, 116, 0, 78, "\n");
    expect_none(&b);
    free(b.data);
    free(cut.data);

    /* Seeded random damage to a valid header. The reader must return
     * either nothing or a whole preview, and never read out of bounds. */
    buf_t valid = header();
    put_block(&valid, &blue, 16, 16, 0, 78, "\n");
    put_block(&valid, &red, 116, 116, 0, 78, "\n");
    put_text(&valid, "G28\n");
    uint32_t state = 0x2545f491U;
    unsigned decoded = 0;
    for (int round = 0; round < 1500; round++) {
        buf_t m = {0};
        put(&m, valid.data, valid.size);
        state ^= state << 13;
        state ^= state >> 17;
        state ^= state << 5;
        unsigned edits = 1 + state % 6;
        for (unsigned e = 0; e < edits; e++) {
            state ^= state << 13;
            state ^= state >> 17;
            state ^= state << 5;
            size_t at = state % m.size;
            switch (state >> 29) {
            case 0: m.size = at; break;
            case 1: m.data[at] = '\n'; break;
            case 2: m.data[at] = '='; break;
            case 3: m.data[at] = ' '; break;
            default: m.data[at] ^= (unsigned char)(1U << (state >> 8 & 7)); break;
            }
            if (!m.size)
                break;
        }
        unsigned char *pixels = read_preview(&m);
        if (pixels) {
            decoded++;
            free(pixels);
        }
        free(m.data);
    }
    /* Some damage misses the blocks, and the small preview is a fallback. */
    assert(decoded > 0 && decoded < 1500);
    printf("Damaged headers: %u of 1500 still gave a preview\n", decoded);
    free(valid.data);
    free(red.data);
    free(blue.data);
    free(wide.data);
}

/* ---- Page cases -------------------------------------------------------- */

static void flush_frame(lv_display_t *display, const lv_area_t *area, uint8_t *pixels)
{
    (void)area;
    (void)pixels;
    lv_display_flush_ready(display);
}

static lv_obj_t *find_label(lv_obj_t *object, const char *text)
{
    if (lv_obj_is_hidden(object))
        return NULL;
    if (lv_obj_check_type(object, &lv_label_class) && !strcmp(lv_label_get_text(object), text))
        return object;
    for (uint32_t i = 0; i < lv_obj_get_child_count(object); i++) {
        lv_obj_t *label = find_label(lv_obj_get_child(object, i), text);
        if (label)
            return label;
    }
    return NULL;
}

static unsigned count_images(lv_obj_t *object)
{
    unsigned n = !lv_obj_is_hidden(object) && lv_obj_check_type(object, &lv_image_class);
    for (uint32_t i = 0; i < lv_obj_get_child_count(object); i++)
        n += count_images(lv_obj_get_child(object, i));
    return n;
}

static bool shown(const char *text)
{
    return find_label(lv_screen_active(), text) != NULL;
}

static void pass(uint32_t ms)
{
    lv_tick_inc(ms);
    lv_anim_refr_now();
}

/* Buttons that lead to a print are grey for the first second of their page. */
static void wait_for_page(const char *text)
{
    if (!strcmp(text, locale_get("print.start")) || !strcmp(text, locale_get("print.import")) ||
        !strcmp(text, locale_get("print_conflict.continue")))
        pass(1000);
}

static void click(const char *text)
{
    wait_for_page(text);
    lv_obj_t *label = find_label(lv_screen_active(), text);
    assert(label);
    lv_obj_t *button = lv_obj_get_parent(label);
    assert(lv_obj_check_type(button, &lv_button_class));
    lv_obj_send_event(button, LV_EVENT_CLICKED, NULL);
}

/* The page title may equal a button's text, so look only at buttons. */
static lv_obj_t *find_button(lv_obj_t *object, const char *text)
{
    if (lv_obj_is_hidden(object))
        return NULL;
    if (lv_obj_check_type(object, &lv_button_class) && find_label(object, text))
        return object;
    for (uint32_t i = 0; i < lv_obj_get_child_count(object); i++) {
        lv_obj_t *button = find_button(lv_obj_get_child(object, i), text);
        if (button)
            return button;
    }
    return NULL;
}

static lv_obj_t *button(const char *key)
{
    return find_button(lv_screen_active(), locale_get(key));
}

static void press(const char *key)
{
    wait_for_page(locale_get(key));
    lv_obj_t *target = button(key);
    assert(target && !lv_obj_has_state(target, LV_STATE_DISABLED));
    lv_obj_send_event(target, LV_EVENT_CLICKED, NULL);
}

/* The button is grey for the rest of a double tap that opened its page. */
static void second_tap(const char *key)
{
    lv_obj_t *target = button(key);
    pass(900);
    assert(target && lv_obj_has_state(target, LV_STATE_DISABLED));
    pass(100);
    assert(!lv_obj_has_state(target, LV_STATE_DISABLED));
}

static void run_timers(void)
{
    lv_tick_inc(100);
    lv_timer_handler();
    usleep(1000);
}

static void write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "w");
    assert(f && fputs(text, f) >= 0 && !fclose(f));
}

static void write_job(const char *name, const char *guid, const char *nozzle, const buf_t *png)
{
    char path[64], line[160];
    snprintf(path, sizeof(path), "usb/%s", name);
    buf_t b = {0};
    snprintf(line, sizeof(line), ";FLAVOR:Griffin\n; material_guid: %s\n; nozzle_size: %s\n",
             guid, nozzle);
    put_text(&b, line);
    if (png)
        put_block(&b, png, 116, 116, 0, 78, "\n");
    if (!strcmp(name, "match.gcode"))
        put_text(&b, ";PRINT.TIME:3905\n");
    put_text(&b, "G28\n");
    FILE *f = fopen(path, "w");
    assert(f && fwrite(b.data, 1, b.size, f) == b.size && !fclose(f));
    free(b.data);
}

static void select_during_pause(void)
{
    for (int i = 0; i < 5000 && (device_running || device_queued); ++i) {
        usleep(1000);
        screen_print.refresh();
    }
    /* The page only picks a file. Status has the controls of the print. */
    observed.is_paused = true;
    click("match.gcode");
    screen_print.refresh();
    assert(!strcmp(lv_label_get_text(preview_label), "match.gcode"));
    const char *const others[] = {"print.pause", "print.resume", "print.stop", "menu.material"};
    for (size_t i = 0; i < sizeof(others) / sizeof(*others); ++i)
        assert(!shown(locale_get(others[i])));
    observed.is_paused = false;
    screen_print.refresh();
    assert(!strcmp(selected_path, "usb/match.gcode"));
}

static void open_file(const char *name)
{
    snprintf(selected_name, sizeof(selected_name), "%s", name);
    snprintf(selected_path, sizeof(selected_path), "usb/%s", name);
    click(locale_get("print.review"));
    assert(!strcmp(screen_mgr_current_name(), "print.review"));
}

static void refresh_page(void)
{
    lv_tick_inc(500);
    lv_timer_handler();
}

static char starting[64];

/* Send the job, then cover the Print page before its next refresh. */
static void start_covered(void)
{
    static const screen_ops_t covering = {.name = "covering", .create = covering_page};
    open_file("match.gcode");
    click(locale_get("print.start"));
    assert(shown(starting));
    screen_mgr_push(&covering);
}

static bool names_start(void) { return !strcmp(lv_label_get_text(status_msg), starting); }

static void return_to_print(bool named)
{
    screen_mgr_pop();
    assert(!strcmp(screen_mgr_current_name(), "menu.print") && shown(starting) == named);
}

/* "Starting" ends with the first report of a job or of a new error, also while
 * another page covers it. It never describes a running or a later job. */
static void check_ended_start(void)
{
    printer_state_t idle = observed;
    int sent = sent_jobs;
    assert(!locale_format_s(starting, sizeof(starting), "print.starting_fmt", "match.gcode"));

    /* Nothing covers it: old state behind a lost link does not count. */
    refresh_page();
    assert(shown(starting));
    observed.has_error = true;
    observed.connected = false;
    refresh_page();
    assert(shown(starting));
    observed.connected = true;
    refresh_page();
    assert(!shown(starting));
    observed = idle;

    /* A fault that clears before the operator returns. */
    start_covered();
    observed.has_error = true;
    refresh_page();
    observed.has_error = false;
    return_to_print(false);

    /* A refusal that the operator acknowledges before returning. */
    start_covered();
    observed.has_error = true;
    observed.file_refusal_id = 7;
    refresh_page();
    observed = idle;
    return_to_print(false);

    /* An older refusal stays on record until the service takes the job. */
    observed.has_error = true;
    observed.file_refusal_id = 7;
    start_covered();
    refresh_page();
    assert(names_start());
    observed.file_refusal_id = 8;
    refresh_page();
    observed = idle;
    return_to_print(false);

    /* The link drops before any report of the job. The first report after
     * that is of another client's job, which keeps running. */
    start_covered();
    observed.connected = false;
    refresh_page();
    assert(names_start());
    observed.connected = observed.is_printing = true;
    observed.job_run = 5;
    refresh_page();
    return_to_print(false);
    observed = idle;

    /* That job can also be paused. */
    start_covered();
    observed.is_paused = true;
    refresh_page();
    return_to_print(false);
    observed = idle;

    /* The job ends before any report of it arrives, or the link stays lost. */
    for (int lost = 0; lost < 2; ++lost) {
        start_covered();
        observed.connected = !lost;
        for (int ms = 500; ms < DENEB_STATUS_STALE_MS; ms += 500)
            refresh_page();
        assert(names_start());
        refresh_page();
        return_to_print(false);
        observed = idle;
    }

    /* A later message is about something else, so it stays. */
    start_covered();
    lv_label_set_text(status_msg, locale_get("print.ready"));
    observed.has_error = true;
    refresh_page();
    observed = idle;
    return_to_print(false);
    assert(shown(locale_get("print.ready")));

    /* The service refuses the file at once. Its own page says why, so nothing
     * about sending stays here. Without a new refusal the message stays. The
     * error on record can be an older refusal, or a fault without one. */
    send_result = -1;
    const char *failed = locale_get("print.send_failed");
    for (int i = 0; i < 4; ++i) {
        int refused = i & 1;
        observed.has_error = true;
        observed.file_refusal_id = i & 2 ? 8 : 0;
        open_file("match.gcode");
        click(locale_get("print.start"));
        assert(shown(failed));
        refresh_page();
        assert(shown(failed));
        observed.file_refusal_id += refused;
        for (int ms = 0; ms < DENEB_STATUS_STALE_MS; ms += 500)
            refresh_page();
        assert(shown(failed) == !refused && !started.timer);
        observed = idle;
    }
    send_result = 0;

    /* The page closes before the job ends. */
    start_covered();
    return_to_print(true);
    screen_mgr_replace(&screen_print);
    assert(!started.timer);

    /* Nothing covers the page, so the controls of the job take its place. A
     * running job behind a lost link is an old report. */
    int depth = screen_mgr_depth();
    for (int paused = 0; paused < 2; ++paused) {
        open_file("match.gcode");
        click(locale_get("print.start"));
        observed.is_printing = !paused;
        observed.is_paused = paused;
        observed.connected = false;
        refresh_page();
        assert(names_start());
        observed.connected = true;
        refresh_page();
        assert(!strcmp(screen_mgr_current_name(), "menu.status") && screen_mgr_depth() == depth);
        assert(!started.timer);
        observed = idle;
        screen_mgr_replace(&screen_print);
    }

    /* The error of an earlier print is not an answer to this start. */
    observed.has_error = true;
    open_file("match.gcode");
    click(locale_get("print.start"));
    refresh_page();
    assert(names_start());
    observed.has_error = false;
    observed.is_printing = true;
    refresh_page();
    assert(!strcmp(screen_mgr_current_name(), "menu.status"));
    observed = idle;
    screen_mgr_replace(&screen_print);

    /* It counts again once a report came without it. */
    observed.has_error = true;
    open_file("match.gcode");
    click(locale_get("print.start"));
    observed.has_error = false;
    refresh_page();
    assert(names_start());
    observed.has_error = true;
    refresh_page();
    assert(!shown(starting) && !strcmp(screen_mgr_current_name(), "menu.print"));
    observed = idle;
    sent_jobs = sent;
}

static void wait_for_estimate(void)
{
    for (int i = 0; i < 5000 && estimate_timer; ++i) {
        lv_tick_inc(100);
        lv_timer_handler();
        usleep(1000);
    }
    assert(!estimate_timer);
    lv_obj_update_layout(lv_screen_active());
}

/* Check one comparison row: its title, the installed and the file value. */
static void check_row(const char *type, const char *loaded, const char *target)
{
    lv_obj_t *label = find_label(lv_screen_active(), type);
    assert(label);
    lv_obj_t *line = lv_obj_get_parent(label);
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(line, 1)), loaded));
    assert(!strcmp(lv_label_get_text(lv_obj_get_child(line, 2)), target));
}

/* The mismatch page leads to Material. The file stays selected, and its next
 * review reads the material that was set there. */
static void change_material_first(const char *file, const char *before, const char *after)
{
    int depth = screen_mgr_depth();
    unsigned sent = sent_jobs;
    click(locale_get("print.start"));
    click(locale_get("material.change"));
    assert(!strcmp(screen_mgr_current_name(), "menu.material"));
    assert(screen_mgr_depth() == depth + 1 && preview_fd < 0);
    write_text("material", after);
    click(LV_SYMBOL_LEFT);
    assert(!strcmp(screen_mgr_current_name(), "print.review") && !strcmp(selected_path, file));
    click(locale_get("print.start"));
    assert(!shown(locale_get("menu.material")) && !shown(locale_get("material.change")));
    assert(shown(locale_get("status.nozzle")));
    click(locale_get("print_conflict.cancel"));
    assert(!lv_obj_has_state(button("print.start"), LV_STATE_DISABLED));
    click(LV_SYMBOL_LEFT);
    write_text("material", before);
    click(locale_get("print.review"));
    assert(sent_jobs == sent);
}

static const char *older_material(void)
{
    static deneb_print_profile_materials_t materials;
    assert(!deneb_print_profile_read_materials(&materials));
    return materials.older;
}

static void wait_for_files(void)
{
    for (int i = 0; i < 5000 && (device_running || device_queued); ++i) {
        usleep(1000);
        screen_print.refresh();
    }
    assert(!device_running && !device_queued);
}

static void start_from_usb(void)
{
    screen_mgr_replace(&screen_print);
    wait_for_files();
    open_file("match.gcode");
    click(locale_get("print.start"));
    assert(names_start());
}

/* Leaving the page or a new listing detaches the drive, but not before the
 * service has opened the file of a direct start. */
static void check_drive_of_start(void)
{
    printer_state_t idle = observed;
    int sent = sent_jobs;

    start_from_usb();
    unsigned before = detached;
    observed.is_printing = true;
    strcpy(observed.current_req, DENEB_PRINT_REQ_PREPARE);
    refresh_page();
    assert(!strcmp(screen_mgr_current_name(), "menu.status"));
    for (int i = 0; i < 40; ++i)
        refresh_page();
    assert(detached == before);
    strcpy(observed.current_req, DENEB_PRINT_REQ_PRINTING);
    refresh_page();
    assert(detached == before + 1 && !hold_timer);
    observed = idle;

    /* The user leaves first, and no report of the job arrives. */
    start_from_usb();
    before = detached;
    screen_mgr_replace(&screen_status);
    for (int ms = 500; ms < DENEB_STATUS_STALE_MS; ms += 500)
        refresh_page();
    assert(detached == before);
    refresh_page();
    assert(detached == before + 1 && !hold_timer);

    /* The page opens again, and Refresh reads the same drive again. */
    start_from_usb();
    before = detached;
    screen_mgr_replace(&screen_status);
    screen_mgr_replace(&screen_print);
    wait_for_files();
    assert(!local_files && file_count && !shown(locale_get("update.incomplete")));
    atomic_store(&removed, true);
    click(LV_SYMBOL_REFRESH);
    wait_for_files();
    assert(!file_count && shown(locale_get("update.incomplete")));
    atomic_store(&removed, false);
    assert(detached == before && hold_timer);
    /* The hold ends while the page is open: the page keeps its drive. */
    for (int ms = 0; ms < DENEB_STATUS_STALE_MS; ms += 500)
        refresh_page();
    assert(detached == before && !hold_timer);
    click(LV_SYMBOL_REFRESH);
    wait_for_files();
    assert(detached == before + 1 && file_count);

    /* Without a start, the drive goes when the page closes. */
    screen_mgr_replace(&screen_status);
    assert(detached == before + 2);
    screen_mgr_replace(&screen_print);
    wait_for_files();
    sent_jobs = sent;
}

/* PLA is selected for the next load, but nothing was loaded since the ABS.
 * The review of a PLA job is open. One answer settles it, for later jobs too. */
static void check_unconfirmed_material(void)
{
    const char *label = deneb_print_profile_material_choice(0)->label;
    unsigned before = sent_jobs;
    assert(shown(locale_get("print_conflict.title")) && shown("Unknown   /   0.4"));
    click(locale_get("print.start"));
    assert(sent_jobs == before && !strcmp(screen_mgr_current_name(), "print_conflict.title"));
    check_row(locale_get("menu.material"), "Unknown", label);
    assert(shown(locale_get("print_conflict.check_loaded")) && !shown(locale_get("status.nozzle")));
    click(locale_get("print_conflict.cancel"));
    assert(sent_jobs == before && !strcmp(older_material(), deneb_print_profile_material_choice(3)->guid));
    click(locale_get("print.start"));
    click(locale_get("print_conflict.continue"));
    assert(sent_jobs == before + 1 && !*older_material());
    click(locale_get("print.review"));
    assert(!shown(locale_get("print_conflict.title")) && !shown("Unknown   /   0.4"));
    click(locale_get("print.start"));
    assert(sent_jobs == before + 2 && !strcmp(screen_mgr_current_name(), "menu.print"));
}

static lv_obj_t *root_create(void) { return lv_obj_create(lv_screen_active()); }
static const screen_ops_t root = { .name = "root", .create = root_create };

static void check_folders(const char *pla)
{
    unsigned before = sent_jobs;
    assert(!mkdir("usb/Parts", 0700) && !mkdir("usb/Parts/Blue", 0700));
    write_job("Parts/Blue/match.gcode", pla, "0.4", NULL);
    write_text("usb/Parts/Blue/model.ufp", "archive");
    assert(!symlink("Parts", "usb/link"));
    screen_mgr_push(&screen_print);
    wait_for_files();
    assert(shown("Parts") && !shown("link"));
    click("match.gcode");
    click("Parts");
    wait_for_files();
    assert(!selected_path[0] && !shown("match.gcode"));
    click("Blue");
    wait_for_files();
    click("model.ufp");
    click(locale_get("print.review"));
    assert(shown(locale_get("print.import")) && !shown(locale_get("print.start")) &&
           !shown(locale_get("print.keep_usb")));
    click(LV_SYMBOL_LEFT);
    click("match.gcode");
    click(locale_get("print.review"));
    assert(shown("Parts/Blue/match.gcode") && shown(locale_get("print.start")));
    assert(!rename("usb/Parts", "usb/moved") && !symlink("moved", "usb/Parts"));
    click(locale_get("print.start"));
    assert(shown(locale_get("print.changed")) && sent_jobs == before);
    assert(!unlink("usb/Parts") && !rename("usb/moved", "usb/Parts"));
    click(locale_get("print.review"));
    click(locale_get("print.start"));
    assert(sent_jobs == before + 1 && !strcmp(selected_path, "usb/Parts/Blue/match.gcode"));
    click(LV_SYMBOL_UP);
    wait_for_files();
    assert(!selected_path[0] && shown("Blue"));
    click(LV_SYMBOL_UP);
    wait_for_files();
    assert(shown("Parts") && !shown(LV_SYMBOL_UP));
    screen_mgr_pop();
    assert(!unlink("usb/link") && !unlink("usb/Parts/Blue/match.gcode"));
    assert(!unlink("usb/Parts/Blue/model.ufp") && !rmdir("usb/Parts/Blue") && !rmdir("usb/Parts"));
}

/* The drive marks a folder and a job hidden, as Windows marks System
 * Volume Information. The list shows neither. The attribute decides, not
 * the name. An entry whose attributes cannot be read is left out, and the
 * list says that it is incomplete. */
static void check_hidden(void)
{
    assert(!mkdir("usb/System Volume Information", 0700) && !mkdir("usb/Visible", 0700));
    write_text("usb/hidden.gcode", "G1 X1\n");
    hidden_folder = inode("usb/System Volume Information");
    hidden_file = inode("usb/hidden.gcode");
    screen_mgr_push(&screen_print);
    wait_for_files();
    int visible = file_count;
    assert(shown("Visible") && shown("match.gcode") && !shown(locale_get("update.incomplete")));
    assert(!shown("System Volume Information") && !shown("hidden.gcode"));
    screen_mgr_pop();

    hidden_folder = hidden_file = 0;
    screen_mgr_push(&screen_print);
    wait_for_files();
    assert(file_count == visible + 2 && shown("System Volume Information") && shown("hidden.gcode"));
    screen_mgr_pop();

    for (int i = 0; i < 2; ++i) {
        unreadable = inode(i ? "usb/System Volume Information" : "usb/hidden.gcode");
        screen_mgr_push(&screen_print);
        wait_for_files();
        assert(file_count == visible + 1 && shown(locale_get("update.incomplete")));
        assert(shown("Visible") && shown("match.gcode"));
        assert(shown("System Volume Information") == !i && shown("hidden.gcode") == i);
        screen_mgr_pop();
    }
    unreadable = 0;
    assert(!rmdir("usb/System Volume Information") && !rmdir("usb/Visible") && !unlink("usb/hidden.gcode"));
}

/* The USB list skips what Save to Card refuses as a motion macro: a
 * .ufp is judged by the .gcode name it is saved under. Folders and
 * ordinary names with "Macro" stay; skipped names fill no page slot.
 * Neither do the folder and the job that the drive marks hidden. */
static void check_usb_names(void)
{
    static const char *const macros[] = {
        "MOVE_BUILDPLATE_DOWN.ufp", "move_buildplate_up.UFP", "home_and_center_head.ufp",
        "move_buildplate_down.gcode"
    };
    deneb_print_job_upload_storage_plan_t plan;
    assert(!print_import_plan("MOVE_BUILDPLATE_DOWN.ufp", &plan));
    assert(print_import_plan("Macro Lens Cap.ufp", &plan) &&
           !strcmp(plan.filename, "Macro Lens Cap.gcode"));

    char path[64];
    assert(!mkdir("usb/Lenses", 0700) && !mkdir("usb/Lenses/move_buildplate_up.ufp", 0700));
    write_text("usb/Lenses/Macro Lens Cap.ufp", "archive");
    write_text("usb/Lenses/Macro Lens Cap.gcode", "G1 X1\n");
    assert(!mkdir("usb/Lenses/Hidden folder", 0700));
    write_text("usb/Lenses/hidden.gcode", "G1 X1\n");
    hidden_folder = inode("usb/Lenses/Hidden folder");
    hidden_file = inode("usb/Lenses/hidden.gcode");
    for (size_t i = 0; i < sizeof(macros) / sizeof(*macros); ++i) {
        snprintf(path, sizeof(path), "usb/Lenses/%s", macros[i]);
        write_text(path, "G1 X1\n");
    }
    /* One folder, two ordinary names and 30 parts: one more than a page. */
    for (int i = 0; i < 30; ++i) {
        snprintf(path, sizeof(path), "usb/Lenses/part%02d.gcode", i);
        write_text(path, "G1 X1\n");
    }
    screen_mgr_push(&screen_print);
    wait_for_files();
    click("Lenses");
    wait_for_files();
    unsigned listed = 0, parts = 0;
    bool lens_ufp = false, lens_gcode = false, folder_shown = false;
    for (int page = 0; page < 2; ++page) {
        assert(file_offset == (unsigned)page * MAX_FILES && more_files == !page);
        assert(file_count == (page ? 1 : MAX_FILES));
        for (int i = 0; i < file_count; ++i) {
            const char *shown_name = file_entries[i].name;
            for (size_t m = 0; m < sizeof(macros) / sizeof(*macros); ++m)
                assert(file_entries[i].directory || strcmp(shown_name, macros[m]));
            assert(strcmp(shown_name, "Hidden folder") && strcmp(shown_name, "hidden.gcode"));
            lens_ufp |= !strcmp(shown_name, "Macro Lens Cap.ufp");
            lens_gcode |= !strcmp(shown_name, "Macro Lens Cap.gcode");
            folder_shown |= file_entries[i].directory &&
                            !strcmp(shown_name, "move_buildplate_up.ufp");
            parts += !strncmp(shown_name, "part", 4);
            ++listed;
        }
        if (!page) {
            click(LV_SYMBOL_RIGHT);
            wait_for_files();
        }
    }
    assert(listed == 33 && parts == 30 && lens_ufp && lens_gcode && folder_shown);
    screen_mgr_pop();

    for (int i = 0; i < 30; ++i) {
        snprintf(path, sizeof(path), "usb/Lenses/part%02d.gcode", i);
        assert(!unlink(path));
    }
    for (size_t i = 0; i < sizeof(macros) / sizeof(*macros); ++i) {
        snprintf(path, sizeof(path), "usb/Lenses/%s", macros[i]);
        assert(!unlink(path));
    }
    assert(!unlink("usb/Lenses/Macro Lens Cap.ufp") && !unlink("usb/Lenses/Macro Lens Cap.gcode"));
    hidden_folder = hidden_file = 0;
    assert(!rmdir("usb/Lenses/Hidden folder") && !unlink("usb/Lenses/hidden.gcode"));
    assert(!rmdir("usb/Lenses/move_buildplate_up.ufp") && !rmdir("usb/Lenses"));
}

/* Stop the worker at the second space check, after the real copy
 * and metadata validation but before the file can become visible. */
static atomic_bool hold_copy, copy_waiting;
static int space_checks;
static unsigned free_blocks = 257;
int __wrap_fstatvfs(int fd, struct statvfs *fs)
{
    assert(fd >= 0);
    if (++space_checks == 2 && atomic_load(&hold_copy)) {
        atomic_store(&copy_waiting, true);
        while (atomic_load(&hold_copy))
            usleep(1000);
    }
    *fs = (struct statvfs){ .f_frsize = 4096, .f_bavail = free_blocks };
    return 0;
}

static void write_archive(const char *model)
{
    write_text("3D/model.gcode", model);
    assert(!system("\"" DENEB_TEST_CMAKE "\" -E tar cf usb/Parts/gear.ufp --format=zip 3D/model.gcode"));
}

static void begin_copy(bool pause)
{
    space_checks = 0;
    atomic_store(&hold_copy, pause);
    atomic_store(&copy_waiting, false);
    if (!*selected_path)
        click("gear.ufp");
    click(locale_get("print.review"));
    bool archive = shown("Parts/gear.ufp");
    assert(archive != shown(locale_get("print.start")));
    second_tap("print.import");
    click(locale_get("print.import"));
    assert(copying && shown(locale_get("print.importing")));
    if (!archive)
        assert(lv_obj_has_state(lv_obj_get_parent(find_label(lv_screen_active(),
                                locale_get("print.start"))), LV_STATE_DISABLED));
    if (pause) {
        for (int i = 0; i < 5000 && !atomic_load(&copy_waiting) && !atomic_load(&copy.done); ++i)
            usleep(1000);
        assert(atomic_load(&copy_waiting));
    }
}

static void finish_copy(const char *message)
{
    atomic_store(&hold_copy, false);
    for (int i = 0; i < 5000 && copying; ++i) {
        usleep(1000);
        refresh_copy();
    }
    assert(!copying && (!message || shown(locale_get(message))));
    if (message && !imported) {
        assert(shown(locale_get("print.start")) == shown("Parts/Macro Lens Cap.gcode"));
        /* A failed save leaves printing from the drive possible. */
        assert(shown(locale_get("print.keep_usb")) == shown(locale_get("print.start")));
        click(LV_SYMBOL_LEFT);
    }
}

static void check_import(void)
{
    unsigned before = sent_jobs;
    const char *path = DENEB_PRINT_JOB_SPOOL_DIR "/gear.gcode";
    const char *model = ";FLAVOR:Griffin\n; material_guid: 60636bb4-518f-42e7-8237-fe77b194ebe0\n"
                        "; nozzle_size: 0.6\nG1 X1\n";
    assert(!mkdir("3D", 0700) && !mkdir("usb/Parts", 0700) && !mkdir("local", 0700));
    write_text("receipt", "approved");
    /* A Cura print for a larger printer. */
    write_archive(";PRINT.SIZE.MIN.X:9\n;PRINT.SIZE.MIN.Y:9\n;PRINT.SIZE.MIN.Z:0.2\n"
                  ";PRINT.SIZE.MAX.X:310\n;PRINT.SIZE.MAX.Y:200\n;PRINT.SIZE.MAX.Z:50\nG1 X1\n");
    screen_mgr_push(&screen_print);
    wait_for_files();
    click("Parts");
    wait_for_files();
    begin_copy(false);
    finish_copy("print.bad_size");
    assert(access(path, F_OK));

    /* Replacing even a valid archive requires a fresh listing. */
    assert(!rename("usb/Parts/gear.ufp", "outside"));
    write_archive(model);
    begin_copy(false);
    finish_copy("print.changed");
    click(LV_SYMBOL_REFRESH);
    wait_for_files();
    click("Parts");
    wait_for_files();

    free_blocks = 256;
    begin_copy(false);
    finish_copy("print.space");
    free_blocks = 257;
    write_text(DENEB_PENDING_JOB_PATH, "pending");
    begin_copy(false);
    finish_copy("material.busy");
    assert(!unlink(DENEB_PENDING_JOB_PATH));
    int lock = open(DENEB_PRINT_JOB_SPOOL_DIR, O_RDONLY | O_DIRECTORY);
    assert(lock >= 0 && !flock(lock, LOCK_SH));
    begin_copy(false);
    finish_copy("material.busy");
    close(lock);

    begin_copy(true);
    assert(deneb_pending_job_file_lock_empty_default() < 0);
    click(LV_SYMBOL_LEFT);
    assert(atomic_load(&copy.cancel) && shown("gear.ufp"));
    finish_copy(NULL);
    assert(!strcmp(screen_mgr_current_name(), "menu.print") && access(path, F_OK));
    /* A same-length change after validation must not reach Saved jobs. */
    begin_copy(true);
    int stage = open(DENEB_PRINT_JOB_LOCAL_SCAN_DIR "/" DENEB_PRINT_JOB_USB_STAGE_NAME "/" DENEB_PRINT_JOB_USB_STAGE_FILE, O_WRONLY | O_NOFOLLOW);
    assert(stage >= 0 && pwrite(stage, "9", 1, strlen(model) - 2) == 1);
    assert(!futimens(stage, (struct timespec[2]){{1, 0}, {1, 0}}));
    assert(!close(stage));
    finish_copy("print.changed");
    assert(access(path, F_OK) && access(DENEB_PRINT_JOB_LOCAL_SCAN_DIR "/" DENEB_PRINT_JOB_USB_STAGE_NAME, F_OK));
    begin_copy(true);
    atomic_store(&removed, true);
    finish_copy("print.changed");
    atomic_store(&removed, false);
    begin_copy(true);
    assert(!rename("receipt", "original"));
    write_text("receipt", "approved");
    finish_copy("print.changed");
    assert(access(path, F_OK) && !unlink("receipt") && !rename("original", "receipt"));
    click(LV_SYMBOL_REFRESH);
    wait_for_files();
    click("Parts");
    wait_for_files();

    begin_copy(true);
    write_text(path, "earlier job");
    finish_copy("print.exists");
    char data[128] = {0};
    FILE *saved = fopen(path, "r");
    assert(saved && fgets(data, sizeof(data), saved) && !strcmp(data, "earlier job"));
    assert(!fclose(saved) && !unlink(path));

    /* Back after commit but before LVGL polls keeps the copy and drops
     * both the unpublished review and its volume lease. */
    begin_copy(false);
    for (int i = 0; i < 5000 && !atomic_load(&copy.done); ++i)
        usleep(1000);
    assert(atomic_load(&copy.done) && !copy.error);
    int reader = copy.reader, volume = copy.card.volume;
    assert(reader >= 0 && volume >= 0);
    click(LV_SYMBOL_LEFT);
    finish_copy(NULL);
    assert(!strcmp(screen_mgr_current_name(), "menu.print") && sent_jobs == before);
    assert(fcntl(reader, F_GETFD) < 0 && errno == EBADF);
    assert(fcntl(volume, F_GETFD) < 0 && errno == EBADF);
    assert(!unlink(path));

    /* The new copy is a saved job, so it can go. The drive keeps its file. */
    begin_copy(false);
    finish_copy("print.start");
    press("print.delete");
    assert(shown("gear.gcode") && shown(locale_get("print.delete_confirm")));
    press("print.delete");
    for (int i = 0; i < 5000 && strcmp(screen_mgr_current_name(), "menu.print"); ++i)
        run_timers();
    assert(shown("Deleted: gear.gcode") && shown("gear.ufp") && access(path, F_OK));
    assert(!access("usb/Parts/gear.ufp", F_OK) && sent_jobs == before);

    begin_copy(false);
    finish_copy("print.start");
    assert(imported && shown("deneb-uploads/gear.gcode") && sent_jobs == before);
    /* The review of the copy takes the place of Save G-code. */
    second_tap("print.start");
    /* Material leads back to the copy, not to the archive on the drive. */
    int kept = preview_fd;
    click(locale_get("print.start"));
    second_tap("print_conflict.continue");
    click(locale_get("material.change"));
    assert(!strcmp(screen_mgr_current_name(), "menu.material") && preview_fd < 0);
    assert(fcntl(kept, F_GETFD) < 0 && errno == EBADF && review_card.lock < 0);
    click(LV_SYMBOL_LEFT);
    assert(imported && shown("deneb-uploads/gear.gcode") && button("print.delete"));
    assert(!shown(locale_get("print.import")) && review_card.lock >= 0);
    second_tap("print.start");
    saved = fopen(path, "r");
    assert(saved && fread(data, 1, sizeof(data), saved) == strlen(model) &&
           !memcmp(data, model, strlen(model)) && !fclose(saved));
    click(locale_get("print.start"));
    assert(sent_jobs == before && shown(locale_get("print_conflict.continue")));
    click(locale_get("print_conflict.continue"));
    assert(sent_jobs == before + 1 && !strcmp(sent_path, path) && strlen(sent_token) == 64);
    assert(shown("gear.ufp") && !strcmp(selected_path, "usb/Parts/gear.ufp"));
    screen_mgr_pop();
    assert(!unlink("usb/Parts/gear.ufp") && !rmdir("usb/Parts") && !unlink("outside"));
    assert(!unlink("3D/model.gcode") && !rmdir("3D") && !unlink("receipt"));
    assert(!unlink(path) && !rmdir(DENEB_PRINT_JOB_SPOOL_DIR) && !rmdir("local"));
}

static void check_plain_copy(void)
{
    unsigned before = sent_jobs;
    const char *path = DENEB_PRINT_JOB_SPOOL_DIR "/Macro Lens Cap.gcode";
    assert(!mkdir("local", 0700) && !mkdir("usb/Parts", 0700));
    write_text("receipt", "approved");
    FILE *file = fopen("usb/Parts/Macro Lens Cap.gcode", "w");
    assert(file && fputs("G1 X1\n", file) >= 0);
    for (int i = 0; i < 24000; ++i)
        assert(fputs("G1 X2\n", file) >= 0);
    assert(!fclose(file));
    screen_mgr_push(&screen_print);
    wait_for_files();
    click("Parts");
    wait_for_files();
    click("Macro Lens Cap.gcode");
    begin_copy(false);
    finish_copy("print.space");
    free_blocks = 320;
    /* A stale review token must fail even if the FAT timestamps match. */
    click(locale_get("print.review"));
    assert(shown(locale_get("print.keep_usb")));
    second_tap("print.start");
    click(LV_SYMBOL_LEFT);
    click(locale_get("print.review"));
    second_tap("print.import");
    assert(!copying);
    review.token[0] ^= 1;
    click(locale_get("print.import"));
    finish_copy("print.changed");
    assert(access(path, F_OK));
    begin_copy(true);
    click(locale_get("print.start"));
    assert(sent_jobs == before && copying);
    click(LV_SYMBOL_LEFT);
    finish_copy(NULL);
    assert(access(path, F_OK));
    begin_copy(true);
    atomic_store(&removed, true);
    finish_copy("print.changed");
    assert(access(path, F_OK));
    atomic_store(&removed, false);
    write_text(path, "existing");
    begin_copy(false);
    finish_copy("print.exists");
    assert(!unlink(path));
    begin_copy(false);
    finish_copy("print.start");
    assert(sent_jobs == before && shown("deneb-uploads/Macro Lens Cap.gcode"));
    assert(!shown(locale_get("print.import")) && !shown(locale_get("print.keep_usb")));
    assert(!unlink("usb/Parts/Macro Lens Cap.gcode") && !rmdir("usb/Parts"));
    atomic_store(&removed, true);
    file = fopen(path, "r");
    char line[16];
    assert(file && fgets(line, sizeof(line), file) && !strcmp(line, "G1 X1\n"));
    for (int i = 0; i < 24000; ++i)
        assert(fgets(line, sizeof(line), file) && !strcmp(line, "G1 X2\n"));
    assert(fgetc(file) == EOF && !ferror(file) && !fclose(file));
    click(locale_get("print.start"));
    assert(sent_jobs == before + 1 && !strcmp(sent_path, path) && strlen(sent_token) == 64);
    screen_mgr_pop();
    atomic_store(&removed, false);
    assert(!unlink(path) && !rmdir(DENEB_PRINT_JOB_SPOOL_DIR) && !rmdir("local") && !unlink("receipt"));
}

#define LEGACY DENEB_PRINT_JOB_SPOOL_DIR "/caf\xe9.gcode"

static void check_saved_jobs(void)
{
    unsigned before = sent_jobs;
    const char *path = DENEB_PRINT_JOB_SPOOL_DIR "/Macro Lens Cap.gcode";
    assert(!mkdir("local", 0700) && !mkdir(DENEB_PRINT_JOB_SPOOL_DIR, 0700));
    write_text("receipt", "accepted");
    write_text(path, "G1 X1\n");
    write_text(DENEB_PRINT_JOB_SPOOL_DIR "/.temp.gcode", "G1 X1\n");
    write_text(DENEB_PRINT_JOB_SPOOL_DIR "/file.ufp", "archive");
    assert(!symlink("Macro Lens Cap.gcode", DENEB_PRINT_JOB_SPOOL_DIR "/link.gcode"));
    /* An older build could save a name that no list shows. Say so. */
    assert(!rename(path, "held"));
    write_text(LEGACY, "G1 X1\n");

    screen_mgr_push(&screen_print);
    wait_for_files();
    click("match.gcode");
    click(locale_get("print.saved"));
    wait_for_files();
    assert(!*selected_path && !file_count && shown(locale_get("print.local_incomplete")));
    assert(!unlink(LEGACY) && !rename("held", path));
    click(LV_SYMBOL_REFRESH);
    wait_for_files();
    assert(!shown(locale_get("print.local_incomplete")));
    assert(!*selected_path && file_count == 1 && shown("Macro Lens Cap.gcode"));
    click("Macro Lens Cap.gcode");
    assert(!strcmp(selected_path, path));
    assert(!rename(path, "previous"));
    write_text(path, "G1 X1\n");
    click(locale_get("print.review"));
    assert(shown(locale_get("print.changed")) && !shown(locale_get("print.start")));
    click(LV_SYMBOL_LEFT);

    for (int step = 0; step < 5; ++step) {
        click(LV_SYMBOL_REFRESH);
        wait_for_files();
        click("Macro Lens Cap.gcode");
        click(locale_get("print.review"));
        assert(shown(locale_get("print.start")) && !shown(locale_get("print.import")));
        if (!step) {
            assert(!rename("receipt", "old-receipt"));
            write_text("receipt", "accepted");
        } else if (step == 1)
            write_text(path, "G1 X2\n");
        else if (step == 2)
            ready = false;
        else if (step == 3) {
            write_text(DENEB_PENDING_JOB_PATH, "incomplete");
            observed.connected = false;
            refresh_files();
            assert(!strcmp(lv_label_get_text(status_msg), locale_get("material.busy")));
            observed.connected = true;
        }
        click(locale_get("print.start"));
        assert(sent_jobs == before + (step == 4));
        if (step == 3) {
            /* The queue is busy, not the printer. The warning stays. */
            refresh_files();
            assert(shown(locale_get("material.busy")) && !shown(locale_get("print.ready")));
            assert(!unlink(DENEB_PENDING_JOB_PATH));
        }
        ready = true;
    }
    assert(!strcmp(selected_path, path));

    /* A saved job asks about the same selection as one on a USB drive. */
    char job[96];
    snprintf(job, sizeof(job), "; material_guid: %s\n; nozzle_size: 0.4\nG1 X1\n",
             deneb_print_profile_material_choice(0)->guid);
    write_text(path, job);
    write_text("older", deneb_print_profile_material_choice(3)->guid);
    click(LV_SYMBOL_REFRESH);
    wait_for_files();
    click("Macro Lens Cap.gcode");
    click(locale_get("print.review"));
    check_unconfirmed_material();
    before += 2;
    click(LV_SYMBOL_USB);
    wait_for_files();
    assert(!*selected_path && shown("nozzle.gcode"));
    screen_mgr_pop();
    assert(!unlink("receipt") && !unlink("old-receipt") && !unlink("previous"));
    assert(!unlink(DENEB_PRINT_JOB_SPOOL_DIR "/link.gcode"));
    assert(!unlink(DENEB_PRINT_JOB_SPOOL_DIR "/.temp.gcode"));
    assert(!unlink(DENEB_PRINT_JOB_SPOOL_DIR "/file.ufp") && !unlink(path));
    assert(!rmdir(DENEB_PRINT_JOB_SPOOL_DIR) && !rmdir("local"));
}

/* Fail or hold the write that makes a deletion last. */
static atomic_bool fail_sync, hold_sync, sync_waiting;
int __real_fsync(int fd);
int __wrap_fsync(int fd)
{
    if (atomic_load(&hold_sync)) {
        atomic_store(&sync_waiting, true);
        while (atomic_load(&hold_sync))
            usleep(1000);
    }
    if (atomic_load(&fail_sync)) {
        errno = EIO;
        return -1;
    }
    return __real_fsync(fd);
}

/* Another service's card lease that ends once it has refused an exclusive
 * lock on the card. */
static atomic_int short_lease = -1;
int __real_flock(int fd, int operation);
int __wrap_flock(int fd, int operation)
{
    int result = __real_flock(fd, operation), error = errno;
    int lease = atomic_load(&short_lease);
    struct stat wanted, held;
    if (result && error == EWOULDBLOCK && (operation & LOCK_EX) && lease >= 0) {
        assert(!fstat(fd, &wanted) && !fstat(lease, &held));
        if (wanted.st_ino == held.st_ino) {
            atomic_store(&short_lease, -1);
            assert(!close(lease));
        }
    }
    errno = error;
    return result;
}

#define KEEP DENEB_PRINT_JOB_SPOOL_DIR "/Keep.gcode"
#define BRACKET DENEB_PRINT_JOB_SPOOL_DIR "/Bracket.gcode"
#define BROKEN DENEB_PRINT_JOB_SPOOL_DIR "/Broken.gcode"

static unsigned open_files(void)
{
    unsigned count = 0;
    DIR *dir = opendir("/proc/self/fd");
    assert(dir);
    while (readdir(dir))
        count++;
    assert(!closedir(dir));
    return count;
}

/* Open the confirmation for a listed job. It must name that job. Only a
 * job whose preview was read can start. */
static void ask_to_delete(const char *name)
{
    bool readable = strcmp(name, "Broken.gcode");
    lv_obj_t *row = find_button(lv_screen_active(), name);
    assert(row);
    lv_obj_send_event(row, LV_EVENT_CLICKED, NULL);
    click(locale_get("print.review"));
    assert(!button("print.start") == !readable && button("print.delete"));
    assert(shown(locale_get("print.unreadable")) == !readable);
    press("print.delete");
    assert(!strcmp(screen_mgr_current_name(), "print.delete") && shown(name));
    assert(shown(locale_get("print.delete_confirm")) && !button("print.start"));
}

/* Confirm, and expect the reason on the page. Close returns to a list
 * that was read again. */
static void expect_refusal(const char *reason)
{
    press("print.delete");
    for (int i = 0; i < 5000 && !button("print_conflict.close"); ++i)
        run_timers();
    assert(shown(locale_get(reason)) && !button("print.delete") && !button("print.cancel"));
    press("print_conflict.close");
    assert(!strcmp(screen_mgr_current_name(), "menu.print"));
    wait_for_files();
}

static void expect_deleted(const char *name)
{
    char message[128];
    for (int i = 0; i < 5000 && strcmp(screen_mgr_current_name(), "menu.print"); ++i)
        run_timers();
    wait_for_files();
    snprintf(message, sizeof(message), locale_get("print.deleted_fmt"), name);
    assert(shown(message) && !shown(name) && !*selected_path);
}

static void open_second_page(void)
{
    click(LV_SYMBOL_REFRESH);
    wait_for_files();
    lv_obj_t *number = find_label(lv_screen_active(), "Page 1");
    assert(number && more_files);
    lv_obj_send_event(lv_obj_get_child(lv_obj_get_parent(number), 2), LV_EVENT_CLICKED, NULL);
    wait_for_files();
    assert(file_offset == MAX_FILES && file_count == 1);
}

static void check_delete(void)
{
    unsigned before = sent_jobs, checks = idle_checks;
    assert(!mkdir("local", 0700) && !mkdir(DENEB_PRINT_JOB_SPOOL_DIR, 0700));
    write_text("receipt", "accepted");
    write_text(KEEP, "G1 X1\n;TIME:60\n");
    write_text(BRACKET, "G1 X1\n");

    /* A file on the drive never gets the button. */
    screen_mgr_push(&screen_print);
    wait_for_files();
    click("match.gcode");
    click(locale_get("print.review"));
    assert(button("print.start") && button("print.import") && !button("print.delete"));
    click(LV_SYMBOL_LEFT);
    click(locale_get("print.saved"));
    wait_for_files();
    assert(file_count == 2);

    /* Cancel returns to a review that can still start the job. */
    ask_to_delete("Bracket.gcode");
    press("print.cancel");
    assert(!strcmp(screen_mgr_current_name(), "print.review") && preview_fd >= 0);
    assert(!access(BRACKET, F_OK) && button("print.start") && idle_checks == checks);
    click(LV_SYMBOL_LEFT);

    /* A waiting job, a busy printer or service, and a time estimate that
     * still reads the file. None of them costs the page its file. */
    ask_to_delete("Bracket.gcode");
    write_text(DENEB_PENDING_JOB_PATH, "pending");
    press("print.delete");
    assert(shown(locale_get("print.delete_busy")) && idle_checks == checks);
    assert(!unlink(DENEB_PENDING_JOB_PATH));
    observed.plate_id = 42;
    press("print.delete");
    observed.plate_id = 0;
    atomic_store(&estimate.running, true);
    press("print.delete");
    atomic_store(&estimate.running, false);
    assert(shown(locale_get("print.delete_busy")) && idle_checks == checks);
    service_busy = true;
    press("print.delete");
    service_busy = false;
    assert(shown(locale_get("print.delete_busy")) && idle_checks == ++checks);
    int queue = deneb_pending_job_file_lock_empty_default();
    assert(queue >= 0 && !close(queue) && preview_fd >= 0 && !access(BRACKET, F_OK));

    /* An upload or a print holds the card. */
    int other = card_lock(LOCK_SH);
    assert(other >= 0);
    expect_refusal("print.delete_busy");
    assert(!close(other) && !access(BRACKET, F_OK) && shown("Bracket.gcode"));

    /* A replaced file and a replaced card are not what was shown. */
    ask_to_delete("Bracket.gcode");
    assert(!rename(BRACKET, "previous"));
    write_text(BRACKET, "G1 X1\n");
    expect_refusal("print.changed");
    assert(!access(BRACKET, F_OK));
    ask_to_delete("Bracket.gcode");
    assert(!rename("receipt", "old-receipt"));
    write_text("receipt", "accepted");
    expect_refusal("print.changed");
    assert(!access(BRACKET, F_OK));

    /* A card that was not accepted needs more than a look at the card. */
    ask_to_delete("Bracket.gcode");
    ready = false;
    expect_refusal("storage.changed");
    ready = true;
    click(LV_SYMBOL_REFRESH);
    wait_for_files();
    int spool = open(DENEB_PRINT_JOB_SPOOL_DIR, O_RDONLY | O_DIRECTORY);
    ask_to_delete("Bracket.gcode");
    assert(spool >= 0 && !flock(spool, LOCK_SH));
    expect_refusal("print.delete_failed");
    assert(!close(spool) && !access(BRACKET, F_OK));

    /* A job whose preview cannot be read can still be deleted, but only
     * the listed file. */
    write_text(BROKEN, "PK archive");
    click(LV_SYMBOL_REFRESH);
    wait_for_files();
    ask_to_delete("Broken.gcode");
    press("print.cancel");
    assert(!button("print.start") && button("print.delete") && !access(BROKEN, F_OK));
    click(LV_SYMBOL_LEFT);
    ask_to_delete("Broken.gcode");
    assert(!unlink("previous") && !rename(BROKEN, "previous"));
    write_text(BROKEN, "PK archive");
    expect_refusal("print.changed");
    assert(!access(BROKEN, F_OK));
    /* The print service still writes its log line about the idle check. */
    ask_to_delete("Broken.gcode");
    atomic_store(&short_lease, card_lock(LOCK_SH));
    assert(atomic_load(&short_lease) >= 0);
    press("print.delete");
    expect_deleted("Broken.gcode");
    assert(atomic_load(&short_lease) < 0);
    assert(access(BROKEN, F_OK) && !access(BRACKET, F_OK));

    /* The card did not confirm the deletion, so never claim success. */
    ask_to_delete("Bracket.gcode");
    atomic_store(&fail_sync, true);
    expect_refusal("print.delete_unknown");
    atomic_store(&fail_sync, false);
    assert(!shown("Bracket.gcode") && !shown("Deleted: Bracket.gcode") && shown("Keep.gcode"));

    /* Until the result is known nothing can use the card or the queue,
     * and the page cannot be left. */
    write_text(BRACKET, "G1 X1\n");
    click(LV_SYMBOL_REFRESH);
    wait_for_files();
    unsigned files = open_files();
    ask_to_delete("Bracket.gcode");
    atomic_store(&hold_sync, true);
    press("print.delete");
    for (int i = 0; i < 5000 && !atomic_load(&sync_waiting); ++i)
        usleep(1000);
    run_timers();
    assert(atomic_load(&sync_waiting) && shown(locale_get("print.deleting")));
    assert(!button(LV_SYMBOL_LEFT) && card_lock(LOCK_SH) < 0);
    assert(deneb_pending_job_file_lock_empty_default() < 0);
    assert(lv_obj_has_state(button("print.cancel"), LV_STATE_DISABLED));
    assert(lv_obj_has_state(button("print.delete"), LV_STATE_DISABLED));
    lv_obj_send_event(button("print.cancel"), LV_EVENT_CLICKED, NULL);
    lv_obj_send_event(button("print.delete"), LV_EVENT_CLICKED, NULL);
    assert(!strcmp(screen_mgr_current_name(), "print.delete"));
    atomic_store(&hold_sync, false);
    expect_deleted("Bracket.gcode");
    assert(access(BRACKET, F_OK) && !access(KEEP, F_OK) && shown("Keep.gcode"));
    assert(file_count == 1 && open_files() == files);
    queue = deneb_pending_job_file_lock_empty_default();
    other = card_lock(LOCK_EX);
    assert(queue >= 0 && !close(queue) && other >= 0 && !close(other));

    /* The only job of the second page. Stay there while it exists, and show
     * the first page once it is gone, whatever the page said about it. */
    char path[80];
    for (int i = 0; i < MAX_FILES; ++i) {
        snprintf(path, sizeof(path), DENEB_PRINT_JOB_SPOOL_DIR "/part%02d.gcode", i);
        write_text(path, "G1 X1\n");
    }
    open_second_page();
    char last[64];
    strcpy(last, file_entries[0].name);
    ask_to_delete(last);
    other = card_lock(LOCK_SH);
    expect_refusal("print.delete_busy");
    assert(!close(other) && file_offset == MAX_FILES && file_count == 1 && shown(last));
    ask_to_delete(last);
    atomic_store(&fail_sync, true);
    expect_refusal("print.delete_unknown");
    atomic_store(&fail_sync, false);
    assert(!file_offset && file_count == MAX_FILES && !more_files);
    write_text(KEEP, "G1 X1\n");
    snprintf(path, sizeof(path), DENEB_PRINT_JOB_SPOOL_DIR "/%s", last);
    write_text(path, "G1 X1\n");
    open_second_page();
    strcpy(last, file_entries[0].name);
    ask_to_delete(last);
    press("print.delete");
    expect_deleted(last);
    assert(!file_offset && file_count == MAX_FILES && !more_files);

    /* A rebuilt stack, as after a language change, loses the file. */
    ask_to_delete(file_entries[0].name);
    screen_mgr_rebuild_stack();
    assert(shown(locale_get("print.changed")));
    assert(lv_obj_has_state(button("print.delete"), LV_STATE_DISABLED));
    press("print.cancel");
    assert(shown(locale_get("print.changed")) && !button("print.delete"));
    click(LV_SYMBOL_LEFT);
    screen_mgr_pop();

    assert(sent_jobs == before && !access("usb/match.gcode", F_OK));
    write_text(KEEP, "");
    assert(!unlink(KEEP));
    for (int i = 0; i < MAX_FILES; ++i) {
        snprintf(path, sizeof(path), DENEB_PRINT_JOB_SPOOL_DIR "/part%02d.gcode", i);
        write_text(path, "");
        assert(!unlink(path));
    }
    assert(!unlink("receipt") && !unlink("old-receipt") && !unlink("previous"));
    assert(!rmdir(DENEB_PRINT_JOB_SPOOL_DIR) && !rmdir("local"));
}

static void check_pages(const char *dir)
{
    const char *pla = deneb_print_profile_material_choice(0)->guid;
    const char *petg = deneb_print_profile_material_choice(2)->guid;
    char path[PATH_MAX];
    assert(snprintf(path, sizeof(path), "%s:/usr/bin:/bin", dir) < (int)sizeof(path));
    assert(!setenv("PATH", path, 1));
    write_text("uci", "#!/bin/sh\ncase \"$*\" in\n"
               "'-q show " DENEB_PROFILE_SHOW "')\n"
               "    echo \"" DENEB_PROFILE_MATERIAL_KEY "='$(cat material)'\"\n"
               "    [ ! -s older ] || echo \"" DENEB_PROFILE_NOZZLE_MATERIAL_KEY "='$(cat older)'\" ;;\n"
               "'-q get " DENEB_PROFILE_SECTION "nozzle_size') cat nozzle ;;\n"
               "'-q -P '*' set " DENEB_PROFILE_NOZZLE_MATERIAL_KEY "=') : > staged ;;\n"
               "'-q -p '*' commit " DENEB_PROFILE_CONFIG "') mv staged older ;;\n"
               "*) exit 1 ;;\nesac\n");
    assert(!chmod("uci", 0700));
    write_text("material", pla);
    write_text("nozzle", "0.4\n");
    write_text("older", "");
    assert(!mkdir("usb", 0700));

    buf_t red = make_png(116, 116, 255, 0, 0);
    write_job("match.gcode", pla, "0.4", &red);
    write_job("mismatch.gcode", petg, "0.6", NULL);
    write_job("nozzle.gcode", pla, "0.6", &red);
    buf_t broken = header();
    put_text(&broken, "; material_guid: ");
    put_text(&broken, pla);
    put_text(&broken, "\n; nozzle_size: 0.4\n; thumbnail begin 116x116 8\n; AAAAAAAA\n"
             "; thumbnail end\nG28\n; estimated printing time (normal mode) = 4m 1s\n");
    FILE *f = fopen("usb/broken.gcode", "w");
    assert(f && fwrite(broken.data, 1, broken.size, f) == broken.size && !fclose(f));
    free(broken.data);

    screen_mgr_push(&screen_print);

    /* Deferring the plate check blocks Review and a newly occupied plate
     * also blocks Start on an already open review. Neither sends a job. */
    snprintf(selected_name, sizeof(selected_name), "match.gcode");
    snprintf(selected_path, sizeof(selected_path), "usb/match.gcode");
    observed.plate_id = 42;
    click(locale_get("print.review"));
    assert(shown(locale_get("plate.title")) && !sent_jobs && preview_fd < 0);
    observed.connected = false;
    click(locale_get("print.review"));
    assert(shown(locale_get("material.busy")) && !sent_jobs);
    observed.connected = true;
    /* The hint goes with its reason, without another tap. */
    refresh_files();
    assert(shown(locale_get("plate.title")) && !shown(locale_get("material.busy")));
    observed.plate_id = 0;
    refresh_files();
    assert(shown(locale_get("print.ready")) && !shown(locale_get("plate.title")));
    /* Anything else on the line stays. */
    lv_label_set_text(status_msg, locale_get("material.busy"));
    refresh_files();
    refresh_files();
    assert(shown(locale_get("material.busy")) && !shown(locale_get("print.ready")));
    open_file("match.gcode");
    observed.plate_id = 43;
    click(locale_get("print.start"));
    assert(shown(locale_get("plate.title")) && !sent_jobs && preview_fd < 0);
    observed.plate_id = 0;
    open_file("mismatch.gcode");
    observed.plate_id = 44;
    click(locale_get("print.start"));
    assert(shown(locale_get("plate.title")) && !sent_jobs && preview_fd < 0);
    observed.plate_id = 0;

    /* A hint left behind an open review still follows the printer. */
    refresh_files();
    assert(shown(locale_get("print.ready")));
    open_file("match.gcode");
    observed.plate_id = 45;
    click(LV_SYMBOL_LEFT);
    refresh_files();
    assert(shown(locale_get("plate.title")) && !shown(locale_get("print.ready")));
    observed.plate_id = 0;

    /* A matching file with a preview starts straight from the review. */
    select_during_pause();
    click(locale_get("print.review"));
    assert(!strcmp(screen_mgr_current_name(), "print.review"));
    assert(picture.data && count_images(lv_screen_active()) == 1);
    assert(!shown(locale_get("print.no_preview")) && !shown(locale_get("print_conflict.title")));
    assert(shown("~1:05:05"));
    click(locale_get("print.start"));
    assert(sent_jobs == 1 && !strcmp(screen_mgr_current_name(), "menu.print"));
    assert(!picture.data && preview_fd < 0);
    check_ended_start();
    check_drive_of_start();

    /* Leave a pending read, then review a file changed before its read.
     * Neither result may appear on the new page. */
    open_file("broken.gcode");
    lv_tick_inc(100);
    lv_timer_handler();
    assert(estimate_requested);
    click(LV_SYMBOL_LEFT);
    assert(!estimate_timer);
    open_file("nozzle.gcode");
    write_text("usb/nozzle.gcode", "G1 X1\n; estimated printing time (normal mode) = 2h\n");
    wait_for_estimate();
    assert(!shown("~0:04:01") && !shown("~2:00:00") && sent_jobs == 1);
    click(LV_SYMBOL_LEFT);
    write_job("nozzle.gcode", pla, "0.6", &red);

    /* A malformed preview falls back to the frame and still allows a start. */
    open_file("broken.gcode");
    assert(!picture.data && count_images(lv_screen_active()) == 0);
    assert(shown(locale_get("print.no_preview")));
    wait_for_estimate();
    assert(shown("~0:04:01") && shown("broken.gcode") && sent_jobs == 1);
    lv_area_t name, time;
    lv_obj_get_coords(find_label(lv_screen_active(), "broken.gcode"), &name);
    lv_obj_get_coords(find_label(lv_screen_active(), "~0:04:01"), &time);
    assert(name.x1 >= 0 && name.x2 < time.x1 && time.x2 < 320);
    click(locale_get("print.start"));
    assert(sent_jobs == 2);

    /* Material and nozzle differ: Start opens the mismatch page first. */
    open_file("mismatch.gcode");
    second_tap("print.start");
    assert(shown(locale_get("print.no_preview")) && shown(locale_get("print_conflict.title")));
    click(locale_get("print.start"));
    assert(!strcmp(screen_mgr_current_name(), "print_conflict.title") && sent_jobs == 2);
    check_row(locale_get("menu.material"), deneb_print_profile_material_choice(0)->label,
              deneb_print_profile_material_choice(2)->label);
    check_row(locale_get("status.nozzle"), "0.4 mm", "0.6 mm");
    click(locale_get("print_conflict.cancel"));
    assert(!strcmp(screen_mgr_current_name(), "print.review") && sent_jobs == 2);
    change_material_first("usb/mismatch.gcode", pla, petg);
    click(locale_get("print.start"));
    click(locale_get("print_conflict.continue"));
    assert(sent_jobs == 3 && !strcmp(screen_mgr_current_name(), "menu.print"));
    assert(!picture.data && preview_fd < 0);

    /* A slicer can write the GUID in capitals. It is the same material. */
    write_job("match.gcode", "506C9F0D-E3AA-4BD4-B2D2-23E2425B1AA9", "0.4", &red);
    write_text("older", deneb_print_profile_material_choice(3)->guid);
    open_file("match.gcode");
    check_unconfirmed_material();
    write_job("match.gcode", pla, "0.4", &red);
    sent_jobs -= 2;

    /* Continue with another material than the selected one settles nothing. */
    write_text("older", petg);
    open_file("mismatch.gcode");
    click(locale_get("print.start"));
    click(locale_get("print_conflict.continue"));
    assert(sent_jobs-- == 4 && !strcmp(older_material(), petg));
    write_text("older", "");

    /* Only the nozzle differs, so only its row appears. */
    open_file("nozzle.gcode");
    assert(picture.data);
    click(locale_get("print.start"));
    assert(!shown(locale_get("menu.material")) && shown(locale_get("status.nozzle")));
    assert(!shown(locale_get("material.change")));

    /* Settings changed while the page was open: nothing is sent. */
    write_text("nozzle", "0.6\n");
    click(locale_get("print_conflict.continue"));
    assert(sent_jobs == 3 && !strcmp(screen_mgr_current_name(), "menu.print"));
    assert(shown(locale_get("print.changed")));
    write_text("nozzle", "0.4\n");

    /* The file changed between review and Continue: nothing is sent. */
    open_file("mismatch.gcode");
    click(locale_get("print.start"));
    write_job("mismatch.gcode", petg, "0.8", NULL);
    click(locale_get("print_conflict.continue"));
    assert(sent_jobs == 3 && shown(locale_get("print.changed")));

    /* A rebuilt stack, as after a language change, loses the selection.
     * The page then offers Cancel only. */
    open_file("mismatch.gcode");
    click(locale_get("print.start"));
    check_row(locale_get("status.nozzle"), "0.4 mm", "0.8 mm");
    screen_mgr_rebuild_stack();
    assert(!strcmp(screen_mgr_current_name(), "print_conflict.title"));
    assert(shown(locale_get("print.changed")));
    lv_obj_t *proceed = lv_obj_get_parent(find_label(lv_screen_active(),
                                                     locale_get("print_conflict.continue")));
    assert(lv_obj_has_state(proceed, LV_STATE_DISABLED));
    click(locale_get("print_conflict.cancel"));
    assert(shown(locale_get("print.changed")) && !shown(locale_get("print.start")));
    click(LV_SYMBOL_LEFT);
    assert(!strcmp(screen_mgr_current_name(), "menu.print") && sent_jobs == 3);

    screen_mgr_pop();
    check_folders(pla);
    check_usb_names();
    check_hidden();
    check_saved_jobs();
    check_delete();
    check_import();
    check_plain_copy();
    assert(forbidden == 0);
    free(red.data);
    const char *names[] = { "usb/match.gcode", "usb/mismatch.gcode", "usb/nozzle.gcode",
                            "usb/broken.gcode", "uci", "material", "nozzle", "older", "maintenance.lock" };
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++)
        assert(!unlink(names[i]));
    assert(!rmdir("usb"));
}

/* The button for this key, with its whole text inside the display. */
static lv_area_t fitted_button(lv_obj_t *page, const char *key)
{
    lv_obj_t *target = find_button(page, locale_get(key));
    assert(target);
    lv_area_t area;
    lv_obj_get_coords(target, &area);
    assert(area.x1 >= 0 && area.x2 < 320 && area.y1 >= UI_HEADER_H && area.y2 < 240);
    lv_obj_t *text = find_label(target, locale_get(key));
    assert(lv_obj_get_width(text) <= lv_obj_get_content_width(target));
    return area;
}

/* Delete stands apart from Start. Cancel takes its place on the next page,
 * so a second tap there cannot confirm. */
static void check_delete_layout(void)
{
    saved_jobs = local_files = true;
    lv_obj_t *page = render_review(true, false);
    lv_obj_update_layout(page);
    lv_area_t start = fitted_button(page, "print.start"), ask = fitted_button(page, "print.delete");
    assert(ask.x1 - start.x2 > 24 && lv_obj_get_scroll_bottom(page) <= 0);

    /* Without a preview, Delete keeps its place and Start is absent. */
    deletable = true;
    lv_obj_t *unread = render_review(false, false);
    lv_obj_update_layout(unread);
    lv_area_t alone = fitted_button(unread, "print.delete");
    assert(!memcmp(&alone, &ask, sizeof(ask)) && !find_button(unread, locale_get("print.start")));
    lv_point_t size;
    lv_text_get_size(&size, locale_get("print.unreadable"), &deneb_font_12, 0, 0, LV_COORD_MAX, 0);
    assert(size.x <= 292);
    lv_obj_delete(unread);
    deletable = false;
    lv_obj_send_event(find_button(page, locale_get("print.delete")), LV_EVENT_CLICKED, NULL);
    close_review();
    lv_obj_delete(page);
    saved_jobs = local_files = false;

    page = lv_screen_active();
    lv_obj_t *question = find_label(page, locale_get("print.delete_confirm"));
    lv_obj_t *status = find_label(page, locale_get("print.changed"));
    assert(question && status);
    lv_obj_update_layout(page);
    lv_area_t cancel = fitted_button(page, "print.cancel"), confirm = fitted_button(page, "print.delete"), area;
    lv_obj_get_coords(question, &area);
    assert(area.x1 >= 0 && area.x2 < 320 && area.y2 < cancel.y1);
    assert(confirm.x2 < cancel.x1 && confirm.x2 < ask.x1 && cancel.y2 == 240 - 9);
    assert(cancel.x1 <= ask.x1 && cancel.x2 >= ask.x2 && cancel.y1 <= ask.y1 + 8);
    lv_obj_t *text_card = lv_obj_get_parent(lv_obj_get_parent(status));
    const char *reasons[] = {"print.changed", "print.deleting", "print.delete_busy",
                             "print.delete_unknown", "print.delete_failed", "storage.changed"};
    for (size_t i = 0; i < sizeof(reasons) / sizeof(reasons[0]); i++) {
        lv_label_set_text(status, locale_get(reasons[i]));
        lv_obj_update_layout(page);
        lv_obj_get_coords(status, &area);
        assert(area.x1 >= 0 && area.x2 < 320 && area.y2 < confirm.y1);
        assert(lv_obj_get_scroll_bottom(text_card) <= 0);
    }
    lv_label_set_text(find_label(button("print.cancel"), locale_get("print.cancel")),
                      locale_get("print_conflict.close"));
    lv_obj_update_layout(page);
    fitted_button(page, "print_conflict.close");
    screen_mgr_pop();
}

static void check_action_layout(const char *locales)
{
    int cwd = open(".", O_RDONLY | O_DIRECTORY);
    assert(cwd >= 0 && !chdir(locales));
    const char *languages[] = {"en", "de", "fr", "nl", "zh-Hans", "en-pirate", "en-1337"};
    review.mismatch = true;
    for (size_t i = 0; i < sizeof(languages) / sizeof(languages[0]); i++) {
        assert(!locale_set(languages[i]));
        assert((!strcmp(locale_get("print.import"), "Save G-code")) == (i == 0));
        lv_obj_t *page = render_review(true, false);
        lv_obj_update_layout(page);
        const char *actions[] = {"print.start", "print.import"};
        lv_area_t buttons[2];
        for (int n = 0; n < 2; ++n) {
            lv_obj_t *text = find_label(page, locale_get(actions[n]));
            assert(text);
            lv_obj_t *button = lv_obj_get_parent(text);
            lv_obj_get_coords(button, &buttons[n]);
            assert(buttons[n].x1 >= 0 && buttons[n].x2 < 320 &&
                   buttons[n].y1 >= UI_HEADER_H && buttons[n].y2 < 240);
            assert(lv_obj_get_width(text) <= lv_obj_get_content_width(button));
        }
        assert(buttons[0].x2 < buttons[1].x1);
        /* The advice to leave the drive in is readable at a glance. */
        lv_obj_t *hint = find_label(page, locale_get("print.keep_usb"));
        lv_point_t size;
        lv_area_t line;
        lv_text_get_size(&size, lv_label_get_text(hint), &deneb_font_12, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lv_obj_get_coords(hint, &line);
        assert(size.x <= lv_obj_get_width(hint) && line.y2 < buttons[0].y1);
        /* The last line of the comparison is not cut off. */
        lv_area_t column;
        lv_obj_t *last = find_label(page, locale_get("print_conflict.title"));
        lv_obj_get_coords(last, &line);
        lv_obj_get_coords(lv_obj_get_parent(last), &column);
        assert(line.y1 >= column.y1 && line.y2 <= column.y2);
        assert(lv_obj_get_scroll_bottom(page) <= 0);
        /* It stays when a save reports something, and all of it fits. */
        static const char *const reports[] = {"print.importing", "print.import_failed", "print.space", "print.bad_size",
                                              "print.changed", "material.busy"};
        lv_obj_set_hidden(copy_notice, false);
        for (size_t r = 0; r < sizeof(reports) / sizeof(reports[0]); ++r) {
            lv_label_set_text(copy_notice, locale_get(reports[r]));
            lv_obj_update_layout(page);
            assert(lv_obj_get_scroll_bottom(page) <= 0);
        }
        close_review();
        lv_obj_delete(page);
        check_delete_layout();
    }
    assert(!locale_set("en") && !fchdir(cwd) && !close(cwd));
}

int main(int argc, char **argv)
{
    check_reader();

    static uint16_t draw_buffer[320 * 40];
    lv_init();
    deneb_fonts_init();
    lv_display_t *display = lv_display_create(320, 240);
    assert(display && locale_init("en") == 0);
    lv_display_set_color_format(display, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(display, draw_buffer, NULL, sizeof(draw_buffer),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(display, flush_frame);
    screen_mgr_init();
    screen_mgr_push(&root);
    assert(argc == 2);
    check_action_layout(argv[1]);

    char dir[] = "print-review-XXXXXX", cwd[PATH_MAX];
    assert(mkdtemp(dir) && chdir(dir) == 0 && getcwd(cwd, sizeof(cwd)));
    check_pages(cwd);
    assert(!chdir("..") && !rmdir(dir));

    lv_display_delete(display);
    locale_deinit();
    lv_deinit();
    return 0;
}
