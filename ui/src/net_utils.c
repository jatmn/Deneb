/**
 * SPDX-License-Identifier: MPL-2.0
 *
 * Shared network utility functions.
 */

#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE
#endif
#include "net_utils.h"
#ifdef NET_USB_IMPORT_CHILD
#include "usb_import.h"
#endif

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

void net_chomp(char *s)
{
    if (!s)
        return;
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r'))
        s[--len] = '\0';
}

void net_trim(char *s)
{
    if (!s || !*s)
        return;
    char *p = s;
    while (*p && isspace((unsigned char)*p))
        p++;
    if (p != s)
        memmove(s, p, strlen(p) + 1);
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1]))
        s[--len] = '\0';
}

int net_uci_option(char *operation, const char *key, const char *value)
{
    char option[256];
    int length = snprintf(option, sizeof(option), "%s=%s", key, value);
    if (length < 0 || (size_t)length >= sizeof(option))
        return -1;

    return net_uci_run(NULL, operation, option);
}

int net_uci_run(char *stage, char *operation, char *argument)
{
    char *normal[] = {"uci", operation, argument, NULL};
    /* Stock UCI has no -t. -P saves privately but disables commit, so a
     * commit must instead load that directory with -p. */
    char *flag = !strcmp(operation, "commit") ? "-p" : "-P";
    char *staged[] = {"uci", flag, stage, operation, argument, NULL};
    char **argv = stage ? staged : normal;
    pid_t pid;
    if (posix_spawnp(&pid, argv[0], NULL, NULL, argv, environ) != 0)
        return -1;

    int status;
    pid_t result;
    do {
        result = waitpid(pid, &status, 0);
    } while (result < 0 && errno == EINTR);
    return result == pid && WIFEXITED(status) && WEXITSTATUS(status) == 0 ? 0 : -1;
}

void net_str_lower(char *s)
{
    for (; *s; s++)
        *s = tolower((unsigned char)*s);
}

void net_read_command(char *dst, size_t dst_size, const char *cmd)
{
    if (!dst || dst_size == 0)
        return;

    dst[0] = '\0';
    FILE *fp = popen(cmd, "r");
    if (!fp)
        return;

    size_t used = 0;
    while (used + 1 < dst_size && fgets(dst + used, dst_size - used, fp))
        used = strlen(dst);
    pclose(fp);
    net_chomp(dst);
}

/* The installed image never searches mount points. It mounts the drive
 * itself for each import. */
#ifndef NET_USB_IMPORT_CHILD
const char *net_usb_mount_points[] = {
    "/mnt/sda1",
    "/mnt/usb",
    "/media/usb",
    NULL
};

net_usb_config_result_t net_find_usb_config(const char *filename,
                                            char *path_out,
                                            int path_size)
{
    struct stat st;
    int found_usb = 0;

    if (!filename || !path_out || path_size <= 0)
        return NET_USB_CONFIG_NO_FILE;

    path_out[0] = '\0';
    for (int i = 0; net_usb_mount_points[i]; i++) {
        if (stat(net_usb_mount_points[i], &st) == 0 && S_ISDIR(st.st_mode)) {
            found_usb = 1;
            snprintf(path_out, path_size, "%s/%s",
                     net_usb_mount_points[i], filename);
            if (stat(path_out, &st) == 0 && S_ISREG(st.st_mode))
                return NET_USB_CONFIG_FOUND;
        }
    }

    return found_usb ? NET_USB_CONFIG_NO_FILE : NET_USB_CONFIG_NO_USB;
}
#endif

#ifdef NET_USB_IMPORT_CHILD
_Static_assert(USB_IMPORT_TEXT_MAX == NET_CONFIG_MAX_FILE, "One network file limit");

net_usb_config_result_t net_read_usb_config(const char *filename, char *text,
                                            size_t size, size_t *length)
{
    switch (usb_import_text(filename, text, size, length)) {
    case USB_IMPORT_OK:
        return NET_USB_CONFIG_FOUND;
    case USB_IMPORT_NO_DRIVE:
        return NET_USB_CONFIG_NO_USB;
    case USB_IMPORT_BUSY:
        return NET_USB_CONFIG_BUSY;
    case USB_IMPORT_NO_FILE:
        return NET_USB_CONFIG_NO_FILE;
    case USB_IMPORT_INVALID:
        return NET_USB_CONFIG_INVALID;
    default:
        return NET_USB_CONFIG_FAILED;
    }
}
#else
/* Builds without the USB owner read a drive mounted by someone else,
 * with the same file limits and without following a link. */
net_usb_config_result_t net_read_usb_config(const char *filename, char *text,
                                            size_t size, size_t *length)
{
    char path[160];
    if (!text || !length || size <= NET_CONFIG_MAX_FILE)
        return NET_USB_CONFIG_FAILED;
    text[0] = '\0';
    *length = 0;
    net_usb_config_result_t result = net_find_usb_config(filename, path, sizeof(path));
    return result == NET_USB_CONFIG_FOUND ? net_read_config_file(path, text, size, length) : result;
}

net_usb_config_result_t net_read_config_file(const char *path, char *text,
                                             size_t size, size_t *length)
{
    if (!text || !length || size <= NET_CONFIG_MAX_FILE)
        return NET_USB_CONFIG_FAILED;
    text[0] = '\0';
    *length = 0;
    net_usb_config_result_t result;
    int fd = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return errno == ENOENT ? NET_USB_CONFIG_NO_FILE :
               errno == ELOOP ? NET_USB_CONFIG_INVALID : NET_USB_CONFIG_FAILED;
    struct stat st;
    size_t used = 0;
    ssize_t n = 0;
    result = NET_USB_CONFIG_INVALID;
    if (!fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size <= NET_CONFIG_MAX_FILE) {
        while (used <= NET_CONFIG_MAX_FILE &&
               ((n = read(fd, text + used, NET_CONFIG_MAX_FILE + 1 - used)) > 0 ||
                (n < 0 && errno == EINTR)))
            used += n > 0 ? (size_t)n : 0;
        result = n < 0 ? NET_USB_CONFIG_FAILED :
                 used > NET_CONFIG_MAX_FILE ? NET_USB_CONFIG_INVALID : NET_USB_CONFIG_FOUND;
    }
    close(fd);
    if (result != NET_USB_CONFIG_FOUND) {
        net_forget(text, used);
        used = 0;
    }
    text[used] = '\0';
    *length = used;
    return result;
}
#endif

const char *net_usb_config_error(net_usb_config_result_t result,
                                 const char *missing_key, const char *invalid_key)
{
    switch (result) {
    case NET_USB_CONFIG_NO_USB:
        return NET_NO_USB_KEY;
    case NET_USB_CONFIG_NO_FILE:
        return missing_key;
    case NET_USB_CONFIG_BUSY:
        return "usb.busy";
    case NET_USB_CONFIG_INVALID:
        return invalid_key;
    default:
        return "usb.read_failed";
    }
}

const char *net_skip_bom(const char *text, size_t *length)
{
    if (*length >= 3 && !memcmp(text, "\xEF\xBB\xBF", 3)) {
        *length -= 3;
        return text + 3;
    }
    return text;
}

int net_next_setting(const char **cursor, const char *end, char *line,
                     size_t line_size, char **key, char **value)
{
    while (*cursor < end) {
        const char *start = *cursor;
        const char *newline = memchr(start, '\n', (size_t)(end - start));
        size_t length = (size_t)((newline ? newline : end) - start);
        *cursor = newline ? newline + 1 : end;
        if (length && start[length - 1] == '\r')
            --length;
        if (length >= line_size)
            return -1;
        for (size_t i = 0; i < length; ++i) {
            unsigned char c = (unsigned char)start[i];
            if ((c < 0x20 && c != '\t') || c == 0x7f)
                return -1;
        }
        memcpy(line, start, length);
        line[length] = '\0';
        char *p = line;
        while (*p == ' ' || *p == '\t')
            ++p;
        if (!*p || *p == '#' || *p == ';')
            continue;
        char *equals = strchr(p, '=');
        if (!equals)
            return -1;
        *equals = '\0';
        *key = p;
        *value = equals + 1;
        net_trim(*key);
        net_trim(*value);
        net_str_lower(*key);
        return **key ? 1 : -1;
    }
    return 0;
}

bool net_take(char *field, size_t size, const char *value,
              unsigned *seen, unsigned bit)
{
    size_t length = strlen(value);
    if ((*seen & bit) || length >= size)
        return false;
    memcpy(field, value, length + 1);
    *seen |= bit;
    return true;
}

bool net_valid_ipv4(const char *text)
{
    struct in_addr address;
    return inet_pton(AF_INET, text, &address) == 1;
}

static bool valid_address(const char *text)
{
    struct in6_addr address;
    return net_valid_ipv4(text) || inet_pton(AF_INET6, text, &address) == 1;
}

bool net_valid_hostname(const char *text)
{
    size_t length = strlen(text);
    if (!length || length > 63 || text[0] == '-' || text[0] == '.' ||
        text[length - 1] == '-' || text[length - 1] == '.' || strstr(text, ".."))
        return false;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p)
        if (*p > 0x7f || !(isalnum(*p) || *p == '-' || *p == '.'))
            return false;
    return true;
}

/* Every token separated by spaces, commas or semicolons must pass. */
static bool valid_list(const char *text, bool hosts)
{
    char copy[NET_CONFIG_MAX_LINE], *save;
    size_t length = strlen(text);
    if (!length || length >= sizeof(copy))
        return false;
    memcpy(copy, text, length + 1);
    unsigned count = 0;
    for (char *token = strtok_r(copy, " \t,;", &save); token; token = strtok_r(NULL, " \t,;", &save)) {
        if (!valid_address(token) && !(hosts && net_valid_hostname(token)))
            return false;
        ++count;
    }
    return count > 0;
}

bool net_valid_address_list(const char *text) { return valid_list(text, false); }
bool net_valid_server_list(const char *text) { return valid_list(text, true); }

void net_forget(void *data, size_t size)
{
    if (data && size)
        explicit_bzero(data, size);
}
