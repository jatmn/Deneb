/* SPDX-License-Identifier: MPL-2.0 */
#ifndef DENEB_RELEASE_RESPONSE_H
#define DENEB_RELEASE_RESPONSE_H

#include <stddef.h>
#include <string.h>
#include <strings.h>

enum { RELEASE_HEADER_LIMIT = 4096, RELEASE_BODY_LIMIT = 32 };

/* One complete, close-delimited exchange. Require a single explicit length
 * as well so a truncated reply cannot turn one version into another. */
static int release_response(char *response, size_t size, char output[RELEASE_BODY_LIMIT + 4])
{
    if (memchr(response, '\0', size))
        return -1;
    response[size] = '\0'; /* caller reserves one spare byte */
    char *end = strstr(response, "\r\n\r\n");
    if (!end || (size_t)(end + 4 - response) > RELEASE_HEADER_LIMIT)
        return -1;
    char *body = end + 4;
    size_t length = size - (size_t)(body - response);
    if (!length || length > RELEASE_BODY_LIMIT)
        return -1;
    if (strncmp(response, "HTTP/1.0 200 ", 13) && strncmp(response, "HTTP/1.1 200 ", 13))
        return -1;

    size_t declared = 0;
    for (char *line = response; line <= end;) {
        char *next = strstr(line, "\r\n");
        if (!next || next > end)
            return -1;
        for (const unsigned char *p = (unsigned char *)line; p < (unsigned char *)next; ++p)
            if ((*p < 0x20 && *p != '\t') || *p > 0x7e)
                return -1;
        *next = '\0';
        if (line != response) {
            char *colon = strchr(line, ':');
            if (!colon || colon == line || line + strspn(line,
                "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789!#$%&'*+-.^_`|~") != colon)
                return -1;
            *colon = '\0';
            char *value = colon + 1;
            value += strspn(value, " \t");
            char *tail = next;
            while (tail > value && (tail[-1] == ' ' || tail[-1] == '\t'))
                *--tail = '\0';
            if (!strcasecmp(line, "Content-Length")) {
                if (declared || !*value)
                    return -1;
                for (; *value; ++value) {
                    if (*value < '0' || *value > '9')
                        return -1;
                    declared = declared * 10 + (unsigned)(*value - '0');
                    if (declared > RELEASE_BODY_LIMIT)
                        return -1;
                }
                if (!declared)
                    return -1;
            } else if (!strcasecmp(line, "Transfer-Encoding") ||
                       (!strcasecmp(line, "Content-Encoding") && strcasecmp(value, "identity"))) {
                return -1;
            }
        }
        line = next + 2;
    }
    if (length != declared)
        return -1;

    /* The parent checks the full version grammar before presenting it. */
    size_t text = length - (body[length - 1] == '\n');
    if (!text || (!(text == 4 && !memcmp(body, "none", 4)) &&
                  strspn(body, "0123456789.") != text))
        return -1;
    memcpy(output, body, length);
    memcpy(output + length, "\n200", 4);
    return (int)length + 4;
}

#endif
