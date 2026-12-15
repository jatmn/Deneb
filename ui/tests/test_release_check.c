/* SPDX-License-Identifier: MPL-2.0 */
/* Fixture replies for the Check for update parser and version comparison.
 * No test here starts the client or opens a socket. */
#include "release_check.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static deneb_release_result_t parse(const char *reply, size_t length, const char *installed,
                                    char stable[DENEB_RELEASE_SIZE])
{
    memset(stable, 'x', DENEB_RELEASE_SIZE);
    return deneb_release_parse(reply, length, installed, stable);
}

static deneb_release_result_t parse_text(const char *reply, const char *installed,
                                         char stable[DENEB_RELEASE_SIZE])
{
    return parse(reply, strlen(reply), installed, stable);
}

/* A refused reply shows no version. */
static void refused(const char *reply, size_t length)
{
    char stable[DENEB_RELEASE_SIZE];
    if (parse(reply, length, "1.0.0", stable) != DENEB_RELEASE_FAILED || stable[0]) {
        fprintf(stderr, "accepted reply of %zu bytes: %.*s\n", length, (int)length, reply);
        assert(0);
    }
}

static void valid_replies(void)
{
    char stable[DENEB_RELEASE_SIZE];
    assert(parse_text("none\n200", "1.0.0", stable) == DENEB_RELEASE_NONE && !stable[0]);
    assert(parse_text("none\n\n200", "1.0.0", stable) == DENEB_RELEASE_NONE && !stable[0]);
    /* "none" needs no installed version. */
    assert(parse_text("none\n200", NULL, stable) == DENEB_RELEASE_NONE);
    assert(parse_text("1.2.3\n200", "1.0.0", stable) == DENEB_RELEASE_NEWER);
    assert(!strcmp(stable, "1.2.3"));
    assert(parse_text("1.2.3\n\n200", "1.0.0", stable) == DENEB_RELEASE_NEWER);
    assert(!strcmp(stable, "1.2.3"));
    assert(parse_text("0.0.1\n200", "0.0.1", stable) == DENEB_RELEASE_CURRENT);
    assert(!strcmp(stable, "0.0.1"));
    /* The longest valid version fills the buffer with its terminator. */
    assert(parse_text("999999.999999.999999\n\n200", "0.0.1", stable) == DENEB_RELEASE_NEWER);
    assert(!strcmp(stable, "999999.999999.999999"));
}

static void hostile_replies(void)
{
    static const char *const text[] = {
        /* Missing, partial or wrong HTTP status. */
        "", "\n", "200", "\n200", "1.2.3", "1.2.3\n", "1.2.3\n20", "1.2.3\n2000",
        "1.2.3\n201", "1.2.3\n204", "1.2.3\n301", "1.2.3\n302", "1.2.3\n404",
        "1.2.3\n500", "1.2.3 200", "1.2.3\r\n200", "1.2.3\n200\n", "1.2.3\n 200",
        /* An empty body, or a body that is only a newline. */
        "\n\n200", "\n\n\n200",
        /* "none" in another spelling or with anything around it. */
        "None\n200", "NONE\n200", " none\n200", "none \n200", "none\r\n200",
        "none\n\n\n200", "non\xd0\xb5\n200", "none1.2.3\n200",
        /* Wrong number of components or empty components. */
        "1\n200", "1.2\n200", "1.2.3.4\n200", "1..3\n200", ".1.2\n200", "1.2.\n200",
        "..\n200", "...\n200",
        /* Leading zeros and more than six digits. */
        "01.2.3\n200", "1.02.3\n200", "1.2.03\n200", "00.0.0\n200",
        /* 0.0.0 is never a release; test builds are named after it. */
        "0.0.0\n200", "0.0.0\n\n200", "0.0.0-test+0123456789ab\n200",
        "1000000.2.3\n200", "1.1000000.3\n200", "1.2.1000000\n200",
        "0000001.0.0\n200", "4294967296.0.0\n200",
        /* Signs, spaces, prefixes and suffixes. */
        "+1.2.3\n200", "-1.2.3\n200", "1.-2.3\n200", "v1.2.3\n200", "1.2.3-rc1\n200",
        "1.2.3+build\n200", " 1.2.3\n200", "1.2.3 \n200", "1 .2.3\n200",
        "\t1.2.3\n200", "1.2.3\r\n200", "\r1.2.3\n200", "0x1.2.3\n200", "1e3.2.3\n200",
        /* Two versions, extra lines and HTML or script text. */
        "1.2.3\n4.5.6\n200", "1.2.3\n\n\n200", "\n1.2.3\n200", "1.2.3\n200\n200",
        "<html>\n200", "<script>\n200", "1.2.3<b>\n200", "%31.2.3\n200",
        /* Non-ASCII digits and an overlong encoding of '1'. */
        "\xd9\xa1.2.3\n200", "\xef\xbc\x91.2.3\n200", "\xc0\xb1.2.3\n200",
        "1.2.3\xff\n200", "\x1b[31m1.2.3\n200",
        /* Lengths at and over the reply buffer. */
        "1.2.3\n200........................................\n200",
        "1234567890123456789012345678901234567\n200",
        "12345678901234567890123456789012345\n200",
    };
    for (size_t i = 0; i < sizeof(text) / sizeof(*text); ++i)
        refused(text[i], strlen(text[i]));

    /* Embedded NUL bytes, before, inside and after the version. */
    static const char nul_first[] = "\0" "1.2.3\n200";
    static const char nul_inside[] = "1.2\0" ".3\n200";
    static const char nul_after[] = "1.2.3\0\n200";
    static const char nul_none[] = "none\0\n200";
    static const char nul_status[] = "1.2.3\n2\0" "00";
    refused(nul_first, sizeof(nul_first) - 1);
    refused(nul_inside, sizeof(nul_inside) - 1);
    refused(nul_after, sizeof(nul_after) - 1);
    refused(nul_none, sizeof(nul_none) - 1);
    refused(nul_status, sizeof(nul_status) - 1);

    /* The length decides, not a terminator: a valid prefix is not enough. */
    refused("1.2.3\n200", 8);
    refused("1.2.3\n200", 0);
    refused(NULL, 9);

    /* Overlong replies just under and at the buffer size. */
    char edge[64];
    memset(edge, '1', sizeof(edge));
    memcpy(edge + 35, "\n200", 4);
    refused(edge, 39);
    memcpy(edge + 36, "\n200", 4);
    refused(edge, 40);
}

static void comparisons(void)
{
    static const struct {
        const char *stable, *installed;
        deneb_release_result_t result;
    } cases[] = {
        {"1.2.3", "1.2.3", DENEB_RELEASE_CURRENT},
        {"1.2.4", "1.2.3", DENEB_RELEASE_NEWER},
        {"1.3.0", "1.2.3", DENEB_RELEASE_NEWER},
        {"2.0.0", "1.2.3", DENEB_RELEASE_NEWER},
        {"1.2.2", "1.2.3", DENEB_RELEASE_CURRENT},
        {"1.1.9", "1.2.3", DENEB_RELEASE_CURRENT},
        {"0.9.9", "1.2.3", DENEB_RELEASE_CURRENT},
        /* Numeric, not text, order in every component. */
        {"1.10.0", "1.9.0", DENEB_RELEASE_NEWER},
        {"1.9.0", "1.10.0", DENEB_RELEASE_CURRENT},
        {"10.0.0", "9.0.0", DENEB_RELEASE_NEWER},
        {"1.2.10", "1.2.9", DENEB_RELEASE_NEWER},
        {"1.2.9", "1.2.10", DENEB_RELEASE_CURRENT},
        /* A higher later component cannot outweigh an earlier one. */
        {"2.0.0", "1.999999.999999", DENEB_RELEASE_NEWER},
        {"1.999999.999999", "2.0.0", DENEB_RELEASE_CURRENT},
        {"1.3.0", "1.2.999999", DENEB_RELEASE_NEWER},
        {"1.2.999999", "1.3.0", DENEB_RELEASE_CURRENT},
        /* Limits. */
        {"999999.999999.999999", "999999.999999.999999", DENEB_RELEASE_CURRENT},
        {"999999.999999.999999", "999999.999999.999998", DENEB_RELEASE_NEWER},
        {"0.0.2", "0.0.1", DENEB_RELEASE_NEWER},
        {"0.0.1", "0.0.2", DENEB_RELEASE_CURRENT},
        {"0.1.0", "0.0.999999", DENEB_RELEASE_NEWER},
        {"1.0.0", "0.999999.999999", DENEB_RELEASE_NEWER},
        /* Builds without a release version cannot be ordered: the test build
         * names of image/version.sh, a bare commit, 0.0.0 and broken text. */
        {"1.2.3", "0.0.0-test+0123456789ab", DENEB_RELEASE_DEVELOPMENT},
        {"1.2.3", "0.0.0-test+0123456789ab.dirty", DENEB_RELEASE_DEVELOPMENT},
        {"1.2.3", "0.0.0-test+unknown", DENEB_RELEASE_DEVELOPMENT},
        {"1.2.3", "0.0.0", DENEB_RELEASE_DEVELOPMENT},
        {"1.2.3", "abcdef012345", DENEB_RELEASE_DEVELOPMENT},
        {"1.2.3", "", DENEB_RELEASE_DEVELOPMENT},
        {"1.2.3", "1.2", DENEB_RELEASE_DEVELOPMENT},
        {"1.2.3", "1.2.3.4", DENEB_RELEASE_DEVELOPMENT},
        {"1.2.3", "v1.2.3", DENEB_RELEASE_DEVELOPMENT},
        {"1.2.3", "1.2.3-dirty", DENEB_RELEASE_DEVELOPMENT},
        {"1.2.3", "1.2.3\n", DENEB_RELEASE_DEVELOPMENT},
        {"1.2.3", "01.2.3", DENEB_RELEASE_DEVELOPMENT},
        {"1.2.3", "1000000.0.0", DENEB_RELEASE_DEVELOPMENT},
        {"0.0.1", "unknown", DENEB_RELEASE_DEVELOPMENT},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        char reply[40], stable[DENEB_RELEASE_SIZE];
        int n = snprintf(reply, sizeof(reply), "%s\n200", cases[i].stable);
        assert(n > 0 && (size_t)n < sizeof(reply));
        deneb_release_result_t result = parse(reply, (size_t)n, cases[i].installed, stable);
        if (result != cases[i].result || strcmp(stable, cases[i].stable)) {
            fprintf(stderr, "stable %s installed %s: %d\n", cases[i].stable,
                    cases[i].installed, (int)result);
            assert(0);
        }
    }
    char stable[DENEB_RELEASE_SIZE];
    assert(parse_text("1.2.3\n200", NULL, stable) == DENEB_RELEASE_DEVELOPMENT);
    assert(!strcmp(stable, "1.2.3"));
}

int main(void)
{
    valid_replies();
    hostile_replies();
    comparisons();
    puts("release check parser tests passed");
    return 0;
}
