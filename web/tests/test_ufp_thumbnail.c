/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "../../common/print/print_job_file.c"
#include "../../common/tests/fixture_host.h"

/* Exercise the pre-write check directly. In particular a short declared
 * size must stop output before it consumes the reserved metadata blocks. */
static void check_model_stream(size_t declared, deneb_ufp_model_result_t expected)
{
    int input[2];
    FILE *output = tmpfile();
    atomic_bool cancelled = false;
    assert(output && !pipe(input));
    assert(write(input[1], "data", 4) == 4 && !close(input[1]));
    assert(drain_ufp_model(input[0], fileno(output), declared, &cancelled) == expected);
    assert(lseek(fileno(output), 0, SEEK_END) == (declared < 4 ? 0 : 4));
    assert(!close(input[0]) && !fclose(output));
}

static void put_entry(FILE *file, const char *name)
{
    unsigned char header[46] = {'P', 'K', 1, 2};
    header[20] = header[24] = 1; /* One stored byte */
    header[28] = (unsigned char)strlen(name);
    header[29] = (unsigned char)(strlen(name) >> 8);
    assert(fwrite(header, sizeof(header), 1, file) == 1 && fputs(name, file) >= 0);
}

/* A preview whose path is too long takes no place from the others. */
static void check_preview_paths(void)
{
    char path[DENEB_UFP_MEMBER_MAX + 1];
    snprintf(path, sizeof(path), "%0*d/thumbnail.png", DENEB_UFP_MEMBER_MAX - 14, 0);
    assert(strlen(path) == DENEB_UFP_MEMBER_MAX);
    FILE *file = fixture_scratch();
    for (int i = 0; i < DENEB_UFP_THUMB_MAX_CANDIDATES; ++i)
        put_entry(file, path);
    put_entry(file, path + 1);
    static const unsigned char end[22] = {'P', 'K', 5, 6};
    assert(fwrite(end, sizeof(end), 1, file) == 1 && !fflush(file));
    static deneb_ufp_thumb_candidate_t found[DENEB_UFP_THUMB_MAX_CANDIDATES];
    assert(list_ufp_thumbnail_members_file(fileno(file), found, DENEB_UFP_THUMB_MAX_CANDIDATES) == 1);
    assert(!strcmp(found[0].name, path + 1) && !fclose(file));
}

int main(void)
{
    check_preview_paths();
    check_model_stream(3, DENEB_UFP_MODEL_EXTRACT_FAILED);
    check_model_stream(4, DENEB_UFP_MODEL_OK);
    check_model_stream(5, DENEB_UFP_MODEL_EXTRACT_FAILED);
    enum { preview_limit = 2 * 1024 * 1024, compressed_limit = preview_limit + 64 * 1024 };

    assert(ufp_thumbnail_sizes_valid(8, compressed_limit, preview_limit));
    assert(!ufp_thumbnail_sizes_valid(8, compressed_limit + 1, preview_limit));
    assert(!ufp_thumbnail_sizes_valid(8, compressed_limit, preview_limit + 1));
    assert(!ufp_thumbnail_sizes_valid(8, 0, 1));
    assert(!ufp_thumbnail_sizes_valid(8, 1, 0));
    assert(ufp_thumbnail_sizes_valid(0, preview_limit, preview_limit));
    assert(!ufp_thumbnail_sizes_valid(0, preview_limit, preview_limit - 1));
    return 0;
}
