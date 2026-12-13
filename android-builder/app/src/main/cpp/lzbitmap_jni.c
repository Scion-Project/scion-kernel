#include <jni.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "libzbitmap.h"

#define BLOCK_BYTES 0x10000u
#define MAX_COMPRESSED_BLOCK (1u << 20)

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void throw_io(JNIEnv *env, const char *message) {
    jclass cls = (*env)->FindClass(env, "java/io/IOException");
    if (cls != NULL) (*env)->ThrowNew(env, cls, message);
}
static int read_exact(FILE *f, void *buffer, size_t length) {
    return fread(buffer, 1, length, f) == length ? 0 : -1;
}

JNIEXPORT jlong JNICALL
Java_org_scion_builder_LzBitmapNative_expandNative(
    JNIEnv *env, jobject thiz, jstring header_path, jstring fork_path,
    jstring output_path, jlong max_output_bytes) {
    (void)thiz;
    const char *header_name = NULL, *fork_name = NULL, *output_name = NULL;
    FILE *header_file = NULL, *fork_file = NULL, *output_file = NULL;
    uint8_t header[16], *compressed = NULL, *decoded = NULL;
    struct stat fork_stat;
    uint64_t output_size, blocks, table_bytes, written = 0;
    int output_fd = -1;
    jlong result = -1;

    if (max_output_bytes <= 0) {
        throw_io(env, "LZBITMAP output limit must be positive.");
        return -1;
    }
    header_name = (*env)->GetStringUTFChars(env, header_path, NULL);
    fork_name = (*env)->GetStringUTFChars(env, fork_path, NULL);
    output_name = (*env)->GetStringUTFChars(env, output_path, NULL);
    if (!header_name || !fork_name || !output_name) goto cleanup;

    header_file = fopen(header_name, "rb");
    fork_file = fopen(fork_name, "rb");
    if (!header_file || !fork_file) {
        throw_io(env, "Cannot open the LZBITMAP decmpfs header or resource fork.");
        goto cleanup;
    }
    if (read_exact(header_file, header, sizeof(header)) != 0 ||
        memcmp(header, "fpmc", 4) != 0 || le32(header + 4) != 14u) {
        throw_io(env, "The decmpfs header is not a supported LZBITMAP resource fork.");
        goto cleanup;
    }
    output_size = (uint64_t)le32(header + 8) | ((uint64_t)le32(header + 12) << 32);
    if (output_size == 0 || output_size > (uint64_t)max_output_bytes ||
        output_size > (uint64_t)INT64_MAX) {
        throw_io(env, "LZBITMAP output exceeds the configured file-size limit.");
        goto cleanup;
    }
    if (fstat(fileno(fork_file), &fork_stat) != 0 || fork_stat.st_size < 0 ||
        (uint64_t)fork_stat.st_size > UINT32_MAX) {
        throw_io(env, "LZBITMAP resource fork is too large or unreadable.");
        goto cleanup;
    }
    blocks = (output_size + BLOCK_BYTES - 1u) / BLOCK_BYTES;
    if (blocks > (UINT32_MAX / 4u) - 1u) {
        throw_io(env, "LZBITMAP block table size overflows.");
        goto cleanup;
    }
    table_bytes = (blocks + 1u) * 4u;
    if (table_bytes > (uint64_t)fork_stat.st_size) {
        throw_io(env, "LZBITMAP block table is truncated.");
        goto cleanup;
    }

    compressed = malloc(MAX_COMPRESSED_BLOCK);
    decoded = malloc(BLOCK_BYTES);
    if (!compressed || !decoded) {
        throw_io(env, "Not enough memory for a bounded LZBITMAP block.");
        goto cleanup;
    }
    output_fd = open(output_name, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (output_fd < 0 || !(output_file = fdopen(output_fd, "wb"))) {
        if (output_fd >= 0) close(output_fd);
        output_fd = -1;
        throw_io(env, "Cannot create the private LZBITMAP output file.");
        goto cleanup;
    }
    output_fd = -1;

    for (uint64_t block = 0; block < blocks; ++block) {
        uint8_t offsets[8];
        uint32_t from, to;
        size_t expected = (size_t)((output_size - written) > BLOCK_BYTES ?
                                   BLOCK_BYTES : (output_size - written));
        size_t compressed_size, decoded_size = 0;

        if (fseeko(fork_file, (off_t)(block * 4u), SEEK_SET) != 0 ||
            read_exact(fork_file, offsets, sizeof(offsets)) != 0) {
            throw_io(env, "Cannot read an LZBITMAP block-table entry.");
            goto cleanup;
        }
        from = le32(offsets);
        to = le32(offsets + 4);
        if (from < table_bytes || to <= from || to > (uint64_t)fork_stat.st_size ||
            (uint64_t)(to - from) > MAX_COMPRESSED_BLOCK) {
            throw_io(env, "LZBITMAP block offsets are invalid or exceed the per-block limit.");
            goto cleanup;
        }
        compressed_size = (size_t)(to - from);
        if (fseeko(fork_file, (off_t)from, SEEK_SET) != 0 ||
            read_exact(fork_file, compressed, compressed_size) != 0) {
            throw_io(env, "Cannot read an LZBITMAP data block.");
            goto cleanup;
        }
        if (compressed_size == expected + 1u && compressed[0] == 0xff) {
            if (fwrite(compressed + 1, 1, expected, output_file) != expected) {
                throw_io(env, "Cannot write an uncompressed LZBITMAP block.");
                goto cleanup;
            }
        } else {
            int error = zbm_decompress(NULL, 0, compressed, compressed_size, &decoded_size);
            if (error != 0 || decoded_size != expected) {
                throw_io(env, "LZBITMAP block header is invalid or has an unexpected output size.");
                goto cleanup;
            }
            decoded_size = 0;
            error = zbm_decompress(decoded, BLOCK_BYTES, compressed, compressed_size, &decoded_size);
            if (error != 0 || decoded_size != expected ||
                fwrite(decoded, 1, expected, output_file) != expected) {
                throw_io(env, "LZBITMAP decompression failed or returned an invalid block size.");
                goto cleanup;
            }
        }
        written += expected;
    }
    if (written != output_size || fflush(output_file) != 0 || fsync(fileno(output_file)) != 0) {
        throw_io(env, "LZBITMAP output length or durable write verification failed.");
        goto cleanup;
    }
    result = (jlong)written;

cleanup:
    if (output_file) fclose(output_file);
    else if (output_fd >= 0) close(output_fd);
    if (result < 0 && output_name) unlink(output_name);
    if (header_file) fclose(header_file);
    if (fork_file) fclose(fork_file);
    free(compressed);
    free(decoded);
    if (header_name) (*env)->ReleaseStringUTFChars(env, header_path, header_name);
    if (fork_name) (*env)->ReleaseStringUTFChars(env, fork_path, fork_name);
    if (output_name) (*env)->ReleaseStringUTFChars(env, output_path, output_name);
    return result;
}
