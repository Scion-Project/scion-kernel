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
    puts("lzbitmap-host-test: valid uncompressed block, output bound and malformed header passed");
    return 0;
}
