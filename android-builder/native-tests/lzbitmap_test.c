#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "libzbitmap.h"

int main(void) {
    const uint8_t valid[] = {
        'Z', 'B', 'M', 9,
        10, 0, 0, 4, 0, 0, 'T', 'E', 'S', 'T',
        6, 0, 0, 0, 0, 0
    };
    uint8_t output[4] = {0};
    size_t written = 0;
    assert(zbm_decompress(output, sizeof(output), valid, sizeof(valid), &written) == 0);
    assert(written == sizeof(output));
    assert(memcmp(output, "TEST", sizeof(output)) == 0);
    assert(zbm_decompress(output, sizeof(output) - 1, valid, sizeof(valid), &written) == -ERANGE);
    assert(zbm_decompress(output, sizeof(output), valid, 3, &written) == -EINVAL);
    {
        uint8_t bad[sizeof(valid)];
        memcpy(bad, valid, sizeof(valid));
        bad[0] = 'X';
        assert(zbm_decompress(output, sizeof(output), bad, sizeof(bad), &written) == -EINVAL);
    }
    {
        const uint8_t repeated[] = {
            'Z', 'B', 'M', 9,
            14, 0, 0, 8, 0, 0, 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H',
            33, 0, 0, 8, 0, 0, 15, 0, 0, 15, 0, 0, 15, 0, 0,
            3,
            0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
            6, 0, 0, 0, 0, 0
        };
        uint8_t expanded[16] = {0};
        size_t expanded_size = 0;
        assert(zbm_decompress(expanded, sizeof(expanded), repeated, sizeof(repeated), &expanded_size) == 0);
        assert(expanded_size == sizeof(expanded));
        assert(memcmp(expanded, "ABCDEFGHABCDEFGH", sizeof(expanded)) == 0);
    }
    puts("lzbitmap-host-test: uncompressed and repeated compressed blocks, size query, output bound and malformed header passed");
    return 0;
}
