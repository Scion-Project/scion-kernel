// SPDX-License-Identifier: MIT-0
/*
 * tools/mfc-stream/test.h: what the parts of tools/mfc_stream_test.c share: the count of checks, the bit writer that
 * writes parameter sets by other code than reads them, the random numbers, and the copy in a block of exactly its size.
 * The parts: tools/mfc_stream_test.c (recorded streams, hostile bytes), made.c (parameter sets written here), memory.c
 * (a session's memory and the verdict), firmware.c (the firmware file's rules, and the file read out of an ext4 image),
 * nal.c (hakios.mfc_nal.h: sync frames and the HEVC RASL pictures withheld).
 */
#ifndef MFC_STREAM_TEST_H
#define MFC_STREAM_TEST_H

#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hakios.ext4ro.h"
#include "hakios.mfc_stream.h"
#include "hakios.mfc_fw.h"

extern int failures, checks;

#define CHECK(what, ...) do {                                                   \
	checks++;                                                               \
	if (!(what)) {                                                          \
		failures++;                                                     \
		printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #what);          \
		printf(__VA_ARGS__);                                            \
		printf("\n");                                                   \
	}                                                                       \
} while (0)

struct w {
	uint8_t bits[4096];             /* one bit a byte: simple, and plainly right */
	size_t n;
};

void w_u(struct w *w, uint32_t n, uint32_t v);
void w_ue(struct w *w, uint32_t v);
void w_se(struct w *w, int32_t v);
size_t w_nal(struct w *w, const uint8_t *header, size_t header_bytes, uint8_t *out, size_t cap, uint32_t *prevented);
uint32_t rnd(uint32_t below);
uint8_t *exact(const uint8_t *p, size_t bytes);

void test_made_h264(void);              /* made.c */
void test_made_hevc(void);
void test_memory(bool table);           /* memory.c */
void test_firmware(void);               /* firmware.c */
int test_image(int argc, char **argv);
void test_nal(void);                    /* nal.c */

#endif
