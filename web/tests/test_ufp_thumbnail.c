/* SPDX-License-Identifier: MPL-2.0 */
#undef NDEBUG
#include "../../common/print/print_job_file.c"
#include <assert.h>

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

int main(void)
{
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
