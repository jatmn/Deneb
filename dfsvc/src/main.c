/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Native Deneb Digital Factory connector.
 *
 * This replaces the stock Python connector process. It intentionally reuses the
 * existing Gershwin/ZMQ Digital Factory control contract so deneb-api
 * digital-factory remains the UI-side bridge.
 */

#include <errno.h>
#include <ctype.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/prctl.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include <mbedtls/base64.h>
#include <mbedtls/net_sockets.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <psa/crypto.h>
#include <zmq.h>

#include "digital_factory_service.h"
#include "digital_factory_transfer.h"
#include "file_write.h"
#include "print_job_file.h"
#include "print_profile.h"
#include "ws_upgrade_header.h"
#ifdef DENEB_RELEASE_CHECK
#include "release_response.h"
#endif

#define IPC_BASE "tcp://127.0.0.1:"
#define GERSHWIN_PUB_BASE 5546
#define DF_PUB_PORT 5549
#define SOURCE "digitalfactory"
#define STATUS_TARGET "coordinator::digitalfactory::status"
#define CONNECT_SERVICE "digitalfactory::connector::connect"
#define DISCONNECT_SERVICE "digitalfactory::connector::disconnect"
#define DF_HANDLING_SERVICE "coordinator::digitalfactory::handling"
#ifndef API_SOCKET_PATH
#define API_SOCKET_PATH "/var/run/deneb-api.sock"
#endif
#define DF_DOWNLOAD_DIR "/tmp"
#define DF_FD_PATH "/proc/self/fd/%d"
#ifndef DF_STATUS_FILE
#define DF_STATUS_FILE "/tmp/deneb-df-status"
#endif
#ifndef DF_PAIR_REQUEST_FILE
#define DF_PAIR_REQUEST_FILE "/tmp/deneb-df-pair-request"
#endif

#define DF_STATE_DISCONNECTED 0
#define DF_STATE_ENTER_PIN 1
#define DF_STATE_CONNECTED 2
#define DF_STATE_RECONNECTING 3
#define DF_INSTR_UPDATE_FIRMWARE 4
#define DF_WS_PING_INTERVAL_MS 10000
#define DF_WS_PING_TIMEOUT_MS 30000
#define DF_WS_UPGRADE_CHUNK 256
#define DF_STATUS_REQUEST_STALE_MS 120000
#define DF_PAIR_REQUEST_TTL_SECONDS 120

#if defined(__GNUC__)
#define DF_NOINLINE __attribute__((noinline))
#else
#define DF_NOINLINE
#endif

static volatile sig_atomic_t g_stop = 0;

typedef struct {
    uint8_t *buf;
    size_t len;
    size_t cap;
} mp_buf_t;

typedef struct {
    const uint8_t *buf;
    size_t len;
    size_t pos;
} mp_reader_t;

typedef struct {
    char scheme[8];
    char host[128];
    char port[8];
    char path[256];
} df_url_t;

typedef struct {
    mbedtls_net_context net;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    bool connected;
    bool immediate_read;
    int64_t read_deadline_ms;
    uint8_t upgrade_tail[DF_WS_UPGRADE_CHUNK];
    size_t upgrade_tail_pos;
    size_t upgrade_tail_len;
} ws_client_t;

static void on_signal(int sig)
{
    (void)sig;
    g_stop = 1;
}

static int64_t monotonic_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void log_line(const char *level, const char *msg)
{
    fprintf(stderr, "deneb-dfsvc: %s: %s\n", level, msg);
}

static void logf_line(const char *level, const char *fmt, ...)
{
    va_list ap;
    fprintf(stderr, "deneb-dfsvc: %s: ", level);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
}

static int run_read_line(const char *cmd, char *dst, size_t dst_size)
{
    if (!dst || dst_size == 0)
        return -1;
    dst[0] = '\0';
    FILE *fp = popen(cmd, "r");
    if (!fp)
        return -1;
    if (!fgets(dst, (int)dst_size, fp)) {
        pclose(fp);
        return -1;
    }
    int rc = pclose(fp);
    size_t len = strlen(dst);
    while (len > 0 && (dst[len - 1] == '\n' || dst[len - 1] == '\r'))
        dst[--len] = '\0';
    return rc == 0 ? 0 : -1;
}

static void uci_get(const char *key, const char *fallback,
                    char *dst, size_t dst_size)
{
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "uci -q get %s 2>/dev/null", key);
    if (run_read_line(cmd, dst, dst_size) < 0 || dst[0] == '\0') {
        snprintf(dst, dst_size, "%s", fallback ? fallback : "");
    }
}

static int run_argv(char *const argv[])
{
    pid_t pid = fork();
    if (pid < 0)
        return -1;
    if (pid == 0) {
        execvp(argv[0], argv);
        _exit(127);
    }

    int status = 0;
    if (waitpid(pid, &status, 0) < 0)
        return -1;
    return WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
}

static void uci_set_option(const char *name, const char *value)
{
    char option[128];
    if (value && value[0]) {
        char assignment[320];
        int n = snprintf(assignment, sizeof(assignment),
                         "ultimaker.option.%s=%s", name, value);
        if (n <= 0 || (size_t)n >= sizeof(assignment))
            return;
        char *set_argv[] = {"uci", "-q", "set", assignment, NULL};
        char *commit_argv[] = {"uci", "-q", "commit", "ultimaker", NULL};
        if (run_argv(set_argv) == 0)
            (void)run_argv(commit_argv);
    } else {
        int n = snprintf(option, sizeof(option), "ultimaker.option.%s", name);
        if (n <= 0 || (size_t)n >= sizeof(option))
            return;
        char *delete_argv[] = {"uci", "-q", "delete", option, NULL};
        char *commit_argv[] = {"uci", "-q", "commit", "ultimaker", NULL};
        (void)run_argv(delete_argv);
        (void)run_argv(commit_argv);
    }
}

static void digital_factory_disable_service(void)
{
    char *disable_argv[] = {DENEB_DF_INIT, "disable", NULL};
    (void)run_argv(disable_argv);
}

static bool pair_request_is_fresh(void)
{
    struct stat st;
    if (stat(DF_PAIR_REQUEST_FILE, &st) != 0)
        return false;
    return time(NULL) - st.st_mtime <= DF_PAIR_REQUEST_TTL_SECONDS;
}

static void clear_pair_request(void)
{
    unlink(DF_PAIR_REQUEST_FILE);
}

static void create_pair_request(void)
{
    int fd = open(DF_PAIR_REQUEST_FILE, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd >= 0)
        close(fd);
}


static int socket_write_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    while (len > 0) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (n == 0)
            return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static ssize_t socket_read(int fd, char *buf, size_t len)
{
    ssize_t n;
    do {
        n = read(fd, buf, len);
    } while (n < 0 && errno == EINTR);
    return n;
}

/* Deneb's HTTP server normally sends Content-Length and closes the socket. */
static int local_content_length(const char *headers, size_t capacity, size_t *size)
{
    const char field[] = "Content-Length:";
    *size = capacity;
    const char *line = strstr(headers, "\r\n");
    while (line) {
        line += 2;
        if (strncasecmp(line, field, sizeof(field) - 1) == 0) {
            const char *value = line + sizeof(field) - 1;
            value += strspn(value, " \t");
            if (*value < '0' || *value > '9')
                return -1;
            char *end;
            errno = 0;
            unsigned long length = strtoul(value, &end, 10);
            end += strspn(end, " \t");
            if (errno == ERANGE || length >= capacity || strncmp(end, "\r\n", 2) != 0)
                return -1;
            *size = (size_t)length;
            return 0;
        }
        line = strstr(line, "\r\n");
    }
    return 0;
}

static int local_api_read_response(int fd, char *headers, size_t header_size,
                                   char *out, size_t out_size)
{
    size_t used = 0;
    char *separator = NULL;
    while (!separator && used < header_size - 1) {
        size_t scan = used > 3 ? used - 3 : 0;
        ssize_t n = socket_read(fd, headers + used, header_size - 1 - used);
        if (n <= 0)
            return -1;
        used += (size_t)n;
        headers[used] = '\0';
        separator = strstr(headers + scan, "\r\n\r\n");
    }
    if (!separator)
        return -1;
    char *payload = separator + 4;
    separator[2] = '\0';
    int status_code;
    char after_status;
    size_t expected;
    if (sscanf(headers, "HTTP/%*s %3d%c", &status_code, &after_status) != 2 ||
        status_code < 100 || (after_status != ' ' && after_status != '\r') ||
        local_content_length(headers, out_size, &expected) != 0)
        return -1;

    size_t limit = expected < out_size ? expected : out_size - 1;
    used -= (size_t)(payload - headers);
    if (used > limit)
        return -1;
    memcpy(out, payload, used);
    while (used < limit) {
        ssize_t n = socket_read(fd, out + used, limit - used);
        if (n < 0)
            return -1;
        if (n == 0)
            break;
        used += (size_t)n;
    }
    /* The private API closes after each reply, including declared-length replies. */
    if ((expected < out_size && used != expected) ||
        (used == limit && socket_read(fd, headers, 1) != 0))
        return -1;
    if (memchr(out, '\0', used))
        return -1;
    out[used] = '\0';
    return status_code;
}

static int local_api_request(const char *method, const char *path,
                             const char *body, char *out, size_t out_size)
{
    int fd = -1;
    struct sockaddr_un addr;
    char headers[1024];
    int status_code = -1;

    if (!out || out_size == 0)
        return -1;
    out[0] = '\0';

    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    struct timeval tv = {.tv_sec = 2, .tv_usec = 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", API_SOCKET_PATH);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0)
        goto out;

    int body_len = body ? (int)strlen(body) : 0;
    int n = snprintf(headers, sizeof(headers),
                     "%s %s HTTP/1.1\r\n"
                     "Host: deneb.local\r\n"
                     "Connection: close\r\n"
                     "Content-Type: text/plain\r\n"
                     "Content-Length: %d\r\n"
                     "\r\n"
                     "%s",
                     method, path, body_len, body ? body : "");
    if (n <= 0 || (size_t)n >= sizeof(headers))
        goto out;
    if (socket_write_all(fd, headers, (size_t)n) < 0)
        goto out;

    status_code = local_api_read_response(fd, headers, sizeof(headers), out, out_size);
    if (status_code < 0)
        out[0] = '\0';

out:
    if (fd >= 0)
        close(fd);
    return status_code;
}

static bool df_is_guid(const char *uuid)
{
    if (!uuid || strlen(uuid) != 36)
        return false;
    for (size_t i = 0; i < 36; i++) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (uuid[i] != '-')
                return false;
        /*
         * Keep this lowercase-only for Digital Factory cloud protocol fields.
         * Do not widen it to generic UUID permissiveness unless old firmware
         * source or captured DF traffic proves uppercase A-F is valid here.
         */
        } else if (!((uuid[i] >= '0' && uuid[i] <= '9') ||
                     (uuid[i] >= 'a' && uuid[i] <= 'f'))) {
            return false;
        }
    }
    return true;
}

static void read_host_guid(char *out, size_t out_size)
{
    size_t i;

    if (!out || out_size == 0)
        return;
    uci_get("ultimaker.option.host_guid", "", out, out_size);
    if (!out[0])
        uci_get("deneb.system.guid",
                "00000000-0000-0000-0000-000000000000", out, out_size);
    for (i = 0; out[i]; i++)
        out[i] = (char)tolower((unsigned char)out[i]);
    if (!df_is_guid(out))
        snprintf(out, out_size, "00000000-0000-0000-0000-000000000000");
}

/* Takes ownership of file_fd, including on failure. */
static DF_NOINLINE int local_api_upload_file(int file_fd, const char *file_name,
                                 const char *job_instance_uuid,
                                 const char *cloud_job_id,
                                 char *out, size_t out_size)
{
    int fd = -1;
    struct sockaddr_un addr;
    struct stat st;
    char boundary[64];
    char meta[768];
    char head[512];
    char tail[64];
    char hdr[1024];
    char resp[8192];
    char chunk[2048];
    size_t used = 0;
    int status_code = -1;

    if (!out || out_size == 0)
        goto out;
    out[0] = '\0';
    if (g_stop || fstat(file_fd, &st) < 0 || st.st_size <= 0 ||
        lseek(file_fd, 0, SEEK_SET) < 0)
        goto out;
    snprintf(boundary, sizeof(boundary), "deneb-dfsvc-%lld",
             (long long)time(NULL));
    snprintf(meta, sizeof(meta),
             "--%s\r\n"
             "Content-Disposition: form-data; name=\"job_instance_uuid\"\r\n\r\n"
             "%s\r\n"
             "--%s\r\n"
             "Content-Disposition: form-data; name=\"cloud_job_id\"\r\n\r\n"
             "%s\r\n"
             "--%s\r\n"
             "Content-Disposition: form-data; name=\"owner\"\r\n\r\n"
             "Digital Factory\r\n",
             boundary, job_instance_uuid ? job_instance_uuid : "",
             boundary, cloud_job_id ? cloud_job_id : "",
             boundary);
    snprintf(head, sizeof(head),
             "--%s\r\n"
             "Content-Disposition: form-data; name=\"file\"; filename=\"%s\"\r\n"
             "Content-Type: application/octet-stream\r\n\r\n",
             boundary, file_name);
    snprintf(tail, sizeof(tail), "\r\n--%s--\r\n", boundary);
    long long content_len = (long long)strlen(meta) + (long long)strlen(head) +
                            (long long)st.st_size + (long long)strlen(tail);

    fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0)
        goto out;
    struct timeval tv = {.tv_sec = 5, .tv_usec = 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", API_SOCKET_PATH);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0)
        goto out;

    int n = snprintf(hdr, sizeof(hdr),
                     "POST /cluster-api/v1/print_jobs HTTP/1.1\r\n"
                     "Host: deneb.local\r\n"
                     "Connection: close\r\n"
                     "Content-Type: multipart/form-data; boundary=%s\r\n"
                     "Content-Length: %lld\r\n\r\n",
                     boundary, content_len);
    if (n <= 0 || (size_t)n >= sizeof(hdr))
        goto out;
    if (socket_write_all(fd, hdr, (size_t)n) < 0 ||
        socket_write_all(fd, meta, strlen(meta)) < 0 ||
        socket_write_all(fd, head, strlen(head)) < 0)
        goto out;

    while (!g_stop) {
        ssize_t r = read(file_fd, chunk, sizeof(chunk));
        if (r == 0)
            break;
        if (r < 0 && errno == EINTR)
            continue;
        if (r < 0 || socket_write_all(fd, chunk, (size_t)r) < 0)
            goto out;
    }

    /* The last multipart boundary needs no data from our temporary file. */
    close(file_fd);
    file_fd = -1;
    if (g_stop || socket_write_all(fd, tail, strlen(tail)) < 0)
        goto out;

    while (used + 1 < sizeof(resp)) {
        ssize_t r = read(fd, resp + used, sizeof(resp) - used - 1);
        if (r <= 0)
            break;
        used += (size_t)r;
    }
    resp[used] = '\0';
    if (sscanf(resp, "HTTP/%*s %d", &status_code) != 1)
        goto out;
    char *payload = strstr(resp, "\r\n\r\n");
    if (payload) {
        payload += 4;
        snprintf(out, out_size, "%s", payload);
    }

out:
    if (file_fd >= 0)
        close(file_fd);
    if (fd >= 0)
        close(fd);
    return status_code;
}

/* Both admission and the single-printer fallback consume the same JSON
 * string. Keep accepting the unquoted labels served by older builds. */
static bool read_printer_status(char *status, size_t size)
{
    if (local_api_request("GET", "/api/v1/printer/status", NULL,
                          status, size) != 200)
        return false;
    size_t len = strcspn(status, "\r\n \t");
    if (status[len + strspn(status + len, "\r\n \t")])
        return false;
    if (status[0] == '"') {
        if (len < 2 || status[len - 1] != '"')
            return false;
        len -= 2;
        memmove(status, status + 1, len);
    }
    status[len] = '\0';
    return len && !strchr(status, '"');
}

static bool df_printer_is_idle(void)
{
    char status[64];
    return read_printer_status(status, sizeof(status)) && !strcmp(status, "idle");
}

static bool filename_has_print_extension(const char *name)
{
    size_t len;

    if (!name)
        return false;
    len = strlen(name);
    return (len >= 6 && strcasecmp(name + len - 6, ".gcode") == 0) ||
           (len >= 4 && strcasecmp(name + len - 4, ".ufp") == 0);
}

#define JOB_NAME_SIZE 1024 /* 255 characters of UTF-8 and more */

/* The API keeps a job only under a name that ends in .gcode, does not start
 * with a dot and has at most 127 characters. An .ufp becomes a .gcode there.
 * "out" needs room for all of "in", or the ending could get lost. */
static void sanitize_filename(const char *in, char *out, size_t out_size)
{
    char extension[] = ".gcode";
    size_t limit = 127 - strlen(extension);
    size_t n = 0, first;

    while (*in && n + 1 < out_size) {
        unsigned char c = (unsigned char)*in++;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')
            out[n++] = (char)c;
        else if (c == ' ')
            out[n++] = '_';
    }
    out[n] = '\0';
    if (filename_has_print_extension(out)) {
        const char *dot = strrchr(out, '.');
        n = (size_t)(dot - out);
        snprintf(extension, sizeof(extension), "%s", dot);
        out[n] = '\0';
    }
    first = strspn(out, ".");
    n -= first;
    if (n > limit)
        n = limit;
    memmove(out, out + first, n);
    snprintf(out + n, out_size - n, "%s%s", n ? "" : "digital_factory", extension);
}

static void sanitize_hostname(const char *in, char *out, size_t out_size)
{
    size_t n = 0;
    if (!out || out_size == 0)
        return;
    if (!in || !in[0])
        in = "Ultimaker";
    while (*in && n + 1 < out_size) {
        unsigned char c = (unsigned char)*in++;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_')
            out[n++] = (char)c;
        else if (c == ' ')
            out[n++] = '-';
    }
    out[n] = '\0';
    if (n == 0)
        snprintf(out, out_size, "Ultimaker");
}

static int open_job_file(void)
{
    char path[] = DF_DOWNLOAD_DIR "/deneb-df-XXXXXX";
    int fd = mkstemp(path);

    if (fd < 0)
        return -1;
    /* Keep scratch bytes tied to the owning descriptors across a restart. */
    if (unlink(path) < 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) < 0) {
        close(fd);
        return -1;
    }
    if (fd <= STDERR_FILENO) {
        int job_fd = fcntl(fd, F_DUPFD_CLOEXEC, STDERR_FILENO + 1);
        close(fd);
        return job_fd;
    }
    return fd;
}

static int wait_for_job_writer(pid_t pid, int fd, off_t prefix_size)
{
    const struct timespec interval = {.tv_nsec = 20 * 1000 * 1000};
    int status;
    struct stat st;

    if (pid < 0)
        return -1;
    for (;;) {
        /* A stop handled on another thread must also interrupt ingestion. */
        if (g_stop)
            (void)kill(pid, SIGKILL);
        pid_t waited = waitpid(pid, &status, WNOHANG);
        if (waited == pid)
            break;
        if (waited < 0 && errno != EINTR)
            return -1;
        if (waited == 0)
            nanosleep(&interval, NULL);
    }
    if (g_stop)
        return -1;
    if (!WIFEXITED(status))
        return -2;
    if (WEXITSTATUS(status) != 0)
        return WEXITSTATUS(status);
    return fstat(fd, &st) == 0 && st.st_size > prefix_size ? 0 : -3;
}

static pid_t start_job_writer(int fd)
{
    pid_t parent = getpid();
    pid_t pid = fork();
    /* The parent check also covers a daemon exit before prctl runs. */
    if (pid == 0 &&
        (prctl(PR_SET_PDEATHSIG, SIGKILL, 0L, 0L, 0L) < 0 ||
         getppid() != parent || dup2(fd, STDOUT_FILENO) < 0))
        _exit(126);
    return pid;
}

static int download_file_with_wget(const char *url, int fd, off_t prefix_size)
{
    /* The URL is an operand. An option can write diagnostics into the model. */
    if (g_stop || !url[0] || url[0] == '-')
        return -1;
    pid_t pid = start_job_writer(fd);
    if (pid == 0) {
        execlp("wget", "wget", "-q", "-T", "60", "-t", "1", "-O", "-",
               url, (char *)NULL);
        _exit(127);
    }
    return wait_for_job_writer(pid, fd, prefix_size);
}

static bool filename_ends_with_ci(const char *name, const char *suffix)
{
    size_t name_len;
    size_t suffix_len;

    if (!name || !suffix)
        return false;
    name_len = strlen(name);
    suffix_len = strlen(suffix);
    return name_len >= suffix_len &&
           strcasecmp(name + name_len - suffix_len, suffix) == 0;
}

static void replace_file_extension(const char *in, const char *extension,
                                   char *out, size_t out_size)
{
    const char *dot;
    size_t used;
    size_t remaining;

    if (!out || out_size == 0)
        return;
    out[0] = '\0';
    if (!in || !in[0]) {
        snprintf(out, out_size, "digital_factory%s", extension);
        return;
    }
    snprintf(out, out_size, "%s", in);
    dot = strrchr(out, '.');
    if (dot)
        out[dot - out] = '\0';
    used = strlen(out);
    if (used >= out_size)
        return;
    remaining = out_size - used;
    if (extension && strlen(extension) < remaining)
        snprintf(out + used, remaining, "%s", extension);
}

static int extract_ufp_member(int archive_fd, const char *member,
                              int model_fd, off_t prefix_size)
{
    char archive_path[48];
    if (g_stop)
        return -1;
    snprintf(archive_path, sizeof(archive_path), DF_FD_PATH, archive_fd);
    pid_t pid = start_job_writer(model_fd);
    if (pid == 0) {
        /* unzip reopens this seekable descriptor by path after exec. */
        if (fcntl(archive_fd, F_SETFD, 0) < 0)
            _exit(126);
        execlp("unzip", "unzip", "-p", archive_path, member, (char *)NULL);
        _exit(127);
    }
    return wait_for_job_writer(pid, model_fd, prefix_size);
}

static int extract_ufp_model_gcode(int archive_fd, int model_fd,
                                    off_t prefix_size)
{
    int rc = extract_ufp_member(archive_fd, "3D/model.gcode", model_fd,
                                prefix_size);
    if (rc == 0 || g_stop)
        return rc;
    if (ftruncate(model_fd, prefix_size) < 0 ||
        lseek(model_fd, prefix_size, SEEK_SET) < 0)
        return -1;
    return extract_ufp_member(archive_fd, "/3D/model.gcode", model_fd,
                              prefix_size);
}

static off_t write_file_metadata(int fd, const char *material_guid,
                                 const char *print_core_id)
{
    if (material_guid[0] && dprintf(fd, "; material_guid=%s\n", material_guid) < 0)
        return -1;
    if (print_core_id[0] && dprintf(fd, "; print_core_id=%s\n", print_core_id) < 0)
        return -1;
    return lseek(fd, 0, SEEK_CUR);
}

static int set_printer_name(const char *name)
{
    /* The only Wi-Fi interface is the station. Never rename or commit it. */
    static const char *const keys[] = {
        "system.@system[0].hostname", "network.wwan.hostname",
        "ultimaker.option.printer_name"
    };
    char safe[64];
    sanitize_hostname(name, safe, sizeof(safe));
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        char assignment[128];
        int n = snprintf(assignment, sizeof(assignment), "%s=%s", keys[i], safe);
        if (n < 0 || (size_t)n >= sizeof(assignment) ||
            run_argv((char *[]){"uci", "-q", "set", assignment, NULL}) < 0)
            return -1;
    }
    if (run_argv((char *[]){"uci", "-q", "commit", "system", NULL}) < 0 ||
        run_argv((char *[]){"uci", "-q", "commit", "network", NULL}) < 0 ||
        run_argv((char *[]){"uci", "-q", "commit", "ultimaker", NULL}) < 0)
        return -1;
    return sethostname(safe, strlen(safe));
}

static const char *json_array_or_empty(const char *json)
{
    if (!json)
        return "[]";
    while (*json == ' ' || *json == '\t' || *json == '\r' || *json == '\n')
        json++;
    return *json == '[' ? json : "[]";
}

static const char *df_cluster_printer_status_label(const char *status)
{
    if (!status || !status[0])
        return "unknown";
    if (strcasecmp(status, "offline") == 0)
        return "unreachable";
    if (strcasecmp(status, "paused") == 0 ||
        strcasecmp(status, "aborting") == 0)
        return "printing";
    if (strcasecmp(status, "finished") == 0)
        return "idle";
    return status;
}

static void json_escape_string(const char *src, char *out, size_t out_size)
{
    size_t n = 0;
    if (!out || out_size == 0)
        return;
    if (!src)
        src = "";
    while (*src && n + 1 < out_size) {
        unsigned char c = (unsigned char)*src++;
        if ((c == '"' || c == '\\') && n + 2 < out_size) {
            out[n++] = '\\';
            out[n++] = (char)c;
        } else if (c >= 0x20) {
            out[n++] = (char)c;
        }
    }
    out[n] = '\0';
}

static bool is_supported_print_job_action(const char *action)
{
    return strcmp(action, "abort") == 0 || strcmp(action, "remove") == 0 ||
           strcmp(action, "pause") == 0 || strcmp(action, "resume") == 0 ||
           strcmp(action, "force") == 0;
}

static const char *local_print_job_action(const char *action)
{
    return strcmp(action, "remove") == 0 ? "abort" : action;
}

static int mp_ensure(mp_buf_t *mp, size_t need)
{
    if (mp->len + need <= mp->cap)
        return 0;
    size_t cap = mp->cap ? mp->cap * 2 : 256;
    while (cap < mp->len + need)
        cap *= 2;
    uint8_t *p = realloc(mp->buf, cap);
    if (!p)
        return -1;
    mp->buf = p;
    mp->cap = cap;
    return 0;
}

static int mp_write(mp_buf_t *mp, const void *data, size_t len)
{
    if (mp_ensure(mp, len) < 0)
        return -1;
    memcpy(mp->buf + mp->len, data, len);
    mp->len += len;
    return 0;
}

static int mp_put_u8(mp_buf_t *mp, uint8_t v) { return mp_write(mp, &v, 1); }

static int mp_put_i64(mp_buf_t *mp, int64_t v)
{
    uint8_t d[9] = {0xd3, (uint8_t)(v >> 56), (uint8_t)(v >> 48),
                    (uint8_t)(v >> 40), (uint8_t)(v >> 32),
                    (uint8_t)(v >> 24), (uint8_t)(v >> 16),
                    (uint8_t)(v >> 8), (uint8_t)v};
    return mp_write(mp, d, sizeof(d));
}

static int mp_put_bool(mp_buf_t *mp, bool v)
{
    return mp_put_u8(mp, v ? 0xc3 : 0xc2);
}

static int mp_put_str(mp_buf_t *mp, const char *s)
{
    size_t len = strlen(s);
    if (len <= 31) {
        if (mp_put_u8(mp, (uint8_t)(0xa0 | len)) < 0)
            return -1;
    } else if (len <= 65535) {
        /* str16 has a raw big-endian length after its tag. */
        const uint8_t header[] = {0xda, (uint8_t)(len >> 8), (uint8_t)len};
        if (mp_write(mp, header, sizeof(header)) < 0)
            return -1;
    } else {
        return -1;
    }
    return mp_write(mp, s, len);
}

static int mp_encode_rpc_key(mp_buf_t *mp, const char *action, const char *source,
                             const char *target)
{
    if (mp_put_u8(mp, 0x84) < 0)
        return -1;
    if (mp_put_str(mp, "ts") < 0 || mp_put_i64(mp, monotonic_ms()) < 0)
        return -1;
    if (mp_put_str(mp, "action") < 0 || mp_put_str(mp, action) < 0)
        return -1;
    if (mp_put_str(mp, "source") < 0 || mp_put_str(mp, source) < 0)
        return -1;
    if (mp_put_str(mp, "target") < 0 || mp_put_str(mp, target) < 0)
        return -1;
    return 0;
}

static int mp_read_u8(mp_reader_t *r, uint8_t *out)
{
    if (r->pos >= r->len)
        return -1;
    *out = r->buf[r->pos++];
    return 0;
}

static int mp_read_bytes(mp_reader_t *r, void *out, size_t n)
{
    if (r->pos + n > r->len)
        return -1;
    memcpy(out, r->buf + r->pos, n);
    r->pos += n;
    return 0;
}

static int mp_skip_value(mp_reader_t *r);

static int mp_skip_values(mp_reader_t *r, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        if (mp_skip_value(r) < 0)
            return -1;
    }
    return 0;
}

static int mp_skip_value(mp_reader_t *r)
{
    uint8_t tag;
    if (mp_read_u8(r, &tag) < 0)
        return -1;
    if (tag <= 0x7f || tag >= 0xe0 || tag == 0xc0 || tag == 0xc2 || tag == 0xc3)
        return 0;
    if (tag >= 0xa0 && tag <= 0xbf) {
        r->pos += tag & 0x1f;
        return r->pos <= r->len ? 0 : -1;
    }
    if (tag >= 0x80 && tag <= 0x8f)
        return mp_skip_values(r, (tag & 0x0f) * 2);
    if (tag >= 0x90 && tag <= 0x9f)
        return mp_skip_values(r, tag & 0x0f);
    if (tag == 0xcc || tag == 0xd0) {
        r->pos += 1;
        return r->pos <= r->len ? 0 : -1;
    }
    if (tag == 0xcd || tag == 0xd1) {
        r->pos += 2;
        return r->pos <= r->len ? 0 : -1;
    }
    if (tag == 0xce || tag == 0xd2 || tag == 0xca) {
        r->pos += 4;
        return r->pos <= r->len ? 0 : -1;
    }
    if (tag == 0xcf || tag == 0xd3 || tag == 0xcb) {
        r->pos += 8;
        return r->pos <= r->len ? 0 : -1;
    }
    if (tag == 0xd9) {
        uint8_t l;
        if (mp_read_u8(r, &l) < 0)
            return -1;
        r->pos += l;
        return r->pos <= r->len ? 0 : -1;
    }
    if (tag == 0xda || tag == 0xdc || tag == 0xde) {
        uint8_t d[2];
        if (mp_read_bytes(r, d, 2) < 0)
            return -1;
        size_t n = ((size_t)d[0] << 8) | d[1];
        if (tag == 0xda) {
            r->pos += n;
            return r->pos <= r->len ? 0 : -1;
        }
        return mp_skip_values(r, tag == 0xde ? n * 2 : n);
    }
    return -1;
}

static int mp_read_str(mp_reader_t *r, char *out, size_t out_size)
{
    uint8_t tag;
    size_t len = 0;
    if (mp_read_u8(r, &tag) < 0)
        return -1;
    if (tag >= 0xa0 && tag <= 0xbf) {
        len = tag & 0x1f;
    } else if (tag == 0xd9) {
        uint8_t l;
        if (mp_read_u8(r, &l) < 0)
            return -1;
        len = l;
    } else if (tag == 0xda) {
        uint8_t d[2];
        if (mp_read_bytes(r, d, 2) < 0)
            return -1;
        len = ((size_t)d[0] << 8) | d[1];
    } else {
        return -1;
    }
    if (r->pos + len > r->len || out_size == 0)
        return -1;
    size_t copy = len < out_size - 1 ? len : out_size - 1;
    memcpy(out, r->buf + r->pos, copy);
    out[copy] = '\0';
    r->pos += len;
    return 0;
}

static int read_key_parts(zmq_msg_t *key_msg, char *action, size_t action_size,
                          char *source, size_t source_size,
                          char *target, size_t target_size)
{
    mp_reader_t r = {(const uint8_t *)zmq_msg_data(key_msg), zmq_msg_size(key_msg), 0};
    uint8_t tag;
    if (mp_read_u8(&r, &tag) < 0 || (tag & 0xf0) != 0x80)
        return -1;
    size_t pair_count = (size_t)(tag & 0x0f);
    for (size_t i = 0; i < pair_count; i++) {
        char name[32];
        if (mp_read_str(&r, name, sizeof(name)) < 0)
            return -1;
        if (strcmp(name, "action") == 0) {
            if (mp_read_str(&r, action, action_size) < 0)
                return -1;
        } else if (strcmp(name, "source") == 0) {
            if (mp_read_str(&r, source, source_size) < 0)
                return -1;
        } else if (strcmp(name, "target") == 0) {
            if (mp_read_str(&r, target, target_size) < 0)
                return -1;
        } else if (mp_skip_value(&r) < 0) {
            return -1;
        }
    }
    return 0;
}

static const char *df_state_name(int state)
{
    switch (state) {
    case DF_STATE_DISCONNECTED:
        return "disconnected";
    case DF_STATE_ENTER_PIN:
        return "enter_pin";
    case DF_STATE_CONNECTED:
        return "connected";
    case DF_STATE_RECONNECTING:
        return "reconnecting";
    default:
        return "unknown";
    }
}

static void write_status_file(int state, const char *pin)
{
#ifdef DENEB_IMAGE_STORAGE
    static int live_report = -1;
#endif
    static int last_state = -1;
    static char last_pin[64];
    static bool last_stat_valid = false;
    static dev_t last_dev = 0;
    static ino_t last_ino = 0;
    static struct timespec last_mtim = {0, 0};
    static off_t last_size = 0;

    const char *pin_str = pin ? pin : "";
    struct stat st;
    if (last_stat_valid && state == last_state &&
        strcmp(last_pin, pin_str) == 0 &&
        stat(DF_STATUS_FILE, &st) == 0 &&
        st.st_dev == last_dev &&
        st.st_ino == last_ino &&
        st.st_mtim.tv_sec == last_mtim.tv_sec &&
        st.st_mtim.tv_nsec == last_mtim.tv_nsec &&
        st.st_size == last_size)
        return;

#ifdef DENEB_IMAGE_STORAGE
    /* A report can outlive its writer. Hold an advisory lock on the
     * connected report only, released by a transition or process exit. */
    if (live_report >= 0) {
        close(live_report);
        live_report = -1;
    }
#endif
    FILE *fp = deneb_fopen_write(DF_STATUS_FILE, 0644);
    if (!fp) {
        last_stat_valid = false;
        return;
    }
#ifdef DENEB_IMAGE_STORAGE
    /* Lock before the report says connected. A reader that finds it
     * unlocked can then treat it as left behind by an exited connector. */
    bool locked = state != DF_STATE_CONNECTED ||
                  ((live_report = fcntl(fileno(fp), F_DUPFD_CLOEXEC, 3)) >= 0 &&
                   !flock(live_report, LOCK_EX | LOCK_NB));
#endif
    int written = pin_str[0]
        ? fprintf(fp, "state=%s pin=%s\n", df_state_name(state), pin_str)
        : fprintf(fp, "state=%s\n", df_state_name(state));
    int closed = fclose(fp);
#ifdef DENEB_IMAGE_STORAGE
    if (state == DF_STATE_CONNECTED && (written < 0 || closed || !locked)) {
        if (live_report >= 0) close(live_report);
        live_report = -1;
        last_stat_valid = false;
        return;
    }
#endif
    if (written < 0 || closed != 0) {
        last_stat_valid = false;
        return;
    }

    last_state = state;
    snprintf(last_pin, sizeof(last_pin), "%s", pin_str);
    if (stat(DF_STATUS_FILE, &st) == 0 && st.st_size == (off_t)written) {
        last_dev = st.st_dev;
        last_ino = st.st_ino;
        last_mtim = st.st_mtim;
        last_size = st.st_size;
        last_stat_valid = true;
    } else {
        last_stat_valid = false;
    }
}

static int publish_status(void *pub, int state, const char *pin)
{
    mp_buf_t key = {0};
    mp_buf_t data = {0};
    int rc = -1;

    write_status_file(state, pin);

    if (mp_put_u8(&key, 0x85) < 0 ||
        mp_put_str(&key, "ts") < 0 || mp_put_i64(&key, monotonic_ms()) < 0 ||
        mp_put_str(&key, "action") < 0 || mp_put_str(&key, "drop") < 0 ||
        mp_put_str(&key, "source") < 0 || mp_put_str(&key, SOURCE) < 0 ||
        mp_put_str(&key, "uuid4") < 0 || mp_put_str(&key, "deneb-dfsvc-status") < 0 ||
        mp_put_str(&key, "target") < 0 || mp_put_str(&key, STATUS_TARGET) < 0)
        goto out;

    if (mp_put_u8(&data, 0x84) < 0 ||
        mp_put_str(&data, "tracker") < 0 || mp_put_u8(&data, 0) < 0 ||
        mp_put_str(&data, "state") < 0 || mp_put_u8(&data, (uint8_t)state) < 0 ||
        mp_put_str(&data, "pin") < 0 || mp_put_str(&data, pin ? pin : "") < 0 ||
        mp_put_str(&data, "pin_timestamp") < 0 || mp_put_i64(&data, monotonic_ms() / 1000) < 0)
        goto out;

    if (zmq_send(pub, key.buf, key.len, ZMQ_SNDMORE) < 0 ||
        zmq_send(pub, data.buf, data.len, 0) < 0)
        goto out;
    rc = 0;
out:
    free(key.buf);
    free(data.buf);
    return rc;
}

static int parse_url(const char *url, df_url_t *out)
{
    memset(out, 0, sizeof(*out));
    const char *p = strstr(url, "://");
    if (!p)
        return -1;
    size_t scheme_len = (size_t)(p - url);
    if (scheme_len >= sizeof(out->scheme))
        return -1;
    memcpy(out->scheme, url, scheme_len);
    out->scheme[scheme_len] = '\0';
    p += 3;
    const char *path = strchr(p, '/');
    const char *host_end = path ? path : p + strlen(p);
    const char *colon = memchr(p, ':', (size_t)(host_end - p));
    size_t host_len = (size_t)((colon ? colon : host_end) - p);
    if (host_len == 0 || host_len >= sizeof(out->host))
        return -1;
    memcpy(out->host, p, host_len);
    out->host[host_len] = '\0';
    if (colon) {
        size_t port_len = (size_t)(host_end - colon - 1);
        if (port_len == 0 || port_len >= sizeof(out->port))
            return -1;
        memcpy(out->port, colon + 1, port_len);
        out->port[port_len] = '\0';
    } else {
        snprintf(out->port, sizeof(out->port), "%s",
                 strcmp(out->scheme, "wss") == 0 ? "443" : "80");
    }
    snprintf(out->path, sizeof(out->path), "%s", path ? path : "/");
    return strcmp(out->scheme, "wss") == 0 ? 0 : -1;
}

static void ws_free(ws_client_t *ws)
{
    if (!ws)
        return;
    mbedtls_ssl_close_notify(&ws->ssl);
    mbedtls_net_free(&ws->net);
    mbedtls_ssl_free(&ws->ssl);
    mbedtls_ssl_config_free(&ws->conf);
    memset(ws, 0, sizeof(*ws));
}

static int ws_write_all(ws_client_t *ws, const uint8_t *buf, size_t len)
{
    while (len > 0) {
        int n = mbedtls_ssl_write(&ws->ssl, buf, len);
        if (n <= 0)
            return -1;
        buf += n;
        len -= (size_t)n;
    }
    return 0;
}

enum { WS_READ_IDLE = 2, WS_READ_CLOSED = -2 };

static int ws_tls_send(void *context, const unsigned char *buf, size_t len)
{
    ws_client_t *ws = context;
    return mbedtls_net_send(&ws->net, buf, len);
}

static int ws_tls_receive(void *context, unsigned char *buf, size_t len, uint32_t timeout)
{
    ws_client_t *ws = context;
    if (!ws->immediate_read) {
        if (ws->read_deadline_ms) {
            int64_t remaining = ws->read_deadline_ms - monotonic_ms();
            if (remaining <= 0)
                return MBEDTLS_ERR_SSL_TIMEOUT;
            if (!timeout || remaining < timeout)
                timeout = (uint32_t)remaining;
        }
        return mbedtls_net_recv_timeout(&ws->net, buf, len, timeout);
    }

    ssize_t n = recv(ws->net.fd, buf, len, MSG_DONTWAIT);
    if (n >= 0)
        return (int)n;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
        return MBEDTLS_ERR_SSL_WANT_READ;
    return MBEDTLS_ERR_NET_RECV_FAILED;
}

/* Positive: application bytes, zero: idle, negative: closed or failed. */
static int ws_read_some(ws_client_t *ws, uint8_t *buf, size_t len, bool allow_idle)
{
    int64_t deadline = ws->read_deadline_ms;
    while (!g_stop && monotonic_ms() < deadline) {
        // TLS may process a control record and call the transport again.
        ws->immediate_read = allow_idle;
        int n = mbedtls_ssl_read(&ws->ssl, buf, len);
        ws->immediate_read = false;
        if (n > 0)
            return n;
        if (!n || n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
            return WS_READ_CLOSED;
        if (n == MBEDTLS_ERR_SSL_WANT_WRITE) {
            int64_t remaining = deadline - monotonic_ms();
            if (remaining <= 0 ||
                mbedtls_net_poll(&ws->net, MBEDTLS_NET_POLL_WRITE,
                                 (uint32_t)remaining) != MBEDTLS_NET_POLL_WRITE)
                return -1;
        } else if (n == MBEDTLS_ERR_SSL_WANT_READ ||
                   n == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) {
            if (allow_idle && !mbedtls_ssl_check_pending(&ws->ssl))
                return 0;
        } else {
            return -1;
        }
    }
    return -1;
}

static int ws_read_bytes(ws_client_t *ws, uint8_t *buf, size_t len, bool allow_idle)
{
    if (g_stop || monotonic_ms() >= ws->read_deadline_ms)
        return -1;
    size_t used = ws->upgrade_tail_len - ws->upgrade_tail_pos;
    if (used > len)
        used = len;
    if (used) {
        memcpy(buf, ws->upgrade_tail + ws->upgrade_tail_pos, used);
        ws->upgrade_tail_pos += used;
    }

    while (used < len) {
        int n = ws_read_some(ws, buf + used, len - used, allow_idle && used == 0);
        if (n <= 0)
            return n == 0 ? WS_READ_IDLE : -1;
        used += (size_t)n;
    }
    return 0;
}

static int ws_read_exact(ws_client_t *ws, uint8_t *buf, size_t len)
{
    return ws_read_bytes(ws, buf, len, false);
}

static int base64_encode(const uint8_t *input, size_t input_len,
                         char *out, size_t out_size)
{
    size_t olen = 0;
    if (mbedtls_base64_encode((unsigned char *)out, out_size, &olen,
                              input, input_len) != 0 ||
        olen >= out_size)
        return -1;
    out[olen] = '\0';
    return 0;
}

static int ws_make_key(char out[25])
{
    uint8_t nonce[16];
    if (psa_generate_random(nonce, sizeof(nonce)) != PSA_SUCCESS)
        return -1;
    return base64_encode(nonce, sizeof(nonce), out, 25);
}

static int ws_expected_accept(const char *key, char out[32])
{
    static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    char input[96];
    uint8_t digest[20];
    int n = snprintf(input, sizeof(input), "%s%s", key, guid);
    if (n <= 0 || (size_t)n >= sizeof(input))
        return -1;
    size_t digest_len;
    if (psa_hash_compute(PSA_ALG_SHA_1, (const uint8_t *)input, (size_t)n,
                         digest, sizeof(digest), &digest_len) != PSA_SUCCESS)
        return -1;
    return base64_encode(digest, digest_len, out, 32);
}

static bool header_value_matches(const char *headers, const char *name,
                                 const char *expected)
{
    size_t name_len = strlen(name);
    const char *line = headers;
    while (*line) {
        const char *next = strstr(line, "\r\n");
        size_t len = next ? (size_t)(next - line) : strlen(line);
        if (len > name_len && line[name_len] == ':' &&
            strncasecmp(line, name, name_len) == 0) {
            const char *value = line + name_len + 1;
            size_t value_len = len - name_len - 1;
            while (value_len > 0 && (*value == ' ' || *value == '\t')) {
                value++;
                value_len--;
            }
            while (value_len > 0 &&
                   (value[value_len - 1] == ' ' || value[value_len - 1] == '\t'))
                value_len--;
            return strlen(expected) == value_len &&
                   strncmp(value, expected, value_len) == 0;
        }
        if (!next)
            break;
        line = next + 2;
    }
    return false;
}

static int ws_send_control(ws_client_t *ws, uint8_t opcode,
                           const uint8_t *payload, size_t len)
{
    uint8_t hdr[14];
    size_t h = 0;
    uint8_t mask[4];
    if (len > 125)
        return -1;
    if (psa_generate_random(mask, sizeof(mask)) != PSA_SUCCESS)
        return -1;
    hdr[h++] = (uint8_t)(0x80 | (opcode & 0x0f));
    hdr[h++] = (uint8_t)(0x80 | len);
    memcpy(hdr + h, mask, 4);
    h += 4;
    if (ws_write_all(ws, hdr, h) < 0)
        return -1;
    if (len == 0)
        return 0;
    uint8_t buf[125];
    for (size_t i = 0; i < len; i++)
        buf[i] = payload[i] ^ mask[i % 4];
    return ws_write_all(ws, buf, len);
}

static void ws_send_close(ws_client_t *ws)
{
    if (!ws || !ws->connected)
        return;
    (void)ws_send_control(ws, 0x8, NULL, 0);
}

static int tls_connect(ws_client_t *ws, const df_url_t *url, const char *ca_directory)
{
    mbedtls_x509_crt ca;
    memset(ws, 0, sizeof(*ws));
    mbedtls_net_init(&ws->net);
    mbedtls_ssl_init(&ws->ssl);
    mbedtls_ssl_config_init(&ws->conf);
    mbedtls_x509_crt_init(&ca);

    if (psa_crypto_init() != PSA_SUCCESS)
        return -1;
    /* Establish TCP before loading CA certificates so offline retries avoid
     * parsing the entire certificate directory. */
    if (mbedtls_net_connect(&ws->net, url->host, url->port, MBEDTLS_NET_PROTO_TCP) != 0)
        return -1;
#ifdef DENEB_RELEASE_CHECK
    if (!ca_directory) {
        if (mbedtls_x509_crt_parse_file(&ca, "/etc/ssl/certs/ca-certificates.crt") < 0)
            goto fail_ca;
    } else
#endif
        (void)mbedtls_x509_crt_parse_path(&ca, ca_directory);
    if (mbedtls_ssl_config_defaults(&ws->conf, MBEDTLS_SSL_IS_CLIENT,
                                    MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT) != 0)
        goto fail_ca;
    mbedtls_ssl_conf_authmode(&ws->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&ws->conf, &ca, NULL);
    mbedtls_ssl_conf_read_timeout(&ws->conf, DF_WS_PING_TIMEOUT_MS);
    if (mbedtls_ssl_setup(&ws->ssl, &ws->conf) != 0)
        goto fail_ca;
    if (mbedtls_ssl_set_hostname(&ws->ssl, url->host) != 0)
        goto fail_ca;
    mbedtls_ssl_set_bio(&ws->ssl, ws, ws_tls_send, NULL, ws_tls_receive);
    int rc;
    while ((rc = mbedtls_ssl_handshake(&ws->ssl)) != 0) {
        if (rc != MBEDTLS_ERR_SSL_WANT_READ && rc != MBEDTLS_ERR_SSL_WANT_WRITE)
            goto fail_ca;
    }
    if (mbedtls_ssl_get_verify_result(&ws->ssl) != 0)
        goto fail_ca;
    /* Mbed TLS only inspects conf.ca_chain during handshake verification;
     * release the parsed CA store immediately to reclaim ~0.5-1.2 MiB heap. */
    mbedtls_ssl_conf_ca_chain(&ws->conf, NULL, NULL);
    mbedtls_x509_crt_free(&ca);
    return 0;

fail_ca:
    mbedtls_ssl_conf_ca_chain(&ws->conf, NULL, NULL);
    mbedtls_x509_crt_free(&ca);
    return -1;
}

#ifdef DENEB_RELEASE_CHECK
/* Independent of connector startup. The caller imposes a hard wall-clock
 * bound covering name resolution, TCP, TLS, and this single request. */
static int release_command(int argc, char **argv)
{
    if (argc != 2 || strcmp(argv[1], "--check-release"))
        return 1;
    static const df_url_t url = {.host = "deneb3d.dev", .port = "443"};
    static const char request[] =
        "GET /firmware/stable.txt HTTP/1.0\r\nHost: deneb3d.dev\r\n"
        "Accept-Encoding: identity\r\nConnection: close\r\n\r\n";
    ws_client_t client;
    int result = 1;
    if (tls_connect(&client, &url, NULL) ||
        ws_write_all(&client, (const uint8_t *)request, sizeof(request) - 1))
        goto done;
    char response[RELEASE_HEADER_LIMIT + RELEASE_BODY_LIMIT + 1];
    char output[RELEASE_BODY_LIMIT + 4];
    client.read_deadline_ms = monotonic_ms() + 5000;
    size_t used = 0;
    while (used < sizeof(response)) {
        int n = ws_read_some(&client, (uint8_t *)response + used,
                             sizeof(response) - used, false);
        if (n == WS_READ_CLOSED) {
            int size = release_response(response, used, output);
            if (size > 0 && write(STDOUT_FILENO, output, (size_t)size) == size)
                result = 0;
            break;
        }
        if (n <= 0)
            break;
        used += (size_t)n;
    }
done:
    ws_free(&client);
    return result;
}
#endif

static int ws_connect(ws_client_t *ws, const df_url_t *url, const char *ca_directory)
{
    if (tls_connect(ws, url, ca_directory))
        return -1;
    char key[25];
    char expected_accept[32];
    if (ws_make_key(key) < 0 || ws_expected_accept(key, expected_accept) < 0)
        return -1;
    char req[768];
    int n = snprintf(req, sizeof(req),
                     "GET %s HTTP/1.1\r\n"
                     "Host: %s\r\n"
                     "Upgrade: websocket\r\n"
                     "Connection: Upgrade\r\n"
                     "Sec-WebSocket-Key: %s\r\n"
                     "Sec-WebSocket-Version: 13\r\n"
                     "\r\n",
                     url->path, url->host, key);
    if (n <= 0 || (size_t)n >= sizeof(req) ||
        ws_write_all(ws, (const uint8_t *)req, (size_t)n) < 0)
        return -1;

    char resp[1024];
    size_t used = 0;
    char *end = NULL;
    ws->read_deadline_ms = monotonic_ms() + DF_WS_PING_TIMEOUT_MS;
    while (used + 1 < sizeof(resp)) {
        size_t available = sizeof(resp) - used - 1;
        size_t chunk = available < DF_WS_UPGRADE_CHUNK ? available : DF_WS_UPGRADE_CHUNK;
        n = ws_read_some(ws, (uint8_t *)resp + used, chunk, false);
        if (n < 0)
            return -1;
        size_t scan_start = used > 3 ? used - 3 : 0;
        used += (size_t)n;
        resp[used] = '\0';
        end = strstr(resp + scan_start, "\r\n\r\n");
        if (end)
            break;
    }
    if (!end)
        return -1;

    end += 4;
    size_t header_len = (size_t)(end - resp);
    if (!ws_upgrade_header_is_text(resp, header_len))
        return -1;
    ws->upgrade_tail_len = used - header_len;
    memcpy(ws->upgrade_tail, end, ws->upgrade_tail_len);
    *end = '\0';
    if (!strstr(resp, " 101 ") ||
        !header_value_matches(resp, "Sec-WebSocket-Accept", expected_accept))
        return -1;
    ws->connected = true;
    return 0;
}

static int ws_wait_readable(ws_client_t *ws, uint32_t timeout_ms)
{
    if (ws->upgrade_tail_pos < ws->upgrade_tail_len ||
        mbedtls_ssl_check_pending(&ws->ssl))
        return 1;

    int rc = mbedtls_net_poll(&ws->net, MBEDTLS_NET_POLL_READ, timeout_ms);
    if (rc < 0)
        return -1;
    return (rc & MBEDTLS_NET_POLL_READ) ? 1 : 0;
}

static int ws_send_text(ws_client_t *ws, const char *text)
{
    size_t len = strlen(text);
    uint8_t hdr[14];
    size_t h = 0;
    hdr[h++] = 0x81;
    if (len < 126) {
        hdr[h++] = 0x80 | (uint8_t)len;
    } else if (len <= 65535) {
        hdr[h++] = 0x80 | 126;
        hdr[h++] = (uint8_t)(len >> 8);
        hdr[h++] = (uint8_t)len;
    } else {
        return -1;
    }
    uint8_t mask[4];
    if (psa_generate_random(mask, sizeof(mask)) != PSA_SUCCESS)
        return -1;
    memcpy(hdr + h, mask, 4);
    h += 4;
    if (ws_write_all(ws, hdr, h) < 0)
        return -1;
    uint8_t payload[1024];
    for (size_t offset = 0; offset < len;) {
        size_t count = len - offset < sizeof(payload) ? len - offset : sizeof(payload);
        for (size_t i = 0; i < count; i++)
            payload[i] = ((const uint8_t *)text)[offset + i] ^ mask[(offset + i) % sizeof(mask)];
        if (ws_write_all(ws, payload, count) < 0)
            return -1;
        offset += count;
    }
    return 0;
}

static int ws_read_text(ws_client_t *ws, char *buf, size_t buf_size)
{
    size_t used = 0;
    bool in_text = false;

    while (true) {
        uint8_t h[2];
        int rc = ws_read_bytes(ws, h, sizeof(h), !in_text);
        if (rc != 0)
            return rc;
        bool fin = (h[0] & 0x80) != 0;
        int opcode = h[0] & 0x0f;
        bool masked = (h[1] & 0x80) != 0;
        size_t len = h[1] & 0x7f;
        if (len == 126) {
            uint8_t x[2];
            if (ws_read_exact(ws, x, 2) < 0)
                return -1;
            len = ((size_t)x[0] << 8) | x[1];
        } else if (len == 127) {
            return -1;
        }

        uint8_t mask[4] = {0};
        if (masked && ws_read_exact(ws, mask, 4) < 0)
            return -1;

        if (opcode == 0x8) {
            uint8_t control[125];
            unsigned int close_code = 0;
            char reason[96] = "";
            if (len > sizeof(control))
                return -1;
            if (ws_read_exact(ws, control, len) < 0)
                return -1;
            if (masked) {
                for (size_t i = 0; i < len; i++)
                    control[i] ^= mask[i % 4];
            }
            if (len >= 2) {
                close_code = ((unsigned int)control[0] << 8) | control[1];
                size_t reason_len = len - 2;
                if (reason_len >= sizeof(reason))
                    reason_len = sizeof(reason) - 1;
                memcpy(reason, control + 2, reason_len);
                reason[reason_len] = '\0';
            }
            logf_line("warn", "Digital Factory websocket close frame code=%u reason=%s",
                      close_code, reason[0] ? reason : "-");
            return -1;
        }

        if (opcode == 0x9 || opcode == 0x0a) {
            uint8_t control[125];
            if (len > sizeof(control))
                return -1;
            if (ws_read_exact(ws, control, len) < 0)
                return -1;
            if (masked) {
                for (size_t i = 0; i < len; i++)
                    control[i] ^= mask[i % 4];
            }
            if (opcode == 0x9)
                (void)ws_send_control(ws, 0x0a, control, len);
            if (!in_text)
                return 1;
            continue;
        }

        if (opcode != 0x1 && opcode != 0x0) {
            uint8_t discard[256];
            while (len > 0) {
                size_t chunk = len < sizeof(discard) ? len : sizeof(discard);
                if (ws_read_exact(ws, discard, chunk) < 0)
                    return -1;
                len -= chunk;
            }
            if (!in_text)
                return 1;
            continue;
        }

        if (opcode == 0x1) {
            used = 0;
            in_text = true;
        } else if (!in_text) {
            return -1;
        }

        if (used + len + 1 > buf_size)
            return -1;
        if (ws_read_exact(ws, (uint8_t *)buf + used, len) < 0)
            return -1;
        if (masked) {
            for (size_t i = 0; i < len; i++)
                buf[used + i] = (char)(((uint8_t)buf[used + i]) ^ mask[i % 4]);
        }
        used += len;
        if (fin) {
            buf[used] = '\0';
            return 0;
        }
    }
}

static int json_hex_digit(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static const char *json_str_value(const char *json, const char *key,
                                  char *out, size_t out_size)
{
    char needle[64];
    int truncated = 0;

    if (!json || !key || !out || out_size == 0)
        return NULL;
    out[0] = '\0';
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    const char *p = strstr(json, needle);
    if (!p)
        return NULL;
    p = strchr(p + strlen(needle), ':');
    if (!p)
        return NULL;
    p++;
    while (*p == ' ' || *p == '\t')
        p++;
    if (*p != '"')
        return NULL;
    p++;
    size_t i = 0;
    while (*p && *p != '"') {
        char c = *p++;

        if (c == '\\' && *p) {
            c = *p++;
            switch (c) {
            case '"':
            case '\\':
            case '/':
                break;
            case 'b':
                c = '\b';
                break;
            case 'f':
                c = '\f';
                break;
            case 'n':
                c = '\n';
                break;
            case 'r':
                c = '\r';
                break;
            case 't':
                c = '\t';
                break;
            case 'u': {
                int h0 = json_hex_digit(p[0]);
                int h1 = json_hex_digit(p[1]);
                int h2 = json_hex_digit(p[2]);
                int h3 = json_hex_digit(p[3]);
                if (h0 >= 0 && h1 >= 0 && h2 >= 0 && h3 >= 0) {
                    unsigned code = (unsigned)((h0 << 12) | (h1 << 8) |
                                               (h2 << 4) | h3);
                    p += 4;
                    c = code <= 0x7f ? (char)code : '?';
                }
                break;
            }
            default:
                break;
            }
        }

        if (i + 1 < out_size) {
            out[i++] = c;
        } else {
            truncated = 1;
        }
    }
    out[i] = '\0';
    return truncated ? NULL : out;
}

static const char *json_top_level_str_value(const char *json, const char *key,
                                            char *out, size_t out_size)
{
    char needle[64];
    int depth = 0;
    bool in_string = false;
    bool escape = false;

    if (!json || !key || !out || out_size == 0)
        return NULL;
    out[0] = '\0';
    snprintf(needle, sizeof(needle), "\"%s\"", key);

    for (const char *p = json; *p; p++) {
        if (in_string) {
            if (escape) {
                escape = false;
            } else if (*p == '\\') {
                escape = true;
            } else if (*p == '"') {
                in_string = false;
            }
            continue;
        }

        if (*p == '"') {
            if (depth == 1 && strncmp(p, needle, strlen(needle)) == 0) {
                const char *q = p + strlen(needle);
                while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n')
                    q++;
                if (*q != ':')
                    continue;
                q++;
                while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n')
                    q++;
                if (*q != '"')
                    return NULL;
                q++;
                size_t i = 0;
                while (*q && *q != '"' && i + 1 < out_size) {
                    if (*q == '\\' && q[1])
                        q++;
                    out[i++] = *q++;
                }
                out[i] = '\0';
                return out;
            }
            in_string = true;
        } else if (*p == '{') {
            depth++;
        } else if (*p == '}') {
            if (depth > 0)
                depth--;
        }
    }
    return NULL;
}

static bool json_has_top_level_key(const char *json, const char *key)
{
    char needle[64];
    int depth = 0;
    bool in_string = false;
    bool escape = false;

    if (!json || !key)
        return false;
    snprintf(needle, sizeof(needle), "\"%s\"", key);

    for (const char *p = json; *p; p++) {
        if (in_string) {
            if (escape) {
                escape = false;
            } else if (*p == '\\') {
                escape = true;
            } else if (*p == '"') {
                in_string = false;
            }
            continue;
        }

        if (*p == '"') {
            if (depth == 1 && strncmp(p, needle, strlen(needle)) == 0) {
                const char *q = p + strlen(needle);
                while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n')
                    q++;
                if (*q == ':')
                    return true;
            }
            in_string = true;
        } else if (*p == '{') {
            depth++;
        } else if (*p == '}') {
            if (depth > 0)
                depth--;
        }
    }
    return false;
}

static void json_collect_payload_keys(const char *json, char *out, size_t out_size)
{
    const char *payload;
    const char *p;
    int depth = 0;
    bool in_string = false;
    bool escape = false;
    bool expect_key = false;
    size_t used = 0;

    if (!out || out_size == 0)
        return;
    out[0] = '\0';
    if (!json)
        return;
    payload = strstr(json, "\"payload\"");
    if (!payload)
        return;
    payload = strchr(payload, ':');
    if (!payload)
        return;
    payload++;
    while (*payload == ' ' || *payload == '\t' || *payload == '\r' || *payload == '\n')
        payload++;
    if (*payload != '{')
        return;

    for (p = payload; *p; p++) {
        if (in_string) {
            if (escape) {
                escape = false;
            } else if (*p == '\\') {
                escape = true;
            } else if (*p == '"') {
                in_string = false;
            }
            continue;
        }
        if (*p == '{') {
            depth++;
            expect_key = depth == 1;
            continue;
        }
        if (*p == '}') {
            if (depth > 0)
                depth--;
            if (depth == 0)
                break;
            continue;
        }
        if (*p == ',') {
            expect_key = depth == 1;
            continue;
        }
        if (depth == 1 && expect_key && *p == '"') {
            char key[48];
            size_t k = 0;
            const char *q = p + 1;
            while (*q && *q != '"' && k + 1 < sizeof(key)) {
                if (*q == '\\' && q[1])
                    q++;
                key[k++] = *q++;
            }
            key[k] = '\0';
            if (key[0] && used < out_size) {
                size_t key_len = strlen(key);
                size_t separator_len = used ? 1U : 0U;
                size_t available = out_size - used - 1U;

                if (separator_len <= available &&
                    key_len <= available - separator_len) {
                    if (separator_len)
                        out[used++] = ',';
                    memcpy(out + used, key, key_len);
                    used += key_len;
                    out[used] = '\0';
                }
            }
            expect_key = false;
        } else if (*p == '"') {
            in_string = true;
        }
    }
}

static void log_protocol_message(const char *direction, const char *json)
{
    char type[64] = "";
    char keys[256] = "";
    bool has_payload;

    if (!json)
        return;
    json_top_level_str_value(json, "type", type, sizeof(type));
    has_payload = json_has_top_level_key(json, "payload");
    if (has_payload)
        json_collect_payload_keys(json, keys, sizeof(keys));
    logf_line("info",
              "Digital Factory protocol %s type=%s len=%u payload=%d payload_keys=%s",
              direction ? direction : "?",
              type[0] ? type : "?",
              (unsigned)strlen(json),
              has_payload ? 1 : 0,
              keys[0] ? keys : "-");
}

#ifndef DENEB_IMAGE_STORAGE
/* Only the stock coordinator consumes these requests and opens the
 * firmware update screen. A local publish alone cannot start an update. */
static bool json_bool_value(const char *json, const char *key, bool *out)
{
    char needle[64];
    const char *p;

    if (!json || !key || !out)
        return false;
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    p = strstr(json, needle);
    if (!p)
        return false;
    p = strchr(p + strlen(needle), ':');
    if (!p)
        return false;
    p++;
    while (*p == ' ' || *p == '\t')
        p++;
    if (strncmp(p, "true", 4) == 0) {
        *out = true;
        return true;
    }
    if (strncmp(p, "false", 5) == 0) {
        *out = false;
        return true;
    }
    return false;
}

static int publish_update_firmware_request(void *pub, const char *msg)
{
    static unsigned int update_trackcount = 0;
    mp_buf_t key = {0};
    mp_buf_t data = {0};
    char target[96];
    char cluster_printer_id[96] = "";
    char action_id[96] = "";
    bool schedule_update = false;
    bool has_action_id;
    int rc = -1;

    if (!json_str_value(msg, "cluster_printer_id", cluster_printer_id,
                        sizeof(cluster_printer_id)) ||
        !json_bool_value(msg, "schedule_update", &schedule_update))
        goto out;
    has_action_id = json_str_value(msg, "action_id", action_id,
                                   sizeof(action_id)) &&
                    df_is_guid(action_id);
    update_trackcount++;
    snprintf(target, sizeof(target), "%s@execute|D%u",
             DF_HANDLING_SERVICE, update_trackcount);

    if (mp_encode_rpc_key(&key, "rpc-request", "connector", target) < 0)
        goto out;
    if (mp_put_u8(&data, 0x84) < 0 ||
        mp_put_str(&data, "tracker") < 0 || mp_put_u8(&data, 0) < 0 ||
        mp_put_str(&data, "instruction") < 0 ||
        mp_put_u8(&data, DF_INSTR_UPDATE_FIRMWARE) < 0 ||
        mp_put_str(&data, "data") < 0 ||
        mp_put_u8(&data, (uint8_t)(has_action_id ? 0x84 : 0x83)) < 0)
        goto out;
    if (has_action_id &&
        (mp_put_str(&data, "action_id") < 0 ||
         mp_put_str(&data, action_id) < 0))
        goto out;
    if (mp_put_str(&data, "action") < 0 ||
        mp_put_str(&data, "update_firmware") < 0 ||
        mp_put_str(&data, "cluster_printer_id") < 0 ||
        mp_put_str(&data, cluster_printer_id) < 0 ||
        mp_put_str(&data, "action_details") < 0 ||
        mp_put_u8(&data, 0x82) < 0 ||
        mp_put_str(&data, "type") < 0 ||
        mp_put_str(&data, "update_firmware") < 0 ||
        mp_put_str(&data, "value") < 0 ||
        mp_put_u8(&data, 0x81) < 0 ||
        mp_put_str(&data, "schedule_update") < 0 ||
        mp_put_bool(&data, schedule_update) < 0 ||
        mp_put_str(&data, "__class__") < 0 ||
        mp_put_str(&data, "DigitalFactoryRequest") < 0)
        goto out;

    if (zmq_send(pub, key.buf, key.len, ZMQ_SNDMORE) < 0 ||
        zmq_send(pub, data.buf, data.len, 0) < 0)
        goto out;
    rc = 0;

out:
    free(key.buf);
    free(data.buf);
    return rc;
}
#endif

static void build_connection_request(char *out, size_t out_size)
{
    char host_guid[64], host_name[64], version[32], ip[64], cluster_id[128];
    char safe_host_guid[128], safe_host_name[128], safe_version[64], safe_ip[128];
    char safe_cluster_id[256];
    char cluster_json[288];
    read_host_guid(host_guid, sizeof(host_guid));
    uci_get("system.@system[0].hostname", "Ultimaker", host_name, sizeof(host_name));
    if (strlen(host_name) < 3)
        snprintf(host_name, sizeof(host_name), "Ultimaker");
    uci_get("ultimaker.version.nr", DENEB_VERSION, version, sizeof(version));
    uci_get("ultimaker.option.cluster_id", "", cluster_id, sizeof(cluster_id));
    if (run_read_line("ip -4 addr show | awk '/inet / && $2 !~ /^127/ { sub(\"/.*\", \"\", $2); print $2; exit }'",
                      ip, sizeof(ip)) < 0)
        snprintf(ip, sizeof(ip), "127.0.0.1");
    if (ip[0] == '\0')
        snprintf(ip, sizeof(ip), "127.0.0.1");
    json_escape_string(host_guid, safe_host_guid, sizeof(safe_host_guid));
    json_escape_string(host_name, safe_host_name, sizeof(safe_host_name));
    json_escape_string(version, safe_version, sizeof(safe_version));
    json_escape_string(ip, safe_ip, sizeof(safe_ip));
    json_escape_string(cluster_id, safe_cluster_id, sizeof(safe_cluster_id));
    if (cluster_id[0])
        snprintf(cluster_json, sizeof(cluster_json),
                 "\"cluster_id\":\"%s\",", safe_cluster_id);
    else
        cluster_json[0] = '\0';
    snprintf(out, out_size,
             "{\"payload\":{\"capabilities\":[\"cluster_account_status\",\"connect_with_cluster_id\",\"status\",\"rename\","
#ifndef DENEB_IMAGE_STORAGE
             "\"update_firmware\","
#endif
             "\"printer_faults\",\"print_job_action\","
             "\"print_job_action_response\"],%s\"host_guid\":\"%s\","
             "\"host_internal_ip\":\"%s\",\"host_name\":\"%s\",\"host_version\":\"%s\"},"
             "\"type\":\"connection_request\"}",
             cluster_json, safe_host_guid, safe_ip, safe_host_name, safe_version);
}

static bool build_local_status_response(char *out, size_t out_size)
{
    static const char prefix[] = "{\"payload\":{\"print_jobs\":";
    static const char separator[] = ",\"printers\":";
    static const char suffix[] = ",\"recently_completed\":[]},\"type\":\"status_response\"}";
    const size_t overhead = sizeof(prefix) + sizeof(separator) + sizeof(suffix) - 3;

    if (out_size <= overhead ||
        local_api_request("GET", "/cluster-api/v1/printers", NULL,
                          out, out_size < 4096 ? out_size : 4096) != 200)
        return false;

    const char *printers = json_array_or_empty(out);
    size_t printers_size = strlen(printers);
    if (printers_size >= out_size - overhead)
        return false;

    /* Keep the printer array at the end while receiving jobs into the front. */
    char *saved_printers = out + out_size - printers_size;
    memmove(saved_printers, printers, printers_size);
    char *jobs_body = out + sizeof(prefix) - 1;
    size_t jobs_capacity = out_size - overhead - printers_size;
    if (local_api_request("GET", "/cluster-api/v1/print_jobs", NULL,
                          jobs_body, jobs_capacity < 8192 ? jobs_capacity : 8192) != 200)
        return false;

    const char *jobs = json_array_or_empty(jobs_body);
    size_t jobs_size = strlen(jobs);
    if (jobs_size >= jobs_capacity)
        return false;

    memcpy(out, prefix, sizeof(prefix) - 1);
    memmove(jobs_body, jobs, jobs_size);
    char *cursor = jobs_body + jobs_size;
    memcpy(cursor, separator, sizeof(separator) - 1);
    cursor += sizeof(separator) - 1;
    memmove(cursor, saved_printers, printers_size);
    memcpy(cursor + printers_size, suffix, sizeof(suffix));
    return true;
}

static DF_NOINLINE bool build_status_response(char *out, size_t out_size)
{
    if (build_local_status_response(out, out_size))
        return true;

    char host_guid[64], host_name[64], friendly_name[64], version[32], latest_version[32], update_status[32], material[48], nozzle_id[32], ip[64], status[64];
    char safe_host_guid[128], safe_host_name[128], safe_friendly_name[128], safe_version[64], safe_ip[128];
    char safe_latest_version[64], safe_update_status[64];
    char safe_material[96], safe_nozzle[64], safe_status[96];
    deneb_material_record_t record;
    char material_guid_json[128];
    read_host_guid(host_guid, sizeof(host_guid));
    uci_get("system.@system[0].hostname", "Ultimaker", host_name, sizeof(host_name));
    if (strlen(host_name) < 3)
        snprintf(host_name, sizeof(host_name), "Ultimaker");
    uci_get("ultimaker.option.printer_name", host_name, friendly_name, sizeof(friendly_name));
    uci_get("ultimaker.version.nr", DENEB_VERSION, version, sizeof(version));
    uci_get("ultimaker.version.latest", " ", latest_version,
            sizeof(latest_version));
    if (strcmp(latest_version, " ") != 0 &&
        strcmp(latest_version, version) != 0)
        snprintf(update_status, sizeof(update_status), "update_available");
    else
        snprintf(update_status, sizeof(update_status), "up_to_date");
    deneb_print_profile_read_loaded_cluster_material_guid(material, sizeof(material));
    deneb_print_profile_read_loaded_nozzle_id(nozzle_id, sizeof(nozzle_id));
    deneb_print_profile_material_details(material, &record);
    if (run_read_line("ip -4 addr show | awk '/inet / && $2 !~ /^127/ { sub(\"/.*\", \"\", $2); print $2; exit }'",
                      ip, sizeof(ip)) < 0)
        snprintf(ip, sizeof(ip), "127.0.0.1");
    if (ip[0] == '\0')
        snprintf(ip, sizeof(ip), "127.0.0.1");
    if (!read_printer_status(status, sizeof(status)))
        snprintf(status, sizeof(status), "unreachable");
    {
        const char *mapped_status = df_cluster_printer_status_label(status);
        if (mapped_status != status)
            snprintf(status, sizeof(status), "%s", mapped_status);
    }
    json_escape_string(host_guid, safe_host_guid, sizeof(safe_host_guid));
    json_escape_string(host_name, safe_host_name, sizeof(safe_host_name));
    json_escape_string(friendly_name, safe_friendly_name, sizeof(safe_friendly_name));
    json_escape_string(version, safe_version, sizeof(safe_version));
    json_escape_string(latest_version, safe_latest_version,
                       sizeof(safe_latest_version));
    json_escape_string(update_status, safe_update_status,
                       sizeof(safe_update_status));
    json_escape_string(ip, safe_ip, sizeof(safe_ip));
    json_escape_string(material, safe_material, sizeof(safe_material));
    json_escape_string(nozzle_id, safe_nozzle, sizeof(safe_nozzle));
    json_escape_string(status, safe_status, sizeof(safe_status));
    if (safe_material[0])
        snprintf(material_guid_json, sizeof(material_guid_json),
                 "\"guid\":\"%s\",", safe_material);
    else
        material_guid_json[0] = '\0';
    int n = snprintf(out, out_size,
             "{\"payload\":{\"print_jobs\":[],\"printers\":[{\"build_plate\":{\"type\":\"glass\"},"
             "\"configuration\":[{\"extruder_index\":0,\"material\":{\"brand\":\"%s\","
             "\"color\":\"%s\",%s\"material\":\"%s\"},"
             "\"print_core_id\":\"%s\"}],\"enabled\":true,"
             "\"faults\":[],\"firmware_update_status\":\"%s\","
             "\"firmware_version\":\"%s\",\"friendly_name\":\"%s\","
             "\"ip_address\":\"%s\",\"latest_available_firmware\":\"%s\","
             "\"machine_variant\":\"Ultimaker 2+ Connect\",\"status\":\"%s\","
             "\"unique_name\":\"%s\",\"uuid\":\"%s\"}],\"recently_completed\":[]},"
             "\"type\":\"status_response\"}",
             record.brand, record.color, material_guid_json, record.type, safe_nozzle,
             safe_update_status,
             safe_version, safe_friendly_name, safe_ip, safe_latest_version,
             safe_status,
             safe_host_name, safe_host_guid);
    return n >= 0 && (size_t)n < out_size;
}

static void handle_print_job_action_request(ws_client_t *ws, const char *msg)
{
    char cluster_job_id[96] = "";
    char action_id[96] = "";
    char action[32] = "";
    char safe_cluster_job_id[192];
    char safe_action_id[192];
    char body[64];
    char api_body[512];
    const char *status = "failed";

    json_str_value(msg, "cluster_job_id", cluster_job_id, sizeof(cluster_job_id));
    json_str_value(msg, "action_id", action_id, sizeof(action_id));
    if (action_id[0] && !df_is_guid(action_id))
        action_id[0] = '\0';
    json_str_value(msg, "action", action, sizeof(action));
    json_escape_string(cluster_job_id, safe_cluster_job_id,
                       sizeof(safe_cluster_job_id));
    json_escape_string(action_id, safe_action_id, sizeof(safe_action_id));

    if (is_supported_print_job_action(action) && df_is_guid(cluster_job_id)) {
        char path[96];
        snprintf(path, sizeof(path), "/cluster-api/v1/print_jobs/%.36s/action", cluster_job_id);
        snprintf(body, sizeof(body), "%s", local_print_job_action(action));
        int code = local_api_request("PUT", path,
                                     body, api_body, sizeof(api_body));
        /* The cluster API also returns 200 for accepted actions whose
         * cleanup failed. Only its explicit confirmation means success.
         * The bridge has a binary result and must never resend a warning. */
        if (code == 200 && strcmp(api_body, "{\"message\":\"OK\"}") == 0)
            status = "success";
        else if (code >= 200 && code < 300)
            fprintf(stderr, "deneb-dfsvc: unconfirmed job action, check status and do not retry\n");
    }

    if (action_id[0]) {
        snprintf(api_body, sizeof(api_body),
                 "{\"payload\":{\"cluster_job_id\":\"%s\",\"action_id\":\"%s\","
                 "\"status\":\"%s\"},\"type\":\"print_job_action_response\"}",
                 safe_cluster_job_id, safe_action_id, status);
    } else {
        snprintf(api_body, sizeof(api_body),
                 "{\"payload\":{\"cluster_job_id\":\"%s\",\"status\":\"%s\"},"
                 "\"type\":\"print_job_action_response\"}",
                 safe_cluster_job_id, status);
    }
    log_protocol_message("send", api_body);
    (void)ws_send_text(ws, api_body);
}

/* Only the connector holding the publisher port writes here. Use a fresh
 * inode per transition. Its lock proves liveness even after an abrupt exit. */
static void report_transfer(deneb_df_transfer_t state)
{
#ifdef DENEB_IMAGE_STORAGE
    static int live = -1;
    if (live >= 0) {
        close(live);
        live = -1;
    }
    unlink(DENEB_DF_TRANSFER_FILE);
    struct timespec now;
    if (g_stop || state == DENEB_DF_TRANSFER_NONE || clock_gettime(CLOCK_MONOTONIC, &now))
        return;

    deneb_df_transfer_record_t record = {state, (uint32_t)now.tv_sec};
    int fd = open(DENEB_DF_TRANSFER_FILE,
                  O_WRONLY | O_CREAT | O_EXCL | O_NONBLOCK | O_CLOEXEC, 0600);
    if (fd < 0) return;
    if (!flock(fd, LOCK_EX | LOCK_NB) && write(fd, &record, sizeof(record)) == sizeof(record))
        live = fd;
    else
        close(fd);
#else
    (void)state;
#endif
}

static DF_NOINLINE void handle_print_request(ws_client_t *ws, const char *msg)
{
    char job_id[96] = "";
    char job_instance_uuid[96] = "";
    char job_name[JOB_NAME_SIZE] = "";
    char download_url[4096] = "";
    char material_guid[96] = "";
    char print_core_id[32] = "";
    char file_name[JOB_NAME_SIZE];
    char upload_name[JOB_NAME_SIZE];
    char model_path[48];
    char api_body[1024] = "";
    char response[512];
    char safe_job_id[192];
    char validation_error[256] = "";
    const char *status = "failed";
    const char *reason = "unknown";
    int code = -1;
    int download_rc = -1;
    int extract_rc = 0;
    int archive_fd = -1;
    int model_fd = -1;
    bool has_job_name = false;
    bool has_download_url = false;

    json_str_value(msg, "job_id", job_id, sizeof(job_id));
    json_str_value(msg, "job_instance_uuid", job_instance_uuid,
                   sizeof(job_instance_uuid));
    has_job_name = json_str_value(msg, "job_name", job_name, sizeof(job_name)) != NULL;
    has_download_url = json_str_value(msg, "download_url", download_url,
                                      sizeof(download_url)) != NULL;
    json_str_value(msg, "guid", material_guid, sizeof(material_guid));
    if (!df_is_guid(material_guid))
        material_guid[0] = '\0';
    json_str_value(msg, "print_core_id", print_core_id, sizeof(print_core_id));

    sanitize_filename(job_name, file_name, sizeof(file_name));
    snprintf(upload_name, sizeof(upload_name), "%s", file_name);

    if (!df_printer_is_idle()) {
        reason = "printer_not_idle";
    } else if (!job_id[0]) {
        reason = "missing_job_id";
    } else if (!has_job_name || !job_name[0]) {
        reason = job_name[0] ? "job_name_too_long" : "missing_job_name";
    } else if (!job_instance_uuid[0]) {
        reason = "missing_job_instance_uuid";
    } else if (!df_is_guid(job_instance_uuid)) {
        reason = "invalid_job_instance_uuid";
    } else if (!has_download_url || !download_url[0]) {
        reason = download_url[0] ? "download_url_too_long" :
                                   "missing_download_url";
    } else {
        bool is_ufp = filename_ends_with_ci(file_name, ".ufp");
        deneb_df_transfer_t transfer = DENEB_DF_TRANSFER_FAILED;
        report_transfer(DENEB_DF_TRANSFER_RECEIVING);
        model_fd = open_job_file();
        if (model_fd < 0) {
            reason = "staging_failed";
            goto report;
        }
        off_t prefix_size = write_file_metadata(model_fd, material_guid,
                                                print_core_id);
        if (prefix_size < 0) {
            reason = "metadata_prepend_failed";
            goto report;
        }
        if (is_ufp) {
            archive_fd = open_job_file();
            if (archive_fd < 0) {
                reason = "staging_failed";
                goto report;
            }
        }
        download_rc = download_file_with_wget(download_url,
                                              is_ufp ? archive_fd : model_fd,
                                              is_ufp ? 0 : prefix_size);
        if (download_rc != 0) {
            reason = "download_failed";
            goto report;
        }
        if (is_ufp) {
            replace_file_extension(file_name, ".gcode", upload_name,
                                   sizeof(upload_name));
            extract_rc = extract_ufp_model_gcode(archive_fd, model_fd,
                                                prefix_size);
            close(archive_fd);
            archive_fd = -1;
        }
        if (extract_rc != 0) {
            reason = "ufp_extract_failed";
            goto report;
        }
        snprintf(model_path, sizeof(model_path), DF_FD_PATH, model_fd);
        if (deneb_print_job_file_validate_build_volume_path(
                model_path, validation_error, sizeof(validation_error)) != 0) {
            reason = "build_volume_validation_failed";
            goto report;
        }
        code = local_api_upload_file(model_fd, upload_name,
                                     job_instance_uuid, job_id,
                                     api_body, sizeof(api_body));
        model_fd = -1;
        if (code >= 200 && code < 300) {
            reason = "queued";
            status = "queued";
            transfer = DENEB_DF_TRANSFER_NONE;
        } else {
            reason = "local_upload_failed";
            transfer = DENEB_DF_TRANSFER_UNCONFIRMED;
        }
report:
        report_transfer(transfer);
    }
    if (archive_fd >= 0)
        close(archive_fd);
    if (model_fd >= 0)
        close(model_fd);
    logf_line("info",
              "Digital Factory print request result status=%s reason=%s "
              "api_code=%d download_rc=%d extract_rc=%d",
              status, reason, code, download_rc, extract_rc);
    json_escape_string(job_id, safe_job_id, sizeof(safe_job_id));
    snprintf(response, sizeof(response),
             "{\"payload\":{\"job_id\":\"%s\",\"status\":\"%s\"},"
             "\"type\":\"print_response\"}",
             safe_job_id, status);
    log_protocol_message("send", response);
    (void)ws_send_text(ws, response);
}

static void handle_printer_action_request(void *pub, ws_client_t *ws,
                                          const char *msg)
{
    char cluster_printer_id[96] = "";
    char action_id[96] = "";
    char action[48] = "";
    char name[96] = "";
    char safe_cluster_printer_id[192];
    char safe_action_id[192];
    const char *status = "failed";
    char response[512];

    json_str_value(msg, "cluster_printer_id", cluster_printer_id,
                   sizeof(cluster_printer_id));
    json_str_value(msg, "action_id", action_id, sizeof(action_id));
    if (action_id[0] && !df_is_guid(action_id))
        action_id[0] = '\0';
    json_str_value(msg, "action", action, sizeof(action));

    if (strcmp(action, "rename") == 0 &&
        json_str_value(msg, "name", name, sizeof(name)) &&
        set_printer_name(name) == 0) {
        status = "success";
    }
#ifdef DENEB_IMAGE_STORAGE
    (void)pub; /* Even a cached update action must receive the failed response. */
#else
    else if (strcmp(action, "update_firmware") == 0 &&
             df_printer_is_idle() &&
             publish_update_firmware_request(pub, msg) == 0) {
        status = "success";
    }
#endif
    json_escape_string(cluster_printer_id, safe_cluster_printer_id,
                       sizeof(safe_cluster_printer_id));
    json_escape_string(action_id, safe_action_id, sizeof(safe_action_id));

    if (action_id[0]) {
        snprintf(response, sizeof(response),
                 "{\"payload\":{\"cluster_printer_id\":\"%s\",\"action_id\":\"%s\","
                 "\"status\":\"%s\"},\"type\":\"printer_action_response\"}",
                 safe_cluster_printer_id, safe_action_id, status);
    } else {
        snprintf(response, sizeof(response),
                 "{\"payload\":{\"cluster_printer_id\":\"%s\",\"status\":\"%s\"},"
                 "\"type\":\"printer_action_response\"}",
                 safe_cluster_printer_id, status);
    }
    log_protocol_message("send", response);
    (void)ws_send_text(ws, response);
}

static void handle_cluster_account_status(void *pub, ws_client_t *ws,
                                          const char *msg,
                                          int *current_state,
                                          char *current_pin,
                                          size_t current_pin_size,
                                          int64_t *last_status_request,
                                          bool *want_connect)
{
    char action_id[128] = "";
    char user_id[128] = "";
    char organization_id[128] = "";
    char safe_action_id[256];
    char response[384];
    bool has_action_id = json_str_value(msg, "action_id", action_id, sizeof(action_id)) != NULL;
    bool has_user_id = json_str_value(msg, "user_id", user_id, sizeof(user_id)) != NULL &&
                       user_id[0] != '\0';

    (void)json_str_value(msg, "organization_id", organization_id, sizeof(organization_id));
    logf_line("info",
              "Digital Factory account status received action_id=%d user_id=%d organization_id=%d state=%d",
              has_action_id ? 1 : 0, has_user_id ? 1 : 0,
              organization_id[0] ? 1 : 0, *current_state);

    if (has_action_id) {
        json_escape_string(action_id, safe_action_id, sizeof(safe_action_id));
        snprintf(response, sizeof(response),
                 "{\"payload\":{\"action_id\":\"%s\",\"status\":\"success\"},"
                 "\"type\":\"cluster_account_status_confirm\"}",
                 safe_action_id);
        log_protocol_message("send", response);
        (void)ws_send_text(ws, response);
    } else {
        log_line("warn", "Digital Factory account status omitted action_id; confirm not sent");
    }

    if (has_user_id) {
        *current_state = DF_STATE_CONNECTED;
        if (current_pin_size > 0)
            current_pin[0] = '\0';
        if (last_status_request)
            *last_status_request = monotonic_ms();
        clear_pair_request();
        log_line("info", "Digital Factory cloud account confirmed");
        publish_status(pub, DF_STATE_CONNECTED, "");
    } else if (*current_state != DF_STATE_ENTER_PIN) {
        *current_state = DF_STATE_DISCONNECTED;
        if (current_pin_size > 0)
            current_pin[0] = '\0';
        if (last_status_request)
            *last_status_request = 0;
        if (want_connect)
            *want_connect = false;
        uci_set_option("cluster_id", NULL);
        digital_factory_disable_service();
        clear_pair_request();
        log_line("info", "Digital Factory cloud account removed");
        publish_status(pub, DF_STATE_DISCONNECTED, "");
        g_stop = 1;
    }
}

static DF_NOINLINE void handle_cloud_message(void *pub, ws_client_t *ws, const char *msg,
                                 int *current_state, char *current_pin,
                                 size_t current_pin_size,
                                 int64_t *last_status_request,
                                 bool *want_connect,
                                 bool pairing_requested)
{
    log_protocol_message("recv", msg);

    if (strstr(msg, "\"type\":\"connection_response\"") ||
        strstr(msg, "\"type\": \"connection_response\"")) {
        char cluster_id[160] = "";
        char pin[64] = "";
        bool has_payload = json_has_top_level_key(msg, "payload");
        bool has_pin_key = strstr(msg, "\"pin_code\"") != NULL;
        bool has_cluster_key = strstr(msg, "\"cluster_id\"") != NULL;
        logf_line("info",
                  "Digital Factory connection response received payload=%d pin_key=%d cluster_key=%d state=%d pairing=%d",
                  has_payload ? 1 : 0, has_pin_key ? 1 : 0,
                  has_cluster_key ? 1 : 0, *current_state,
                  pairing_requested ? 1 : 0);
        if (json_str_value(msg, "pin_code", pin, sizeof(pin))) {
            if (!pairing_requested) {
                uci_set_option("cluster_id", NULL);
                digital_factory_disable_service();
                clear_pair_request();
                if (want_connect)
                    *want_connect = false;
                *current_state = DF_STATE_DISCONNECTED;
                if (current_pin_size > 0)
                    current_pin[0] = '\0';
                log_line("info", "Digital Factory pairing PIN ignored without pairing request");
                publish_status(pub, DF_STATE_DISCONNECTED, "");
                return;
            }
            if (json_str_value(msg, "cluster_id", cluster_id, sizeof(cluster_id)))
                uci_set_option("cluster_id", cluster_id);
            clear_pair_request();
            *current_state = DF_STATE_ENTER_PIN;
            snprintf(current_pin, current_pin_size, "%s", pin);
            log_line("info", "Digital Factory pairing PIN received");
            publish_status(pub, DF_STATE_ENTER_PIN, pin);
        } else if (has_payload) {
            if (json_str_value(msg, "cluster_id", cluster_id, sizeof(cluster_id)))
                uci_set_option("cluster_id", cluster_id);
            clear_pair_request();
            *current_state = DF_STATE_ENTER_PIN;
            if (current_pin_size > 0)
                current_pin[0] = '\0';
            log_line("info", "Digital Factory pairing response received");
            publish_status(pub, DF_STATE_ENTER_PIN, "");
        } else if (!has_payload) {
            *current_state = DF_STATE_CONNECTED;
            if (current_pin_size > 0)
                current_pin[0] = '\0';
            if (last_status_request)
                *last_status_request = monotonic_ms();
            log_line("info", "Digital Factory connection established");
            publish_status(pub, DF_STATE_CONNECTED, "");
        }
    } else if (strstr(msg, "\"type\":\"status_request\"") ||
               strstr(msg, "\"type\": \"status_request\"")) {
        char out[8192];
        bool has_payload = json_has_top_level_key(msg, "payload");
        logf_line("info", "Digital Factory status request received payload=%d state=%d pin=%d",
                  has_payload ? 1 : 0, *current_state, current_pin[0] ? 1 : 0);
        if (has_payload)
            return;
        if (last_status_request && *current_state == DF_STATE_CONNECTED)
            *last_status_request = monotonic_ms();
        if (build_status_response(out, sizeof(out))) {
            log_protocol_message("send", out);
            (void)ws_send_text(ws, out);
        }
    } else if (strstr(msg, "\"type\":\"print_request\"") ||
               strstr(msg, "\"type\": \"print_request\"")) {
        handle_print_request(ws, msg);
    } else if (strstr(msg, "\"type\":\"print_job_action_request\"") ||
               strstr(msg, "\"type\": \"print_job_action_request\"")) {
        handle_print_job_action_request(ws, msg);
    } else if (strstr(msg, "\"type\":\"printer_action_request\"") ||
               strstr(msg, "\"type\": \"printer_action_request\"")) {
        handle_printer_action_request(pub, ws, msg);
    } else if (strstr(msg, "\"type\":\"cluster_account_status\"") ||
               strstr(msg, "\"type\": \"cluster_account_status\"")) {
        handle_cluster_account_status(pub, ws, msg, current_state, current_pin,
                                      current_pin_size, last_status_request,
                                      want_connect);
    }
}

static void reply_bridge_accepted(void *pub, const char *source)
{
    if (strncmp(source, "deneb/df-bridge/", sizeof("deneb/df-bridge/") - 1) != 0)
        return;

    char target[160];
    snprintf(target, sizeof(target), "%s/rpc@reply|D1", source);
    mp_buf_t key = {0};
    mp_buf_t data = {0};
    if (mp_encode_rpc_key(&key, "rpc-reply", SOURCE, target) == 0 &&
        mp_put_u8(&data, 0x81) == 0 &&
        mp_put_str(&data, "accepted") == 0 &&
        mp_put_bool(&data, true) == 0 &&
        zmq_send(pub, key.buf, key.len, ZMQ_SNDMORE) >= 0)
        (void)zmq_send(pub, data.buf, data.len, 0);
    free(key.buf);
    free(data.buf);
}

static bool poll_connector_commands(void *sub, void *pub, bool *want_connect,
                                    bool *connect_requested)
{
    bool handled = false;
    for (unsigned batch = 0; batch < 32 && !g_stop; ++batch) {
        zmq_pollitem_t items[] = {{sub, 0, ZMQ_POLLIN, 0}};
        if (zmq_poll(items, 1, 0) <= 0)
            break;
        zmq_msg_t key_msg, data_msg;
        zmq_msg_init(&key_msg);
        zmq_msg_init(&data_msg);
        if (zmq_msg_recv(&key_msg, sub, 0) < 0) {
            zmq_msg_close(&key_msg);
            zmq_msg_close(&data_msg);
            break;
        }
        if (zmq_msg_more(&key_msg))
            (void)zmq_msg_recv(&data_msg, sub, 0);
        char action[32] = "", source[128] = "", target[160] = "";
        bool command_handled = false;
        if (read_key_parts(&key_msg, action, sizeof(action), source, sizeof(source),
                           target, sizeof(target)) == 0 &&
            strcmp(action, "rpc-request") == 0) {
            if (strncmp(target, CONNECT_SERVICE, strlen(CONNECT_SERVICE)) == 0) {
                *want_connect = true;
                if (connect_requested)
                    *connect_requested = true;
                command_handled = true;
            } else if (strncmp(target, DISCONNECT_SERVICE, strlen(DISCONNECT_SERVICE)) == 0) {
                *want_connect = false;
                if (connect_requested)
                    *connect_requested = false;
                uci_set_option("cluster_id", NULL);
                command_handled = true;
            }
        }
        if (command_handled) {
            reply_bridge_accepted(pub, source);
            handled = true;
        }
        zmq_msg_close(&key_msg);
        zmq_msg_close(&data_msg);
    }
    return handled;
}

static void configure_zmq_context(void *ctx)
{
    if (!ctx)
        return;
#ifdef ZMQ_IO_THREADS
    (void)zmq_ctx_set(ctx, ZMQ_IO_THREADS, 1);
#endif
#ifdef ZMQ_MAX_SOCKETS
    (void)zmq_ctx_set(ctx, ZMQ_MAX_SOCKETS, 16);
#endif
}

/* Handle connector intent before reading even a buffered WebSocket frame.
 * Return 1 for cloud input, 0 for a command or timeout, -1 on error. */
static int ws_wait_readable_or_command(ws_client_t *ws, void *sub, void *pub, long timeout_ms,
                                       bool *want_connect, bool *connect_requested)
{
    bool buffered = ws->upgrade_tail_pos < ws->upgrade_tail_len ||
                    (ws->connected && mbedtls_ssl_check_pending(&ws->ssl));
    zmq_pollitem_t items[] = {
        {sub, 0, ZMQ_POLLIN, 0},
        {NULL, ws->net.fd, ZMQ_POLLIN, 0},
    };
    int rc = zmq_poll(items, 2, buffered || timeout_ms < 0 ? 0 : timeout_ms);
    if (rc < 0)
        return errno == EINTR ? 0 : -1;
    if ((items[0].revents & ZMQ_POLLIN) &&
        poll_connector_commands(sub, pub, want_connect, connect_requested))
        return 0;
    if (buffered)
        return 1;
    if (items[1].revents & ZMQ_POLLERR)
        return -1;
    return (items[1].revents & ZMQ_POLLIN) ? 1 : 0;
}

static DF_NOINLINE int read_and_handle_ws_message(
    void *pub, ws_client_t *ws, int *current_state, char *current_pin,
    size_t current_pin_size, int64_t *last_status_request, int64_t *last_rx,
    bool *want_connect, bool pairing_requested)
{
    char msg[8192];
    /* All fragments and interleaved control frames share the receive budget. */
    ws->read_deadline_ms = *last_rx + DF_WS_PING_TIMEOUT_MS;
    int rc = ws_read_text(ws, msg, sizeof(msg));
    if (rc < 0)
        return -1;
    if (rc == WS_READ_IDLE)
        return 0;
    int64_t received = monotonic_ms();
    if (received >= ws->read_deadline_ms)
        return -1;
    if (rc == 0)
        handle_cloud_message(pub, ws, msg, current_state, current_pin,
                             current_pin_size, last_status_request,
                             want_connect, pairing_requested);
    /* A responsive WebSocket alone does not confirm the cloud session. */
    if (*current_state != DF_STATE_RECONNECTING)
        *last_rx = received;
    return 0;
}

static long next_connected_wait_ms(int64_t now, int64_t next_status_publish,
                                   int64_t next_ping, int64_t last_rx,
                                   int current_state, int64_t last_status_request)
{
    int64_t earliest = next_status_publish;
    if (next_ping < earliest)
        earliest = next_ping;
    int64_t ping_deadline = last_rx + DF_WS_PING_TIMEOUT_MS;
    if (ping_deadline < earliest)
        earliest = ping_deadline;
    if (current_state == DF_STATE_CONNECTED && last_status_request > 0) {
        int64_t stale_deadline = last_status_request + DF_STATUS_REQUEST_STALE_MS + 1;
        if (stale_deadline < earliest)
            earliest = stale_deadline;
    }
    int64_t wait = earliest - now;
    if (wait < 0)
        return 0;
    return wait > 5000 ? 5000 : (long)wait;
}

/* Only connector intent can interrupt the retry deadline. */
static void wait_for_retry(void *sub, void *pub, int seconds, bool *want_connect,
                           bool *connect_requested)
{
    int64_t deadline = monotonic_ms() + (int64_t)seconds * 1000;
    while (!g_stop) {
        int64_t remaining = deadline - monotonic_ms();
        if (remaining <= 0)
            return;
        zmq_pollitem_t item = {sub, 0, ZMQ_POLLIN, 0};
        int rc = zmq_poll(&item, 1, remaining > 1000 ? 1000 : (long)remaining);
        if (rc < 0 || (rc > 0 &&
                       poll_connector_commands(sub, pub, want_connect, connect_requested)))
            return;
    }
}

int main(int argc, char **argv)
{
#ifdef DENEB_RELEASE_CHECK
    if (argc != 1)
        return release_command(argc, argv);
#else
    (void)argv;
    if (argc != 1)
        return 1;
#endif
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    log_line("info", "starting native Digital Factory connector");

    void *ctx = zmq_ctx_new();
    configure_zmq_context(ctx);
    void *pub = zmq_socket(ctx, ZMQ_PUB);
    void *sub = zmq_socket(ctx, ZMQ_SUB);
    int linger = 0;
    zmq_setsockopt(pub, ZMQ_LINGER, &linger, sizeof(linger));
    zmq_setsockopt(sub, ZMQ_LINGER, &linger, sizeof(linger));
    zmq_setsockopt(sub, ZMQ_SUBSCRIBE, "", 0);
    char pub_url[64];
    snprintf(pub_url, sizeof(pub_url), "%s%d", IPC_BASE, DF_PUB_PORT);
    if (zmq_bind(pub, pub_url) != 0) {
        log_line("error", "failed to bind ZMQ publisher");
        return 1;
    }
    for (int offset = 0; offset < 4; offset++) {
        char sub_url[64];
        snprintf(sub_url, sizeof(sub_url), "%s%d", IPC_BASE, GERSHWIN_PUB_BASE + offset);
        zmq_connect(sub, sub_url);
    }
    sleep(1);

    char cluster_id[160];
    uci_get("ultimaker.option.cluster_id", "", cluster_id, sizeof(cluster_id));
    bool want_connect = cluster_id[0] != '\0';
    int current_state = want_connect ? DF_STATE_RECONNECTING : DF_STATE_DISCONNECTED;
    char current_pin[64] = "";
    int64_t next_status_publish = 0;
    int reconnect_wait_seconds = 1;
    bool pairing_requested = false;
    if (pair_request_is_fresh())
        pairing_requested = true;
    publish_status(pub, current_state, current_pin);

    bool connect_requested = false;
    while (!g_stop) {
        poll_connector_commands(sub, pub, &want_connect, &connect_requested);
        if (connect_requested) {
            connect_requested = false;
            pairing_requested = true;
            create_pair_request();
        }
        if (!want_connect) {
            current_state = DF_STATE_DISCONNECTED;
            current_pin[0] = '\0';
            publish_status(pub, current_state, current_pin);
            wait_for_retry(sub, pub, 5, &want_connect, &connect_requested);
            continue;
        }

        char url_s[256];
        df_url_t url;
        uci_get("ultimaker.option.digitalfactory_url",
                "wss://api.ultimaker.com/gateway/v1/socket",
                url_s, sizeof(url_s));
        if (parse_url(url_s, &url) < 0) {
            log_line("error", "invalid digitalfactory_url");
            wait_for_retry(sub, pub, 10, &want_connect, &connect_requested);
            continue;
        }

        current_state = DF_STATE_RECONNECTING;
        current_pin[0] = '\0';
        publish_status(pub, current_state, current_pin);
        ws_client_t ws;
        if (ws_connect(&ws, &url, "/etc/ssl/certs") < 0) {
            log_line("warn", "cloud websocket connect failed");
            ws_free(&ws);
            current_state = DF_STATE_RECONNECTING;
            current_pin[0] = '\0';
            publish_status(pub, current_state, current_pin);
            wait_for_retry(sub, pub, reconnect_wait_seconds, &want_connect, &connect_requested);
            reconnect_wait_seconds *= 2;
            if (reconnect_wait_seconds > 120)
                reconnect_wait_seconds = 120;
            continue;
        }
        reconnect_wait_seconds = 1;
        char req[1024];
        build_connection_request(req, sizeof(req));
        log_protocol_message("send", req);
        (void)ws_send_text(&ws, req);
        int64_t next_ping = monotonic_ms() + DF_WS_PING_INTERVAL_MS;
        int64_t last_rx = monotonic_ms();
        int64_t last_status_request = 0;

        bool reconnect_requested = false;
        while (!g_stop && want_connect) {
            long wait_ms = next_connected_wait_ms(monotonic_ms(), next_status_publish,
                                                  next_ping, last_rx, current_state,
                                                  last_status_request);
            bool connect_requested = false;
            int ready = ws_wait_readable_or_command(&ws, sub, pub, wait_ms,
                                                    &want_connect, &connect_requested);
            if (ready < 0) {
                logf_line("warn", "Digital Factory websocket wait failed state=%d",
                          current_state);
                break;
            }
            if (!want_connect || g_stop)
                break;
            char saved_cluster[160] = "";
            if (connect_requested && current_state == DF_STATE_CONNECTED)
                uci_get("ultimaker.option.cluster_id", "", saved_cluster,
                        sizeof(saved_cluster));
            if (saved_cluster[0]) {
                /* The session already satisfies Connect, for example a
                 * touchscreen retry that raced a recovering link. Keep it,
                 * withdraw the pairing request and restore the report.
                 * A Disconnect in the same batch removed the pairing, so
                 * that Connect still starts a new session. */
                clear_pair_request();
                publish_status(pub, current_state, current_pin);
                continue;
            }
            if (connect_requested) {
                pairing_requested = true;
                create_pair_request();
                reconnect_requested = true;
                break;
            }
            int64_t now = monotonic_ms();
            if (current_state == DF_STATE_CONNECTED && last_status_request > 0 &&
                now - last_status_request > DF_STATUS_REQUEST_STALE_MS) {
                current_state = DF_STATE_RECONNECTING;
                current_pin[0] = '\0';
                last_status_request = 0;
                log_line("info", "Digital Factory cloud status is stale");
                publish_status(pub, current_state, current_pin);
                reconnect_requested = true;
                break;
            }
            if (now >= next_status_publish) {
                publish_status(pub, current_state, current_pin);
                next_status_publish = now + 5000;
            }
            if (now >= next_ping) {
                if (ws_send_control(&ws, 0x9, NULL, 0) < 0) {
                    log_line("warn", "Digital Factory websocket ping failed");
                    break;
                }
                next_ping = now + DF_WS_PING_INTERVAL_MS;
            }
            if (now - last_rx >= DF_WS_PING_TIMEOUT_MS) {
                logf_line("warn",
                          "Digital Factory websocket receive timeout state=%d",
                          current_state);
                break;
            }
            if (ready == 0)
                continue;
            if (read_and_handle_ws_message(pub, &ws, &current_state,
                                           current_pin, sizeof(current_pin),
                                           &last_status_request, &last_rx,
                                           &want_connect,
                                           pairing_requested) < 0) {
                logf_line("warn", "Digital Factory websocket read failed state=%d",
                          current_state);
                break;
            }
            /* A completed Connect cannot authorize a new PIN on a later
             * automatic reconnect, even if the service restarts. */
            if (pairing_requested && current_state == DF_STATE_CONNECTED) {
                pairing_requested = false;
                clear_pair_request();
            }
        }
        if (!want_connect || g_stop)
            ws_send_close(&ws);
        if (want_connect && !reconnect_requested) {
            current_state = DF_STATE_DISCONNECTED;
            current_pin[0] = '\0';
            publish_status(pub, current_state, current_pin);
        }
        ws_free(&ws);
        if (want_connect && reconnect_requested) {
            continue;
        } else if (want_connect) {
            current_state = DF_STATE_RECONNECTING;
            current_pin[0] = '\0';
            publish_status(pub, current_state, current_pin);
            wait_for_retry(sub, pub, reconnect_wait_seconds, &want_connect, &connect_requested);
            reconnect_wait_seconds *= 2;
            if (reconnect_wait_seconds > 120)
                reconnect_wait_seconds = 120;
        }
    }

    report_transfer(DENEB_DF_TRANSFER_NONE);
    publish_status(pub, DF_STATE_DISCONNECTED, "");
    zmq_close(sub);
    zmq_close(pub);
    zmq_ctx_destroy(ctx);
    log_line("info", "stopped");
    return 0;
}
