/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host smoke test for the vendored LZFSE decoder (decode path only), built the
 * same way as the NDK library. The stream below is hand-crafted: one
 * uncompressed block ("bvx-"), the only block type that can be written without
 * an encoder, followed by the end-of-stream marker ("bvx$"). It proves the
 * block framing, the output bounds and the rejection of malformed input.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lzfse.h"

#define RAW_BYTES 300
#define SRC_SIZE (4 + 4 + RAW_BYTES + 4)
#define DST_SIZE 512

static void put_u32le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

int main(void) {
    static const uint32_t uncompressed_magic = 0x2d787662u; /* 'bvx-' */
    static const uint32_t end_magic = 0x24787662u;          /* 'bvx$' */
    uint8_t src[SRC_SIZE];
    uint8_t dst[DST_SIZE];
    size_t n;
    size_t i;

    put_u32le(src, uncompressed_magic);
    put_u32le(src + 4, RAW_BYTES);
    for (i = 0; i < RAW_BYTES; i++) {
        src[8 + i] = (uint8_t)(i * 7 + 3);
    }
    put_u32le(src + 8 + RAW_BYTES, end_magic);

    memset(dst, 0xCC, sizeof(dst));
    n = lzfse_decode_buffer(dst, sizeof(dst), src, sizeof(src), NULL);
    if (n != RAW_BYTES) {
        fprintf(stderr, "lzfse host test: decoded %zu bytes, expected %d\n", n, RAW_BYTES);
        return 1;
    }
    for (i = 0; i < RAW_BYTES; i++) {
        if (dst[i] != src[8 + i]) {
            fprintf(stderr, "lzfse host test: output mismatch at byte %zu\n", i);
            return 1;
        }
    }
    if (dst[RAW_BYTES] != 0xCC) {
        fprintf(stderr, "lzfse host test: decoder wrote past its output\n");
        return 1;
    }

    /* A destination smaller than the block must truncate, not overflow. */
    {
        uint8_t small[100];
        memset(small, 0, sizeof(small));
        n = lzfse_decode_buffer(small, sizeof(small), src, sizeof(src), NULL);
        if (n != sizeof(small)) {
            fprintf(stderr, "lzfse host test: truncated decode returned %zu\n", n);
            return 1;
        }
        for (i = 0; i < sizeof(small); i++) {
            if (small[i] != src[8 + i]) {
                fprintf(stderr, "lzfse host test: truncated output mismatch at %zu\n", i);
                return 1;
            }
        }
    }

    /* Malformed input must fail with zero output. */
    {
        uint8_t junk[16];
        for (i = 0; i < sizeof(junk); i++) {
            junk[i] = (uint8_t)(i + 1);
        }
        n = lzfse_decode_buffer(dst, sizeof(dst), junk, sizeof(junk), NULL);
        if (n != 0) {
            fprintf(stderr, "lzfse host test: garbage input decoded to %zu bytes\n", n);
            return 1;
        }
    }

    puts("lzfse decode: framing, output bounds and malformed input passed");
    return 0;
}
